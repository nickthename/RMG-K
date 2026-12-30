"""Measure execution during multi-hit strings in local two-player Replay Practice recordings.

Use original human matches. A solver demonstration is not an independent sample.
Only aggregates are printed. The recording, player names and chat stay local.
"""
import argparse
import hashlib
from collections import Counter, namedtuple
from itertools import groupby
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import zlib

from combo_debug import report
from combos import Check, ROOT, indexed_fighters

A = 0x8000
NAIR, DAIR = 0xd1, 0xd5
YOSHI = 6
# Field order from combos.indexed_fighters.
Fighter = namedtuple("Fighter", "present human character stocks action facing x y vy damage hits stun lag air")


def recording(source):
    raw = source.read_bytes()
    if raw[:4] in (b"KRC0", b"KRC1"):
        return raw
    if raw[:8] not in (b"RMGR\x81LAB", b"RMGR\x80LAB"):
        raise ValueError("A Replay Practice archive is required")
    length, = struct.unpack_from("<I", raw, 24)
    return zlib.decompress(raw[32:28+length])


def demonstration(data):
    if not data.endswith(b"RMGKEND1"):
        return False
    try:
        report(data)
    except ValueError:
        return False
    return True


def controllers(krec):
    """Retain poll numbers, including empty delay records. Skip non-input data."""
    if krec[:4] not in (b"KRC0", b"KRC1") or struct.unpack_from("<i", krec, 268)[0] != 2:
        raise ValueError("Expected a two-player recording")
    at = 400 if krec[:4] == b"KRC1" else 272
    tracks = ([], [])
    while at < len(krec):
        code = krec[at]
        at += 1
        if code == 0x12:
            size, = struct.unpack_from("<H", krec, at)
            at += 2
            if size not in (0, 8):
                raise ValueError("Unexpected controller record size")
            for port, track in enumerate(tracks):
                y, x, buttons = struct.unpack_from("<bbH", krec, at+4*port) if size else (0, 0, 0)
                track.append((x, y, buttons))
            at += size
        elif code in (0x16, 0x17, 0x18):
            at += 4 + struct.unpack_from("<I", krec, at)[0]
        elif code in (0x08, 0x14):
            at = krec.index(b"\0", at)+1
            at = krec.index(b"\0", at)+1 if code == 0x08 else at+4
        else:
            break
    return tracks


def varied_stick(pads, records):
    """Require evidence of intermediate stick travel during this game."""
    # Check each player separately, ignoring menus. A digital pad can
    # supply diagonals, walk modifiers or a few fixed tilt strengths.
    # Exclude low-variety samples from ALL stats, including button timing.
    strengths = set()
    for i in records:
        for axis in pads[i][:2]:
            if 8 <= abs(axis) < 72:
                strengths.add(abs(axis))
        if len(strengths) >= 12:
            return True
    return False


def reversal(a, b):
    # Opposite firm positions on an axis. A small overshoot is a release.
    return any(x*y < 0 and min(abs(x), abs(y)) >= 55 for x, y in zip(a[:2], b[:2]))


def release(pads, at, records=None):
    """Samples below strong X between two nearby holds in the same direction."""
    def held(step):
        for gap in range(1, 13):
            i = at+step*gap
            if not 0 <= i < len(pads) or (records is not None and i not in records):
                break
            if abs(pads[i][1]) >= 55:
                break
            if abs(pads[i][0]) >= 55:
                return i
        return None

    left, right = held(-1), held(1)
    if (left is not None and right is not None and pads[left][0]*pads[right][0] > 0
            and max(map(abs, pads[at][:2])) < 55):
        return right-left-1
    return None


def hit_sequences(user, target):
    """Consecutive damage events counted together by the game, including multihits."""
    hits = []
    for i, actor in user.items():
        if i-1 not in user:
            if len(hits) >= 2:
                yield hits
            hits = []
            continue
        old, new = target[i-1], target[i]
        if (not actor.present or not actor.human or not new.present or not new.human
                or actor.stocks != user[i-1].stocks or new.stocks != old.stocks
                or actor.damage > user[i-1].damage or not new.hits or new.hits < old.hits):
            if len(hits) >= 2:
                yield hits
            hits = []
            continue
        if new.damage <= old.damage:
            continue
        if hits and new.hits <= target[hits[-1]].hits:
            if len(hits) >= 2:
                yield hits
            hits = []
        hits.append(i)
    if len(hits) >= 2:
        yield hits


