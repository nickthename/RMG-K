"""Inspect a Combo Finder debug KREC. Supply --rom to replay and rerun the search."""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import tempfile

from combos import ROOT, Check, check_coverage, verify_branch


def report(data):
    if data[:4] != b"KRC1" or data[-8:] != b"RMGKEND1":
        raise ValueError("Missing KREC metadata")
    size, = struct.unpack_from("<I", data, len(data)-12)
    start = len(data)-12-size
    if start < 414 or data[start-8:start] != b"RMGKMETA":
        raise ValueError("Invalid KREC metadata")
    info = json.loads(data[start:-12]).get("comboDebug", {})
    if info.get("schema") != 1:
        raise ValueError("No supported Combo Finder report")
    return info


def reproduce(info, data, check):
    request = info["request"]
    print("Playing the exported recording…", flush=True)
    archive = check.convert("debug", data)
    branches = info["branches"]
    if branches:
        check_coverage(branches, request["reaction"])
        verify_branch(archive, request["record"], branches[info["selectedBranch"]],
                      request["player"], request["opponent"])
        print("Selected path verified in the renderer.", flush=True)
    matches = []
    for practical in (False, True):
        name = "Practical" if practical else "Unrestricted"
        print(f"{name} search…", flush=True)
        command = json.dumps(dict(request, practical=practical))
        count = 0
        for row in check.run(archive, "--combo-search", command):
            if not row.startswith(("COMBO ", "OPENER ")):
                continue
            route = json.loads(row.split(" ", 1)[1])["branches"]
            check_coverage(route, request["reaction"])
            count += 1
            if branches and [b["inputs"] for b in route] == [b["inputs"] for b in branches]:
                if name not in matches:
                    matches.append(name)
        print(f"{count} worker result{'s' if count != 1 else ''}")
    if matches:
        print("All exported input tracks reproduced by " + " and ".join(matches) + ".")
    elif branches:
        print("The selected path played correctly, but this search did not rediscover all input tracks.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("recording", type=Path)
    parser.add_argument("--rom", type=Path, help="matching local ROM, requires a working OpenGL display")
    parser.add_argument("--exe", type=Path, default=ROOT / "Bin/Release/RMG-K",
                        help="RMG-K executable for --rom")
    parser.add_argument("--json", action="store_true", help="print all details including input tracks")
    args = parser.parse_args()
    data = args.recording.read_bytes()
    info = report(data)
    if args.json:
        print(json.dumps(info, indent=2, ensure_ascii=False))
    else:
        print(f'{info["build"]} · ROM {info["romMD5"]} · Game {info["game"]} · Frame {info["frame"]}')
        print(json.dumps(info["request"]))
        print(f'{info["filter"]} · {len(info["results"])} visible · Combo frame {info["comboFrame"]}')
        for i, branch in enumerate(info["branches"]):
            print("*" if i == info["selectedBranch"] else "-", branch["description"])
            print(branch["difficultyReasons"])
    if args.rom:
        if hashlib.md5(args.rom.read_bytes()).hexdigest() != info["romMD5"]:
            parser.error("The ROM doesn't match the report")
        with tempfile.TemporaryDirectory(prefix="combo-debug-") as folder:
            reproduce(info, data, Check(args.exe, args.rom, folder))


if __name__ == "__main__":
    main()
