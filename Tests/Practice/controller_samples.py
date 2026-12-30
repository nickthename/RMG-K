"""Measure aerial inputs in local two-player Replay Practice recordings.

Use original human matches. A solver demonstration is not an independent sample.
Only aggregates are printed. The recording, player names and chat stay local.
"""
import argparse
from collections import Counter, namedtuple
from pathlib import Path
import struct
import tempfile
import zlib

from combos import Check, ROOT, fighter_states

A = 0x8000
NAIR, DAIR = 0xd1, 0xd5
YOSHI = 6
# Field order from combos.fighter_states.
Fighter = namedtuple("Fighter", "present human character stocks action facing x y vy damage hits stun lag air")


def controllers(archive):
    """Retain poll numbers, including empty delay records. Skip non-input data."""
    raw = archive.read_bytes()
    if raw[:8] not in (b"RMGR\x81LAB", b"RMGR\x80LAB"):
        raise ValueError("A Replay Practice archive is required")
    length, = struct.unpack_from("<I", raw, 24)
    krec = zlib.decompress(raw[32:28+length])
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


def reversal(a, b):
    # Same per-axis test as ComboDifficulty.cpp.
    return any(x*y < 0 and abs(x-y) >= 108 for x, y in zip(a[:2], b[:2]))


def release(pads, at):
    """Samples below strong X between two nearby holds in the same direction."""
    def held(step):
        for gap in range(1, 13):
            i = at+step*gap
            if not 0 <= i < len(pads) or abs(pads[i][1]) >= 55:
                break
            if abs(pads[i][0]) >= 55:
                return i
        return None

    left, right = held(-1), held(1)
    if (left is not None and right is not None and pads[left][0]*pads[right][0] > 0
            and max(map(abs, pads[at][:2])) < 55):
        return right-left-1
    return None


def measure(archive, stats, gaps, cancels):
    # The stored state at record n precedes controller poll n. Confirm
    # the rising A press on poll n-1, not just a change in animation.
    fighters = [{i: Fighter(*values) for i, values in fighter_states(archive, p)} for p in range(2)]
    for port, pads in enumerate(controllers(archive)):
        user, target = fighters[port], fighters[1-port]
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
            if not 1 <= t < len(pads)-1 or not (pads[t][2] & ~pads[t-1][2] & A):
                continue
            stats["presses"] += 1
            turn = reversal(pads[t-1], pads[t]) or reversal(pads[t], pads[t+1])
            stats["turns"] += turn
            if not hit:
                continue
            stats["connected"] += 1
            stats["connected turns"] += turn
            if move == NAIR:
                gap = release(pads, t)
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
    args = parser.parse_args()
    stats, gaps, cancels = Counter(), Counter(), Counter()
    for source in args.recordings:
        with tempfile.TemporaryDirectory(prefix="controller-samples-") as folder:
            if source.suffix.lower() == ".krec":
                if not args.rom:
                    parser.error("KREC conversion needs --rom and a working display")
                source = Check(args.exe, args.rom, folder).convert("match", source.read_bytes())
            measure(source, stats, gaps, cancels)
    print(f"{stats['aerials']} aerials, {stats['damage']} with opponent damage during the animation")
    print(f"{stats['turns']}/{stats['presses']} reversed on the A press or the next frame")
    print(f"{stats['connected turns']}/{stats['connected']} reversed among those with damage")
    print("Nair same-direction drift gaps", dict(sorted(gaps.items())), "(frames, counts)")
    print("Yoshi double jump to aerial", dict(sorted(cancels.items())), "(frames, counts)")


if __name__ == "__main__":
    main()
