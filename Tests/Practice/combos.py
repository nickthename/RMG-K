"""Opt-in checks with local ROMs and the two example controller recordings.

Pass --us PATH [--remix PATH] after a release build. The conversion pass
needs a working OpenGL display, e.g. xvfb-run on a headless Linux machine.
"""
import argparse
import base64
import json
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import zlib


ROOT = Path(__file__).resolve().parents[2]
EXAMPLES = ROOT / "Examples"
UP_TILT, UP_SMASH, NAIR, FAIR, DAIR, F_THROW = 4, 7, 9, 10, 13, 14
LEFT, RIGHT, IN_PLACE, MISSED = 2, 3, 4, 5


def pads(branch):
    return list(struct.iter_unpack("<II", base64.b64decode(branch["inputs"], validate=True)))


def write_input(krec, record, player, target):
    # The supplied KRC1 examples consist entirely of two-player sync records.
    offset = 400 + 11 * record
    assert krec[offset:offset + 3] == b"\x12\x08\x00"
    struct.pack_into("<II", krec, offset + 3, player, target)


def mirror():
    # Navigate character select with the pads, pick Fox twice, start with
    # up smash. No savestates, RAM patches or precomputed results.
    krec = bytearray((EXAMPLES / "us-tech-right.krec").read_bytes())
    for t in range(39):
        y = 80 if t < 17 else 0
        write_input(krec, 425 + t, y | (0x5000 if t < 26 else 0), y | (0x5000 if t < 12 else 0))
    for record in range(1000, 1800):
        write_input(krec, record, 0x80000050 if record == 1014 else 0, 0)
    return krec


def frames(archive, opponent):
    # Independent read of the practice RMGR's trailing frame index.
    raw = archive.read_bytes()
    length, count = struct.unpack_from("<ii", raw, len(raw) - 8)
    index = zlib.decompress(raw[-length - 4:-8])
    fighter = struct.Struct("<BBbbHifffIIHIB")
    stride = 24 + 4 * fighter.size
    result = {}
    for i in range(count):
        record, = struct.unpack_from("<i", index, i * stride + 8)
        target = fighter.unpack_from(index, i * stride + 24 + opponent * fighter.size)
        result[record] = (target[4], target[5], target[9])  # action, facing, damage
    return result


class Check:
    def __init__(self, exe, rom, folder):
        self.exe = exe.resolve()
        self.rom = rom.resolve()
        self.folder = Path(folder)
        self.env = dict(os.environ, SDL_AUDIODRIVER="dummy", XDG_DATA_HOME=folder,
                        XDG_CONFIG_HOME=folder, XDG_CACHE_HOME=folder)
        self.env.pop("RMG_PRACTICE_GROWING", None)

    def run(self, source, *options):
        proc = subprocess.run([self.exe, "--export-krec", source, "--export-rom", self.rom, *options],
                              cwd=self.exe.parent, env=self.env, text=True, capture_output=True, timeout=240)
        if proc.returncode:
            raise RuntimeError(proc.stderr[-1500:])
        # A replay worker must use its temporary data directory and the
        # RMG cache, even when Mupen's default home is writable.
        assert not (self.folder / "mupen64plus").exists()
        self.batches = [int(row.split()[1]) for row in proc.stderr.splitlines() if row.startswith("LABREADY ")]
        return proc.stdout.splitlines()

    def convert(self, name, data):
        source = self.folder / (name + ".krec")
        archive = self.folder / (name + ".rmgr")
        source.write_bytes(data)
        self.run(source, "--export-practice", "--export-output", archive)
        assert source.read_bytes() == data
        return archive

    def search(self, archive, record, player=0, **options):
        request = dict(player=player, opponent=1-player, record=record, **options)
        results = []
        done = False
        for row in self.run(archive, "--combo-search", json.dumps(request)):
            if row.startswith("SEARCH "):
                done = json.loads(row[7:])["done"]
            if row.startswith(("COMBO ", "OPENER ")):
                route = json.loads(row.split(" ", 1)[1])["branches"]
                assert len(route) in (1, 4)
                for branch in route:
                    hits = branch["hits"]
                    assert hits and hits[0][3] and hits[-1][1] <= len(pads(branch))
                    assert all(a[1] < b[1] for a, b in zip(hits, hits[1:]))
                    assert sum(h[3] for h in hits) <= 9
                results.append(route)
        assert done and results, request
        return results

    def reject(self, archive, reason, **options):
        request = dict(player=0, opponent=1, record=1008)
        request.update(options)
        try:
            self.run(archive, "--combo-search", json.dumps(request))
        except RuntimeError as error:
            assert reason in str(error), error
            return
        raise AssertionError(f"Invalid search succeeded: {request}")

    def replay(self, recording, record, route, reaction, attacker=0):
        # Re-embed each branch in an ordinary KREC. Convert it through the
        # graphics plugin independently of the search worker and its RAM.
        assert {b["tech"] for b in route} == {LEFT, RIGHT, IN_PLACE, MISSED}
        shared = None
        for branch in route:
            track = pads(branch)
            landing = branch["techFrame"]
            prefix = [p for p, _ in track[:landing + reaction]]
            if shared is None:
                shared = prefix
            assert prefix == shared
            modified = bytearray(recording)
            for i, (player, target) in enumerate(track):
                write_input(modified, record + i, target if attacker else player, player if attacker else target)
            name = f"p{attacker + 1}-replay-{branch['tech']}"
            timeline = frames(self.convert(name, modified), 1 - attacker)
            status, facing, _ = timeline[record + landing]
            assert status in (0x43, 0x44, 0x49, 0x4a, 0x51)
            option = {0x43: MISSED, 0x44: MISSED, 0x51: IN_PLACE}.get(
                status, RIGHT if (status == 0x49) == (facing > 0) else LEFT)
            assert option == branch["tech"]
            assert branch["hits"][-1][1] > landing
            for _, t, damage, _ in branch["hits"]:
                assert timeline[record + t][2] == timeline[record][2] + damage, (branch["tech"], t, damage)


