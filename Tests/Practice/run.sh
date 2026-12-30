#!/bin/sh
set -eu
root=$(CDPATH='' cd -- "$(dirname "$0")/../.." && pwd)
out=$(mktemp -d)
trap 'rm -f "$out/test"; rmdir "$out"' EXIT
cxx=${CXX:-c++}
src="$root/Source/RMG-Core"
"$cxx" -std=c++20 -Wall -Wextra -Werror -I"$src" -I"$root/Source" ${CXXFLAGS:-} -UNDEBUG \
    "$root/Tests/Practice/practice.cpp" "$root/Tests/Practice/combo.cpp" \
    "$root/Source/RMG/Utilities/KailleraExport/ComboPlanner.cpp" \
    "$root/Source/RMG/Utilities/KailleraExport/KrecParser.cpp" \
    "$root/Source/RMG/Utilities/KailleraExport/ComboDifficulty.cpp" \
    "$src/Practice/Search.cpp" \
    "$src/Practice/Rmgr.cpp" "$src/Practice/Defense.cpp" -lz -o "$out/test"
"$out/test" "$@"
