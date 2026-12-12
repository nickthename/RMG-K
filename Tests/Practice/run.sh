#!/bin/sh
set -eu
root=$(CDPATH='' cd -- "$(dirname "$0")/../.." && pwd)
out=$(mktemp -d)
trap 'rm -f "$out/test"; rmdir "$out"' EXIT
cxx=${CXX:-c++}
src="$root/Source/RMG-Core"
"$cxx" -std=c++20 -Wall -Wextra -Werror -I"$src" ${CXXFLAGS:-} -UNDEBUG \
    "$root/Tests/Practice/practice.cpp" "$src/Practice/Search.cpp" \
    "$src/Practice/Rmgr.cpp" "$src/Practice/Defense.cpp" -lz -o "$out/test"
"$out/test" "$@"