def check_us(check):
    recording = mirror()
    archive = check.convert("mirror", recording)
    options = check.search(archive, 1020)
    branches = [r for r in options if len(r) == 4]

    def depth(route):
        return max(sum(t > b["techFrame"] and new for _, t, _, new in b["hits"]) for b in route)

    best = max(branches, key=depth)
    assert depth(best) >= 3
    assert all(not b["conditional"] for b in best)
    check.replay(recording, 1020, best, 18)
    print("US four-way tech chase, shared reaction and post-tech links passed", flush=True)

    # Start after the attack press but before contact. The solver must
    # play out the current move without pressing attack a second time.
    underway = check.search(archive, 1016)
    assert any(len(route) == 4 and depth(route) >= 3 for route in underway)
    for route in underway:
        for branch in route:
            assert branch["hits"][0] == [UP_SMASH, 4, 16, True]
            assert all(player == 0 for player, _ in pads(branch)[:4])
    print("Continuation before the first impact passed", flush=True)

    options = check.search(archive, 1014, player=1, first=0)
    best = max((r for r in options if len(r) == 4), key=depth)
    assert depth(best) >= 2 and min(b["hits"][-1][2] for b in best) >= 50
    check.replay(recording, 1014, best, 18, attacker=1)
    print("P2 search from neutral, shared inputs and long branches passed", flush=True)

    original = (EXAMPLES / "us-tech-right.krec").read_bytes()
    # Start in mid-air. A grounded opener must account for both descent
    # and landing lag, even with a fast fall.
    jump = bytearray(original)
    for record in range(1008, 1800):
        write_input(jump, record, 0x00080000 if record == 1008 else 0, 0)
    hop = check.convert("hop", jump)
    assert frames(hop, 0)[1037][0] == 0x16
    for route in check.search(hop, 1037, first=UP_TILT):
        for branch in route:
            move, frame, damage, _ = branch["hits"][0]
            assert move == UP_TILT and frame > 20 and damage == 10
    print("Grounded opener from mid-jump passed", flush=True)

    check.env["RMG_PRACTICE_GROWING"] = "1"
    archive = check.convert("us", original)
    published = next(n for n in check.batches if n >= 30)
    options = check.search(check.folder, 1008, published=published, first=NAIR, second=F_THROW, finish=FAIR)
    del check.env["RMG_PRACTICE_GROWING"]
    check.reject(archive, "two active ports", opponent=0)
    check.reject(archive, "Invalid Combo Finder settings", limit=2)
    check.reject(archive, "indexed replay frame", record=7)
    for route in options:
        for b in route:
            moves = [h[0] for h in b["hits"] if h[3]]
            assert moves[:2] == [NAIR, F_THROW] and moves[-1] == FAIR
    assert max(b[0]["hits"][-1][2] for b in options) >= 42
    options = check.search(archive, 1008, first=NAIR, limit=1, direction=0, taps=0)
    hit = options[0][0]["hits"][0]
    taps = [d for _, d in pads(options[0][0])[hit[1]:hit[1]+4]]
    assert taps in ([0x5000, 0, 0x5000, 0], [0xb000, 0, 0xb000, 0]), taps
    print("Opening move, route goals and relative max DI passed", flush=True)

    for cap in (1, 3, 0):
        routes = check.search(archive, 1008, first=DAIR, limit=cap)
        longest = 0
        for route in routes:
            for b in route:
                hits = 0
                assert b["hits"][0][0] == DAIR
                for _, _, _, new in b["hits"]:
                    hits = 1 if new else hits + 1
                    assert not cap or hits <= cap
                    longest = max(hits, longest)
        assert (longest == cap if cap else longest > 3)
        print("Multihit cap", cap, "passed", flush=True)
        if cap == 3:
            drill = next(r[0] for r in routes if len(r[0]["hits"]) > 3 and
                         [h[3] for h in r[0]["hits"][:3]] == [True, False, False])
            recording = bytearray(original)
            for i, (player, target) in enumerate(pads(drill)):
                write_input(recording, 1008 + i, player, target)
            partial = check.convert("partial", recording)
            continued = check.search(partial, 1008 + drill["hits"][1][1])
            for route in continued:
                for branch in route:
                    hits = branch["hits"]
                    assert hits[0] == [DAIR, 0, 0, True]
                    assert len(hits) < 3 or hits[1][3] or hits[2][3]
            print("Continuation from hit two of a drill passed", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", type=Path, default=ROOT / "Bin/Release/RMG-K")
    parser.add_argument("--us", type=Path, required=True)
    parser.add_argument("--remix", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="combo-test-") as directory:
        check_us(Check(args.exe, args.us, directory))
        if args.remix:
            check = Check(args.exe, args.remix, directory)
            check.reject(check.folder / "us.rmgr", "ROM mismatch")
            recording = (EXAMPLES / "remix-tech-right.krec").read_bytes()
            archive = check.convert("remix", recording)
            routes = check.search(archive, 1449, reaction=0)
            chase = next(r for r in routes if len(r) == 4)
            assert chase[0]["hits"][0] == [UP_SMASH, 0, 0, True]
            assert all(b["conditional"] for b in chase)
            check.replay(recording, 1449, chase, 0)
            print("Remix continuation from hitlag and four-way tech chase passed")


if __name__ == "__main__":
    main()
