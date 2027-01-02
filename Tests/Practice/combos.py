"""Opt-in checks with local ROMs and the two example controller recordings.

Pass --us PATH [--remix PATH] after a release build. The conversion pass
needs a working OpenGL display, e.g. xvfb-run on a headless Linux machine.
With --remix PATH, use --yoshi-ditto KREC, --platform-chase RMGR,
--late-aerial KREC, --nearby-timing KREC or --falcon KREC [KREC ...]
to check local replays.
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
JAB, DASH, F_TILT, UP_TILT, UP_SMASH, NAIR, FAIR, BAIR, UAIR, DAIR, F_THROW = 1, 2, 3, 4, 7, 9, 10, 11, 12, 13, 14
B_THROW, UP_B = 15, 16
LEFT, RIGHT, IN_PLACE, MISSED = 2, 3, 4, 5
EASY, MEDIUM, HARD, TAS = range(4)
UNKNOWN, RECOVERED, FAILED = range(3)


def pads(branch):
    return list(struct.iter_unpack("<II", base64.b64decode(branch["inputs"], validate=True)))


def check_reversals(branch, inputs):
    # An analog overshoot across center isn't a full reversal. A
    # sustained turn without a fresh button press can be one gesture.
    # An isolated opposite tap must still receive the TAS rating.
    stick = [struct.unpack("bb", struct.pack("<H", p & 0xffff)) for p, _ in inputs]

    def held(i, j):
        return sum((a-b)**2 for a, b in zip(stick[i], stick[j])) <= 35**2

    for i in range(1, len(inputs)):
        if not any(a*b < 0 and min(abs(a), abs(b)) >= 55 for a, b in zip(stick[i-1], stick[i])):
            continue
        press = inputs[i][0] & ~inputs[i-1][0] & 0xe0180000
        if press or i < 2 or i+1 == len(inputs) or not held(i-2, i-1) or not held(i, i+1):
            assert branch["difficulty"] == TAS, (branch["hits"], i+1)


def check_coverage(route, reaction):
    """Each prefix must have four answers with a shared reaction window."""
    forks = {}
    leaves = set()
    for b in route:
        track = pads(b)
        path = ()
        previous = -1
        first = b["chases"][0] if b["chases"] else [0, -1, False]
        assert first == [b["tech"], b["techFrame"], b["conditional"]]
        for option, frame, conditional in b["chases"]:
            assert isinstance(conditional, bool)
            assert any(previous < h[1] < frame for h in b["hits"])
            assert frame < b["hits"][-1][1]
            assert path not in leaves
            prefix = [p for p, _ in track[:frame + reaction]]
            at, condition, shared, options = forks.setdefault(path, (frame, conditional, prefix, set()))
            assert (frame, conditional) == (at, condition)
            assert prefix == shared[:len(prefix)] or shared == prefix[:len(shared)]
            if len(prefix) > len(shared):
                shared[:] = prefix
            options.add(option)
            path += (option,)
            previous = frame
        assert path not in leaves and path not in forks
        leaves.add(path)
    assert len(route) == 1 + 3*len(forks)
    assert all(options == {LEFT, RIGHT, IN_PLACE, MISSED} for _, _, _, options in forks.values())


def write_input(krec, record, player, target):
    # Two-player sync records, optionally preceded by a save manifest.
    offset = 400 + 11 * record
    if krec[400] == 0x16:
        offset += 5 + struct.unpack_from("<I", krec, 401)[0]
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


def yoshi_falcon():
    # Select Yoshi/Falcon and Dream Land, then walk into up tilt at the
    # outside of the left platform. All positions come from the controllers.
    krec = bytearray((EXAMPLES / "us-tech-right.krec").read_bytes())
    for t in range(39):
        yoshi = (0x5000 if t < 10 else 0) | (80 if t < 17 else 0)
        falcon = (0x5000 if t < 35 else 0) | (80 if t < 30 else 0)
        write_input(krec, 425 + t, yoshi, falcon)
    for t in range(550, 590):
        pad = 0
        if 562 <= t < 566:
            pad = 0xb0
        if 574 <= t < 578:
            pad = 0x5000
        if 580 <= t < 585:
            pad = 0x80000000
        write_input(krec, t, pad, 0)
    for t in range(975, 1800):
        yoshi = 0xb000 if 1015 <= t < 1044 else 0x2c00 if 1086 <= t < 1088 else 0
        falcon = 0xb0 if 1088 <= t < 1092 else 0xd400 if 1128 <= t < 1149 else 0
        write_input(krec, t, 0x80000025 if t == 1160 else yoshi, falcon)

    # Falcon is locked on an empty cartridge. Build a blank local save
    # with the roster available, in the emulator's word order.
    save = bytearray(32768)
    struct.pack_into(">BBxx2xBBHBB", save, 1104, 1, 1, 0, 0xff, 0xfff, 2, 3)
    struct.pack_into(">H", save, 1508, 666)
    struct.pack_into(">I", save, 1512, sum((i + 1) * v for i, v in enumerate(save)))
    data = b"".join(save[i:i+4][::-1] for i in range(0, len(save), 4))
    manifest = b"RMGKSAV1" + struct.pack("<III", 3, 0, len(data)) + data + bytes(4)
    krec[400:400] = b"\x16" + struct.pack("<I", len(manifest)) + manifest
    return krec


def indexed_fighters(archive, ports):
    # Independent read of the practice RMGR's trailing frame index.
    raw = archive.read_bytes()
    length, count = struct.unpack_from("<ii", raw, len(raw) - 8)
    index = zlib.decompress(raw[-length - 4:-8])
    fighter = struct.Struct("<BBbbHifffIIHIB")
    stride = 24 + 4 * fighter.size
    for i in range(count):
        record, game = struct.unpack_from("<ii", index, i * stride + 8)
        yield record, game, tuple(fighter.unpack_from(index, i * stride + 24 + port * fighter.size)
                                  for port in ports)


def fighter_states(archive, opponent):
    for record, _, (fighter,) in indexed_fighters(archive, (opponent,)):
        yield record, fighter


def frames(archive, opponent, include_air=False):
    result = {}
    for record, target in fighter_states(archive, opponent):
        fields = (target[4], target[5], target[9])  # action, facing, damage
        result[record] = fields + (bool(target[-1]),) if include_air else fields
    return result


class Check:
    def __init__(self, exe, rom, folder):
        self.exe = exe.resolve()
        self.rom = rom.resolve()
        self.folder = Path(folder)
        self.env = dict(os.environ, SDL_AUDIODRIVER="dummy", XDG_DATA_HOME=folder,
                        XDG_CONFIG_HOME=folder, XDG_CACHE_HOME=folder)
        self.env.pop("RMG_PRACTICE_GROWING", None)

    def run(self, source, *options, timeout=600):
        proc = subprocess.run([self.exe, "--export-krec", source, "--export-rom", self.rom, *options],
                              cwd=self.exe.parent, env=self.env, text=True, capture_output=True, timeout=timeout)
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
        # Full recordings can include minutes of menus and multiple games.
        # Allow software rendering at 15 fps (11 bytes per two-player poll).
        self.run(source, "--export-practice", "--export-output", archive,
                 timeout=max(480, len(data) // (11 * 15)))
        assert source.read_bytes() == data
        return archive

    def search(self, archive, record, player=0, **options):
        request = dict(player=player, opponent=1-player, record=record, **options)
        results = []
        done = False
        self.first_ko = None
        stats = {}
        for row in self.run(archive, "--combo-search", json.dumps(request)):
            if row.startswith("SEARCH "):
                stats = json.loads(row[7:])
                done = stats["done"]
            if row.startswith(("COMBO ", "OPENER ")):
                route = json.loads(row.split(" ", 1)[1])["branches"]
                check_coverage(route, options.get("reaction", 18))
                for branch in route:
                    hits = branch["hits"]
                    inputs = pads(branch)
                    assert hits and hits[0][3] and hits[-1][1] <= len(inputs)
                    assert branch["difficulty"] in (EASY, MEDIUM, HARD, TAS)
                    assert all(1 <= f <= len(inputs) and 1 <= count <= len(inputs)
                               for _, f, count in branch["cues"])
                    assert len(set(cue[0] for cue in branch["cues"])) == len(branch["cues"])
                    check_reversals(branch, inputs)
                    assert all(a[1] < b[1] for a, b in zip(hits, hits[1:]))
                    assert sum(h[3] for h in hits) <= 9
                    assert branch["recovery"] in (UNKNOWN, RECOVERED, FAILED)
                    # Five basic returns, two low and two rising up-B timings.
                    assert 0 <= branch["attempts"] <= 9
                    if branch["recovery"] != UNKNOWN:
                        assert branch["distance"] > 0 and branch["attempts"]
                        assert not branch["attackerAtRisk"]
                    if branch["attackerAtRisk"]:
                        assert branch["distance"] > 0
                    if branch["distance"] <= 0:
                        assert not branch["attempts"]
                    if branch["ko"]:
                        assert branch["distance"] == 0
                        assert hits[-1][1] <= branch["koFrame"] <= len(inputs)
                    else:
                        assert not branch["returned"] and not branch.get("won") and branch["koFrame"] == 0
                results.append(route)
                if len(route) == 1 and route[0]["ko"] and self.first_ko is None:
                    self.first_ko = stats["frames"]
        assert done and results, request
        self.stats = stats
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
        check_coverage(route, reaction)
        for branch in route:
            track = pads(branch)
            modified = bytearray(recording)
            for i, (player, target) in enumerate(track):
                write_input(modified, record + i, target if attacker else player, player if attacker else target)
            path = "-".join(str(c[0]) for c in branch["chases"])
            name = f"p{attacker + 1}-replay-{path}"
            verify_branch(self.convert(name, modified), record, branch, attacker, 1 - attacker)


def verify_branch(archive, record, branch, attacker, opponent):
    timeline = frames(archive, opponent)
    for expected, landing, _ in branch["chases"]:
        status, facing, _ = timeline[record + landing]
        assert status in (0x43, 0x44, 0x49, 0x4a, 0x51)
        option = {0x43: MISSED, 0x44: MISSED, 0x51: IN_PLACE}.get(
            status, RIGHT if (status == 0x49) == (facing > 0) else LEFT)
        assert option == expected, (landing, option, expected)
    for _, t, damage, _ in branch["hits"]:
        assert timeline[record + t][2] == timeline[record][2] + damage, (t, damage)
    if branch["ko"]:
        assert timeline[record + branch["koFrame"]][0] <= 3
        if branch.get("won"):
            end = record + len(pads(branch))
            port = dict(fighter_states(archive, opponent))[end]
            assert port[3] == -1 and port[4] <= 3
            assert frames(archive, attacker)[end][0] > 9
        if branch["returned"]:
            action, _, _, air = frames(archive, attacker, True)[record+len(pads(branch))]
            assert action > 9 and not air


def replay_ko(check, recording, frame, initial, best, name):
    # Replay the exported inputs independently with the ordinary renderer.
    modified = bytearray(recording)
    for i, (attacker, target) in enumerate(pads(best)):
        write_input(modified, frame + i, attacker, target)
    rendered = check.convert(name, modified)
    replay = frames(rendered, 1)
    for _, t, damage, _ in best["hits"]:
        assert replay[frame+t][2] == initial + damage
    assert replay[frame + best["koFrame"]][0] <= 3
    attacker = frames(rendered, 0, include_air=True)
    end = frame + len(pads(best))
    assert attacker[end][0] > 9 and not attacker[end][-1]
    return attacker


def check_corner(check):
    recording = yoshi_falcon()
    archive = check.convert("corner", recording)
    timeline = frames(archive, 1)
    assert timeline[1160][2] == 0 and timeline[1167][2] == 12

    def moves(branch):
        return tuple(m for m, _, _, new in branch["hits"] if new)

    for frame, options in [(1160, dict(first=UP_TILT)), (1167, {})]:
        routes = check.search(archive, frame, **options)
        direct = [r[0] for r in routes if len(r) == 1]
        winners = [b for b in direct if b["ko"] and b["hits"][0][1] == 1167 - frame]
        sequences = {moves(b) for b in winners}
        assert len(sequences) >= 5, (frame, sequences)
        safe = [b for b in winners if b["returned"]]
        assert len({moves(b) for b in safe}) >= 5
        # Distinct KO routes should include different follow-ups to up tilt.
        assert len({moves(b)[:2] for b in safe}) >= 3
        assert check.stats["projected"] > check.stats["trials"] > 0
        assert check.stats["checks"] > 0
        assert any(b["difficulty"] == TAS and b["hits"][-1][2] + timeline[frame][2] >= 90 for b in safe)
        assert max(sum(h[3] for h in b["hits"]) for b in direct) >= 6
        assert check.first_ko < 10000, check.first_ko
        best = max(safe, key=lambda b: b["hits"][-1][2])
        assert best["hits"][-1][2] + timeline[frame][2] >= 75
        assert min(b["koFrame"] for b in safe) < 160
        if frame == 1167:
            # Exercise the return inputs as well as a long combo.
            best = max(safe, key=lambda b: len(pads(b)) - b["koFrame"])
            assert len(pads(best)) > best["koFrame"]
        replay_ko(check, recording, frame, timeline[frame][2], best, f"corner-{frame}")
        print("Yoshi / Falcon", frame, len(sequences), "distinct KO routes verified",
              check.stats["frames"], "emulated frames", flush=True)

        # The practical pass keeps its own budget even when the
        # unrestricted pass finds easier versions of some routes.
        practice = check.search(archive, frame, practical=True, **options)
        direct = [r[0] for r in practice if len(r) == 1]
        assert check.stats["checks"] > 0 and any(b["difficulty"] == EASY for b in direct)
        smooth = [b for b in direct if b["difficulty"] <= MEDIUM and b["returned"]]
        assert len({moves(b) for b in smooth}) >= 3
        assert any(moves(b) in sequences for b in smooth)
        best = max(smooth, key=lambda b: b["hits"][-1][2])
        assert best["hits"][-1][2] + timeline[frame][2] >= 65
        replay_ko(check, recording, frame, timeline[frame][2], best, f"smooth-{frame}")
        print("Yoshi / Falcon", frame, len(smooth), "KO variants through Medium, best adds",
              best["hits"][-1][2], "damage", flush=True)

    # One tap away puts Falcon over the platform. The follow-up needs
    # to reach him before the landing and leave time for the next move.
    routes = check.search(archive, 1167, direction=0)
    safe = [r[0] for r in routes if len(r) == 1 and r[0]["ko"] and r[0]["returned"]]
    best = max(safe, key=lambda b: b["hits"][-1][2])
    assert best["hits"][0] == [UP_TILT, 0, 0, True]
    assert pads(best)[0][1] == 0x5000 and pads(best)[1][1] == 0
    assert best["hits"][-1][2] >= 60
    print("Yoshi / Falcon with DI away", best["hits"][-1][2], "additional damage", flush=True)


def check_center(check):
    # Same defender at 0% on the ground. Mario must drift across and
    # reverse, or find a different way to keep the juggle alive.
    recording = yoshi_falcon()
    for t in range(39):
        mario = (0x5000 if t < 12 else 0) | (80 if t < 30 else 0)
        falcon = (0x5000 if t < 35 else 0) | (80 if t < 30 else 0)
        write_input(recording, 425 + t, mario, falcon)
    for t in range(975, 1800):
        falcon = 0xb0 if 1090 <= t < 1094 else 0x5000 if 1134 <= t < 1143 else 0
        write_input(recording, t, 0, falcon)
    archive = check.convert("center", recording)
    routes = check.search(archive, 1230, first=0)
    direct = [r[0] for r in routes if len(r) == 1]
    best = max(direct, key=lambda b: b["hits"][-1][2])
    assert best["hits"][-1][2] >= 70
    assert max(sum(h[3] for h in b["hits"]) for b in direct) >= 6
    assert len({b["hits"][0][0] for b in direct}) >= 3
    assert any(b["recovery"] == RECOVERED for b in direct)
    # A low spike still lets Falcon jump immediately and up-B six
    # frames later. Waiting until his jump peaks loses the stock.
    low = [b for b in direct if tuple(h[0] for h in b["hits"] if h[3]) ==
           (FAIR, DAIR, NAIR, FAIR, DAIR) and b["hits"][-1][1] == 209]
    assert low and all(b["recovery"] == RECOVERED for b in low)
    stranded = [b for b in direct if b["recovery"] == FAILED]
    assert stranded and all(b["attempts"] >= 2 for b in stranded)
    # Replay a failed-recovery finish with the actual demonstration pads.
    # Falcon must still be alive and actionable beyond the edge. A KO after
    # he could act must never be presented as a guaranteed kill.
    far = max(stranded, key=lambda b: b["distance"])
    modified = bytearray(recording)
    for i, (player, target) in enumerate(pads(far)):
        write_input(modified, 1230 + i, player, target)
    rendered = check.convert("offstage", modified)
    states = dict(fighter_states(rendered, 1))
    last = 1230 + far["hits"][-1][1]
    assert states[last][9] == far["hits"][-1][2]
    interrupt = next(states[t] for t in range(last, 1231 + len(pads(far)))
                     if states[t][11] <= 1 and states[t][12] <= 1)
    assert interrupt[4] > 9 and interrupt[-1] and (abs(interrupt[6]) > 2300 or interrupt[7] < 0)
    print("Mario / Falcon from neutral, varied openers and offstage finishes passed", flush=True)

    # A landing cancel too early in a falling aerial can expire during
    # hitlag. Keep the easier pass capable of continuing after contact.
    routes = check.search(archive, 1230, first=0, practical=True)
    direct = [r[0] for r in routes if len(r) == 1]
    assert max(b["hits"][-1][2] for b in direct if b["difficulty"] <= MEDIUM) >= 45
    assert max(b["hits"][-1][2] for b in direct if b["difficulty"] <= HARD) >= 60
    print("Mario / Falcon practical follow-ups after landing passed", flush=True)


def check_delayed_recovery(check, archive, recording):
    # Keep pressure on the open search. It should find more than
    # variations of a single starter that Link can't get back from.
    routes = check.search(archive, 1008, first=0, practical=True)
    direct = [r[0] for r in routes if len(r) == 1]
    assert len({b["hits"][0][0] for b in direct if b["recovery"] == FAILED}) >= 2
    assert any(b["recovery"] == RECOVERED for b in direct)

    # A recoverable tilt can fall outside the shortlist when the open
    # search finds stronger finishes. Ask for that finisher explicitly.
    # Link only reaches the platform on the last, delayed up-B attempt.
    routes = check.search(archive, 1008, first=0, finish=F_TILT, practical=True)
    direct = [r[0] for r in routes if len(r) == 1]
    finish = next(b for b in direct if b["hits"][-1] == [F_TILT, 343, 80, True])
    assert finish["recovery"] == RECOVERED and finish["attempts"] == 9 and finish["distance"] > 2900

    # Reproduce the return with ordinary replay inputs. Jump on the first
    # actionable tick, drift left, then up-B and jump back toward center.
    modified = bytearray(recording)
    escape = 407
    for i, (player, target) in enumerate(pads(finish)[:escape]):
        write_input(modified, 1008 + i, player, target)
    start = 1008 + escape
    for t in range(248):
        pad = 0xb000 if t < 169 else 0
        if t in (0, 112, 117, 122):
            pad |= 0x00080000
        if t == 49:
            pad = 0x4000d04b
        write_input(modified, start + t, 0, pad)
    states = dict(fighter_states(check.convert("link-recovery", modified), 1))
    assert states[start][11] == 1 and states[start][-1]
    assert not states[start + 96][-1]
    end = states[start + 240]
    assert end[4] == 0xa and abs(end[6]) < 1000 and end[9] == 80 and not end[-1]
    print("Mario / Link, delayed recovery after a long launch passed", flush=True)


def check_us(check):
    check_corner(check)
    check_center(check)
    recording = mirror()
    archive = check.convert("mirror", recording)
    options = check.search(archive, 1020)
    branches = [r for r in options if len(r) > 1]

    def depth(route):
        return max(sum(t > b["techFrame"] and new for _, t, _, new in b["hits"]) for b in route)

    # A second four-way decision should be reachable even with the
    # default 18-frame reaction, on a different ROM and matchup.
    best = max((r for r in branches if len(r) > 4), key=depth)
    assert depth(best) >= 3
    assert all(not b["conditional"] for b in best)
    check.replay(recording, 1020, best, 18)
    print("US repeated tech chases, shared reactions and post-tech links passed", flush=True)

    # Start after the attack press but before contact. The solver must
    # play out the current move without pressing attack a second time.
    underway = check.search(archive, 1016)
    assert any(len(route) > 1 and depth(route) >= 3 for route in underway)
    for route in underway:
        for branch in route:
            assert branch["hits"][0] == [UP_SMASH, 4, 16, True]
            assert all(player == 0 for player, _ in pads(branch)[:4])
    print("Continuation before the first impact passed", flush=True)

    options = check.search(archive, 1014, player=1, first=0)
    # An early chase off the opener can have the same post-tech depth
    # as a much later one. Check the long route regardless of arrival order.
    best = max((r for r in options if len(r) > 1 and min(b["hits"][-1][2] for b in r) >= 50), key=depth)
    assert depth(best) >= 2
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

    check_delayed_recovery(check, archive, original)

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


def replay_prefix(data, record):
    # Recorded matches can contain chat between controller polls.
    from controller_samples import controllers
    first, second = controllers(data)
    assert min(len(first), len(second)) >= record
    prefix = bytearray(data[:400])
    for (x, y, buttons), (tx, ty, target) in zip(first[:record], second[:record]):
        prefix += b"\x12\x08\0" + struct.pack("<bbHbbH", y, x, buttons, ty, tx, target)
    return prefix


def check_nearby_timing(check, replay):
    # Game 1 at frame 888. Two Nairs one frame apart leave Yoshi
    # on the same platform. The later timing leads to two finishes.
    record = 2498
    data = replay.read_bytes()
    prefix = replay_prefix(data, record+1)
    archive = check.convert("nearby", prefix + b"\x14\0" + data[264:268])
    assert frames(archive, 1)[record] == (0xc7, -1, 15)
    assert frames(archive, 0)[record] == (0x36, 1, 23)
    routes = check.search(archive, record, player=1)
    winners = {}
    for route in routes:
        if len(route) != 1:
            continue
        b = route[0]
        moves = tuple(m for m, _, _, new in b["hits"] if new)
        if b["ko"] and b["returned"] and len(moves) > 3 and moves[:3] == (UP_TILT, UAIR, NAIR):
            winners.setdefault(moves[3], b)
    assert NAIR in winners and DAIR in winners
    for follow in (NAIR, DAIR):
        render_debug_route(check, "timing-" + str(follow), prefix, record, 1, winners[follow])
    print("Yoshi vs Ness, nearby timings and two distinct aerial follow-ups passed", flush=True)


def check_yoshi_ditto(check, replay):
    # Game 1, frame 1882 in the viewer. Record numbers include menus
    # and character select. Read the local file, never modify the original.
    data = replay.read_bytes()
    archive = check.convert("side-platform", data)
    record = 5466
    assert frames(archive, 0)[record] == (0xc7, 1, 51)
    assert frames(archive, 1)[record] == (0x36, -1, 39)
    routes = check.search(archive, record)
    # Save room for a different first follow-up even when longer
    # routes through up air and another up tilt already take the stock.
    assert any(len(r) == 1 and r[0]["ko"] and r[0]["returned"] and r[0]["difficulty"] <= HARD and
               tuple(m for m, _, _, new in r[0]["hits"] if new) == (UP_TILT, NAIR, FAIR)
               for r in routes)
    sequence = (UP_TILT, UAIR, UAIR, BAIR, FAIR)
    winners = [r[0] for r in routes if len(r) == 1 and r[0]["returned"] and
               tuple(m for m, _, _, new in r[0]["hits"] if new) == sequence]
    assert all(b["ko"] and b["hits"][0] == [UP_TILT, 0, 0, True] for b in winners)
    # The original recording and the practice alternative must actually
    # play different inputs. A rating change alone doesn't fix the case.
    originals = [b for b in winners if b["difficulty"] == TAS]
    easier = [b for b in winners if b["difficulty"] <= MEDIUM]
    assert originals and easier
    assert {b["inputs"] for b in originals}.isdisjoint(b["inputs"] for b in easier)
    assert any(any(cue[0] == 0 for cue in b["cues"]) for b in originals)
    assert all(not any(cue[0] in (0, 1) for cue in b["cues"]) for b in easier)

    render_debug_route(check, "side-platform-medium", replay_prefix(data, record), record, 0, easier[0])
    print("Yoshi ditto, Nair into Fair and rendered five-hit KO through Medium passed")


def check_buffered_jabs(check, archive):
    # Game 1, frame 3070. Yoshi can buffer the second jab in the
    # first punch's hitlag. They are separate attacks even with
    # multihits disabled. Replay the handoff from both sides of impact.
    for handoff in (5530, 5531):
        punches = check.search(archive, handoff, second=JAB, limit=1)
        direct = [r[0] for r in punches if len(r) == 1]
        assert direct and all([h[0] for h in b["hits"] if h[3]][:2] == [JAB, JAB] for b in direct)
        assert any(b["hits"][:2] == [[JAB, 5531-handoff, 3 if handoff < 5531 else 0, True],
                                     [JAB, 5543-handoff, 8 if handoff < 5531 else 5, True]]
                   and b["difficulty"] == EASY for b in direct)


def check_platform_chase(check, archive):
    check_buffered_jabs(check, archive)

    # Game 1, Yoshi's up tilt on Falcon at the left side platform. The
    # moment on the next frame starts in hitlag. Check both handoffs.
    before, impact = 4759, 4760
    assert frames(archive, 0)[impact] == (0xc7, 1, 37)
    assert frames(archive, 1)[impact][2] == 33
    for record in (before, impact):
        routes = check.search(archive, record, second=FAIR, reaction=0)
        chases = [r for r in routes if len(r) > 4]
        assert chases and any(all(sum(h[3] for h in b["hits"]) > 2 for b in r) for r in chases)
        for route in chases:
            for b in route:
                assert [m for m, _, _, new in b["hits"] if new][:2] == [UP_TILT, FAIR]
    # The default reaction must be honored even when reaching the
    # platform and starting the swing require a shared commitment.
    normal = check.search(archive, impact, second=FAIR)
    longer = max(normal, key=len)
    assert len(longer) > 4

    # The practical pass can use a shared takeoff, coast into the
    # directional attack and cover a second landing on a later roll.
    # The hardest of the paths must still be playable through Hard.
    practice = check.search(archive, impact, second=FAIR, practical=True)
    # The first finishing attempts on one roll may all strand the
    # attacker. Look for a covered version that avoids that risk.
    readable = max((r for r in practice if all(b["difficulty"] <= HARD and not b["attackerAtRisk"]
                    and (not b["ko"] or b["returned"]) for b in r)), key=len)
    assert len(readable) > 4
    assert all([m for m, _, _, new in b["hits"] if new][:2] == [UP_TILT, FAIR] for b in readable)
    # In-place and missed tech used to require a one-poll dip to
    # neutral on Nair. Neither should need a flick or an instant read.
    assert all(not any(c[0] in (0, 1, 3, 10) for c in b["cues"]) for b in readable)

    # The two-port input records in this excerpt precede the first chat.
    data = archive.read_bytes()
    size, = struct.unpack_from("<I", data, 24)
    recording = zlib.decompress(data[32:28+size])

    def prefix(length):
        assert all(recording[at:at+3] == b"\x12\x08\x00" for at in range(400, 400+11*length, 11))
        return recording[:400+11*length]

    for best, delay in [(chases[-1], 0), (longer, 18), (readable, 18)]:
        length = impact + max(len(pads(b)) for b in best) + 10
        check.replay(prefix(length), impact, best, delay)
        print(f"Remix side platform, {delay} frames of reaction, {len(best)} paths passed", flush=True)

    # Game 2, frame 668. Release the stick instead of braking across
    # the gate and land Nair without a double jump. Keeping multihits
    # enabled should still leave room for this single-hit route.
    record = 10450
    assert frames(archive, 0)[record] == (0xc7, -1, 32)
    assert frames(archive, 1)[record][2] == 30
    sequence = [UP_TILT, BAIR, NAIR, DASH, FAIR]
    rendered = set()
    for cap in (3, 1):
        routes = check.search(archive, record, limit=cap)
        if cap == 3:
            # The default search used to send every playable KO through
            # the same Bair -> Nair link. Check actual choices after the
            # fixed opener, ignoring later hits of a single attack.
            starts = {tuple(m for m, _, _, fresh in r[0]["hits"] if fresh)[:2]
                      for r in routes if len(r) == 1 and r[0]["ko"] and r[0]["returned"]
                      and r[0]["difficulty"] <= HARD}
            assert len({path[1] for path in starts if len(path) > 1}) >= 2, starts
        winners = [r[0] for r in routes if len(r) == 1 and r[0]["ko"] and r[0]["returned"] and
                   [h[0] for h in r[0]["hits"]] == sequence]
        original = next(b for b in winners if b["difficulty"] == TAS and any(c[0] == 7 for c in b["cues"]))
        easier = min(winners, key=lambda b: b["difficulty"])
        assert easier["difficulty"] <= MEDIUM and easier["inputs"] != original["inputs"]
        assert not any(c[0] in (0, 1, 3, 6, 7) for c in easier["cues"])
        # Require some room to come off drift for neutral air. Measure
        # the actual stick samples independently of the displayed grade.
        start, end = (h[1] for h in easier["hits"][1:3])
        stick = [p for p, _ in pads(easier)]
        press = max(i for i in range(start, end) if stick[i] & 0x80000000)
        left = right = press
        while left > start and not stick[left-1] & 0xffff:
            left -= 1
        while right+1 < len(stick) and not stick[right+1] & 0xffff:
            right += 1
        assert not stick[press] & 0xffff and right-left+1 >= 8
        if easier["inputs"] in rendered:
            continue
        rendered.add(easier["inputs"])
        replay = replay_ko(check, prefix(record + len(pads(easier)) + 10), record, 30, easier, "falling-nair")
        assert not any(replay[record+t][0] in (0x18, 0x19) for t in range(start, end+1))
        assert replay[record+end][0] == 0xd1
    print("Remix falling Nair, five-hit KO and return passed", flush=True)


def render_debug_route(check, name, data, record, player, branch):
    # The new controller track can outlast the original debug export.
    # These two-player clips contain one uncompressed sync per poll.
    split = 400 + 11*record
    assert data[268] == 2 and all(data[i:i+3] == b"\x12\x08\0" for i in range(400, split, 11))
    modified = bytearray(data[:split])
    for p, d in pads(branch) + [(0, 0)]*30:
        modified += b"\x12\x08\0" + struct.pack("<II", d if player else p, p if player else d)
    modified += b"\x14\0" + data[264:268]
    archive = check.convert(name, modified)
    verify_branch(archive, record, branch, player, 1-player)
    return archive


def check_late_aerial(check, replay):
    from combo_debug import report
    data = replay.read_bytes()
    info = report(data)
    record = info["request"]["record"]
    assert (info["game"], info["frame"], info["request"]["player"]) == (1, 7030, 0)
    archive = check.convert("late-aerial", data)
    assert frames(archive, 1)[record][2] == 45
    lines = [r[0] for practical in (False, True)
             for r in check.search(archive, record, practical=practical) if len(r) == 1]
    # Keep both the existing drill routes and a clean Nair. The late
    # hit must turn up in an open search, without forcing either move.
    followups = [b for b in lines if len(b["hits"]) >= 2]
    assert any(b["ko"] and b["returned"] and b["hits"][1][0] == DAIR for b in followups)
    assert any(b["hits"][1][0] == NAIR and b["hits"][1][2] == 14 for b in followups)

    def weak_ko(b):
        return (b["ko"] and b["returned"] and b["difficulty"] <= MEDIUM and
                [h[0] for h in b["hits"]] == [FAIR, NAIR, FAIR] and b["hits"][1][2] == 11)

    branch = min((b for b in lines if weak_ko(b)), key=lambda b: (b["difficulty"], b["koFrame"]))
    rendered = render_debug_route(check, "weak-nair", data, record, 0, branch)
    player = dict(fighter_states(rendered, 0))
    target = dict(fighter_states(rendered, 1))
    nair, fair = (record+h[1] for h in branch["hits"][1:])
    # Full jump through the platform, one uninterrupted Nair through
    # the weak phase (frame 9 onward), then land and jump for Fair.
    takeoff = next(t for t in range(record, nair) if player[t][4] in (0x16, 0x17))
    assert player[takeoff][8] > 70  # vertical speed of a full hop
    assert not any(player[t][4] in (0x18, 0x19) for t in range(record, nair+1))
    assert all(player[t][4] == 0xd1 for t in range(nair-8, nair+1))
    assert any(not player[t][-1] and player[t][7] > 800 for t in range(nair, fair))
    assert player[fair][4] == 0xd2 and target[fair-1][11] > 1
    assert target[nair-1][11] > 1 and target[nair][9:11] == (56, 2) and target[fair][10] == 3
    end = player[record+len(pads(branch))]
    assert end[4] > 9 and not end[-1]
    forced = check.search(archive, record, practical=True, second=NAIR, finish=FAIR, limit=1)
    assert any(len(r) == 1 and weak_ko(r[0]) for r in forced)
    print("Full-hop weak Nair into Fair, safe KO and distinct drill follow-ups passed", flush=True)


def check_falcon(check, replay):
    # The two debug recordings start from the same match but have
    # different controller tracks after the first handoff.
    from combo_debug import report
    data = replay.read_bytes()
    info = report(data)
    request = info["request"]
    record = request["record"]
    assert info["game"] == 1 and info["frame"] in (4103, 4535)
    assert request["player"] == 1 and request["opponent"] == 0
    assert request["first"] == 20 and request["second"] == request["finish"] == 0
    archive = check.convert("falcon", data)
    lines = []
    for practical in (False, True):
        routes = check.search(archive, record, player=1, practical=practical)
        lines.extend(r[0] for r in routes if len(r) == 1)

    def render(name, moves, max_level=HARD, spike=False):
        candidates = [b for b in lines if b["difficulty"] <= max_level and
                      [h[0] for h in b["hits"]] == moves and
                      (b["won"] or (spike and b["recovery"] == FAILED and not b["attackerAtRisk"]))]
        assert candidates, (info["frame"], moves)
        branch = min(candidates, key=lambda b: (b["difficulty"], b["koFrame"]))
        path = render_debug_route(check, name, data, record, 1, branch)
        player = frames(path, 1)
        victim = dict(fighter_states(path, 0))
        for _, t, _, _ in branch["hits"]:
            assert victim[record+t][10] == victim[record][10] + sum(
                0 < h[1] <= t for h in branch["hits"])
        assert all(not 0xd6 <= player[i][0] <= 0xdb for i in range(record, record+len(pads(branch))))
        print(f"Falcon {name} verified, {victim[record+branch['hits'][-1][1]][9]}%", flush=True)
        return branch, player, victim

    if info["frame"] == 4103:
        assert frames(archive, 1)[record] == (0xa7, 1, 0)
        dive, player, _ = render("dive", [F_THROW, UAIR, F_TILT, UAIR, UP_SMASH, UAIR, UAIR, UP_B], TAS)
        start, finish = (record+h[1] for h in dive["hits"][3:5])
        # This aerial autocancels. A downward tap right at the floor
        # used to give a slower heavy landing on precisely the same tick.
        assert next(player[i][0] for i in range(start, finish) if player[i][0] in (0x1f, 0x20)) == 0x1f
        grab, _, victim = render("regrab", [F_THROW, FAIR, F_THROW, UAIR, DAIR], spike=True)
        start, finish = (record+h[1] for h in grab["hits"][1:3])
        caught = next(i for i in range(start, finish) if victim[i][4] == 0xab)
        assert victim[caught-1][-1] and victim[caught-1][11] > 1
        # The same grab box can lead to two different throws. An
        # open search must also be able to turn a falling catch around.
        assert any(b["difficulty"] <= HARD and len(b["hits"]) >= 3 and
                   b["hits"][-1][0] == B_THROW and NAIR <= b["hits"][-2][0] <= DAIR
                   for b in lines)
        # A finisher goal must still leave room to find the setup.
        forced = check.search(archive, record, player=1, finish=UP_B)
        assert all(b["hits"][-1][0] == UP_B for r in forced for b in r)
        assert any(len(r) == 1 and r[0]["won"] for r in forced)
        print("Falcon Dive finisher goal passed", flush=True)
    else:
        assert frames(archive, 0)[record][2] == 51
        render("juggle", [UP_SMASH, UAIR, UAIR, UAIR, DAIR], MEDIUM)
        render("early-spike", [UP_SMASH, FAIR, FAIR, DAIR], MEDIUM)
        fair, _, _ = render("two-kicks", [UP_SMASH, FAIR, FAIR, UAIR, DAIR], MEDIUM)
        assert not fair["hits"][2][3]
        assert any(b["won"] and b["difficulty"] <= HARD and b["hits"][-1][0] == UP_B for b in lines)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", type=Path, default=ROOT / "Bin/Release/RMG-K")
    parser.add_argument("--us", type=Path)
    parser.add_argument("--remix", type=Path)
    parser.add_argument("--yoshi-ditto", type=Path, metavar="KREC")
    parser.add_argument("--platform-chase", type=Path, metavar="RMGR")
    parser.add_argument("--late-aerial", type=Path, metavar="KREC",
                        help="Yoshi vs Jigglypuff debug export at game 1 frame 7030")
    parser.add_argument("--nearby-timing", type=Path, metavar="KREC",
                        help="Yoshi vs Ness at game 1 frame 888")
    parser.add_argument("--falcon", type=Path, nargs="+", metavar="KREC",
                        help="Falcon debug exports for game 1 at frame 4103 or 4535")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="combo-test-") as directory:
        if args.nearby_timing:
            if not args.remix:
                parser.error("--nearby-timing requires --remix")
            check_nearby_timing(Check(args.exe, args.remix, directory), args.nearby_timing)
            return
        if args.late_aerial:
            if not args.remix:
                parser.error("--late-aerial requires --remix")
            check_late_aerial(Check(args.exe, args.remix, directory), args.late_aerial)
            return
        if args.falcon:
            if not args.remix:
                parser.error("--falcon requires --remix")
            for replay in args.falcon:
                check_falcon(Check(args.exe, args.remix, directory), replay)
            return
        if args.platform_chase:
            if not args.remix:
                parser.error("--platform-chase requires --remix")
            check_platform_chase(Check(args.exe, args.remix, directory), args.platform_chase.resolve())
            return
        if args.yoshi_ditto:
            if not args.remix:
                parser.error("--yoshi-ditto requires --remix")
            check_yoshi_ditto(Check(args.exe, args.remix, directory), args.yoshi_ditto)
            return
        if not args.us:
            parser.error("provide --us or use --remix with --yoshi-ditto / --platform-chase / --late-aerial / --nearby-timing / --falcon")
        check_us(Check(args.exe, args.us, directory))
        if args.remix:
            check = Check(args.exe, args.remix, directory)
            check.reject(check.folder / "us.rmgr", "ROM mismatch")
            recording = (EXAMPLES / "remix-tech-right.krec").read_bytes()
            archive = check.convert("remix", recording)
            routes = check.search(archive, 1449, reaction=0)
            chase = next(r for r in routes if len(r) > 1)
            assert chase[0]["hits"][0] == [UP_SMASH, 0, 0, True]
            assert all(b["conditional"] for b in chase)
            assert all(b["difficulty"] == TAS for b in chase)
            check.replay(recording, 1449, chase, 0)
            print("Remix continuation from hitlag and four-way tech chase passed")


if __name__ == "__main__":
    main()