def movement(pads, start, end, counts):
    # Treat holds as a single command. Compare repeated presses of the
    # same physical button separately from chords and different buttons.
    last_press = None
    last_axis = [None, None]
    center = None
    for i in range(start, end):
        x, y, buttons = pads[i]
        edge = buttons & ~(pads[i-1][2] if i else 0) & 0xe03f
        if edge:
            if edge & (edge-1):
                counts["chords"] += 1
            if last_press is not None:
                at, held = last_press
                if i-at <= 12:
                    counts["repeat" if held & edge else "different", i-at] += 1
            last_press = i, edge
        if max(abs(x), abs(y)) < 24:
            center = i
        turns, releases = [], []
        for axis, value in enumerate((x, y)):
            if abs(value) < 55:
                continue
            if last_axis[axis] is not None:
                at, old = last_axis[axis]
                if i-at <= 12:
                    if old*value < 0:
                        turns.append(i-at)
                    elif center is not None and center > at:
                        releases.append(i-at-1)
            last_axis[axis] = i, value
        # A diagonal can cross both axes on the same poll.
        if turns:
            counts["cross", min(turns)] += 1
        elif releases:
            counts["release", min(releases)] += 1


def measure_sequences(user, target, pads, stats, segments):
    for hits in hit_sequences(user, target):
        stats["sequences"] += 1
        stats["contacts"] += len(hits)
        # Count accepted normal attack and grab starts separately from
        # the combo counter. A single attack may hit several times.
        moves = 0
        for i in range(hits[0]+1, hits[-1]+1):
            action = user[i].action
            if action == user[i-1].action:
                continue
            if 0xbe <= action <= 0xd5 or action == 0xa6:
                moves += 1
                stats["aerial" if action >= 0xd1 else "ground"] += 1
                if user[i-1].action in (0x18, 0x19):
                    at = i-1
                    while at-1 in user and user[at-1].action in (0x18, 0x19):
                        at -= 1
                    stats["jump", min(i-at, 12)] += 1
        if moves:
            stats["followups"] += 1
            stats["character", user[hits[0]].character] += 1
            movement(pads, hits[0], hits[-1], stats)
            if segments is not None:
                # Keep both axes and all buttons. No recording metadata
                # or opponent inputs are needed for the controller test.
                segments.append([(b << 16) | ((x & 255) << 8) | (y & 255)
                                 for x, y, b in pads[hits[0]:hits[-1]]])


def check_ratings(segments):
    with tempfile.TemporaryDirectory(prefix="practice-ratings-") as folder:
        exe = Path(folder) / "ratings"
        source = ROOT / "Source"
        subprocess.run([os.environ.get("CXX", "c++"), "-std=c++20", "-I", source,
                        "-I", source / "RMG-Core", Path(__file__).with_name("input_ratings.cpp"),
                        source / "RMG/Utilities/KailleraExport/ComboDifficulty.cpp", "-o", exe], check=True)
        text = "".join(f"{len(line)} " + " ".join(map(str, line)) + "\n" for line in segments)
        result = subprocess.run([exe], input=text, text=True, capture_output=True, check=True)
        print(result.stdout.strip())


def measure(archive, stats, gaps, cancels, data=None, segments=None):
    tracks = controllers(data if data is not None else recording(archive))
    for _, group in groupby(indexed_fighters(archive, (0, 1)), key=lambda row: row[1]):
        stats["games"] += 1
        fighters = ({}, {})
        for i, _, pair in group:
            for port, values in enumerate(pair):
                fighters[port][i] = Fighter(*values)
        for port, pads in enumerate(tracks):
            user, target = fighters[port], fighters[1-port]
            if not varied_stick(pads, user):
                stats["excluded"] += 1
                continue
            measure_sequences(user, target, pads, stats, segments)
            measure_player(user, target, pads, stats, gaps, cancels)


def measure_player(user, target, pads, stats, gaps, cancels):
    # The stored state at record n precedes controller poll n. Confirm
    # the rising A press on poll n-1, not just a change in animation.
    for i, actor in user.items():
        move = actor.action
        if (not actor.present or not actor.human or not target[i].present or not target[i].human
                or not NAIR <= move <= DAIR or i-1 not in user or user[i-1].action == move):
            continue
        stats["aerials"] += 1
        hit = False
        for j in range(i, i+60):
            if j not in user or user[j].action != move:
                break
            old, new = target[j-1], target[j]
            if new.damage > old.damage and new.hits and new.stocks == old.stocks:
                hit = True
                break
        stats["damage"] += hit
        t = i-1
        if t-1 not in user or not (pads[t][2] & ~pads[t-1][2] & A):
            continue
        turn = reversal(pads[t-1], pads[t]) or reversal(pads[t], pads[t+1])
        stats["presses"] += 1
        stats["turns"] += turn
        # A single sharp turn and two opposite commands around an
        # attack place very different demands on a thumbstick.
        before, press, after = pads[t-1:t+2]
        sweep = (before[0]*after[0] < 0 and min(abs(before[0]), abs(after[0])) >= 60
                 and abs(press[1]) >= 55)
        stats["sweeps"] += sweep
        if not hit:
            continue
        stats["connected"] += 1
        stats["connected turns"] += turn
        if move == NAIR:
            gap = release(pads, t, user)
            if gap is not None:
                gaps[gap] += 1
        if actor.character == YOSHI:
            # Count actual double-jump animation frames, excluding
            # normal falls, ignored jump presses and long jumps.
            jump = 0
            while jump <= 6 and t-jump in user and user[t-jump].action in (0x18, 0x19):
                jump += 1
            if 1 <= jump <= 6:
                cancels[jump] += 1


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("recordings", type=Path, nargs="+")
    parser.add_argument("--rom", type=Path, help="matching ROM for local KREC conversion")
    parser.add_argument("--exe", type=Path, default=ROOT / "Bin/Release/RMG-K")
    parser.add_argument("--check-ratings", action="store_true", help="compare against Combo Finder (needs C++20)")
    parser.add_argument("--aerials", action="store_true", help="also report individual aerial inputs")
    args = parser.parse_args()
    segments = [] if args.check_ratings else None
    stats, gaps, cancels = Counter(), Counter(), Counter()
    seen = set()
    # Prefer the existing match index when given a KREC and its archive.
    for source in sorted(args.recordings, key=lambda p: p.suffix.lower() == ".krec"):
        data = recording(source)
        if demonstration(data):
            stats["demos"] += 1
            continue
        digest = hashlib.sha256(data).digest()
        if digest in seen:
            stats["duplicates"] += 1
            continue
        seen.add(digest)
        with tempfile.TemporaryDirectory(prefix="controller-samples-") as folder:
            if source.suffix.lower() == ".krec":
                if not args.rom:
                    parser.error("KREC conversion needs --rom and a working display")
                try:
                    source = Check(args.exe, args.rom, folder).convert("match", data)
                except RuntimeError as error:
                    if "No VS matches found" not in str(error):
                        raise
                    stats["no matches"] += 1
                    continue
            measure(source, stats, gaps, cancels, data, segments)
            stats["recordings"] += 1
    print(f"{stats['recordings']} recordings, {stats['duplicates']} duplicates, "
          f"{stats['demos']} debug exports, {stats['no matches']} without a detected VS match")
    if not stats["recordings"]:
        parser.error("No matches to measure. Check the recordings and ROM.")
    print(f"{stats['games']} games, {stats['excluded']} player tracks excluded for low stick variety")
    characters = sum(1 for k in stats if isinstance(k, tuple) and k[0] == "character")
    print(f"{stats['sequences']} strings with at least two damage events, "
          f"{stats['followups']} with another attack or grab across {characters} fighters")
    print(f"{stats['ground']} grounded and {stats['aerial']} aerial follow-up actions")
    print("Frames and counts during strings with follow-ups")
    for key, label in (("cross", "Cross an axis"), ("release", "Release and return"),
                       ("repeat", "Repeat a button"), ("different", "Switch buttons"),
                       ("jump", "Jump to attack (12 includes longer jumps)")):
        print(label, {n: stats[key, n] for n in range(1, 13) if stats[key, n]})
    if segments is not None:
        check_ratings(segments)
    if not args.aerials:
        return
    print(f"{stats['aerials']} aerials, {stats['damage']} with opponent damage during the animation")
    print(f"{stats['turns']}/{stats['presses']} reversed on the A press or the next frame")
    print(f"{stats['connected turns']}/{stats['connected']} reversed among those with damage")
    print(f"{stats['sweeps']}/{stats['presses']} went from side to vertical to the opposite side in three polls")
    print("Nair same-direction drift gaps", dict(sorted(gaps.items())), "(frames, counts)")
    print("Yoshi double jump to aerial", dict(sorted(cancels.items())), "(frames, counts)")


if __name__ == "__main__":
    main()
