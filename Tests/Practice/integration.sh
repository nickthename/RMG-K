#!/bin/sh
# Run after a Linux release build and local install.
set -eu
root=$(CDPATH='' cd -- "$(dirname "$0")/../.." && pwd)
out=$(mktemp -d)
trap 'rm -rf -- "$out"' EXIT
cd "$out"
cxx=${CXX:-c++}
src="$root/Source"
bin="$root/Bin/Release"
export LD_LIBRARY_PATH="$out:$bin:${LD_LIBRARY_PATH:-}" SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy
export XDG_DATA_HOME="$out" XDG_CONFIG_HOME="$out"
"$cxx" -std=c++20 -I"$src/3rdParty/mupen64plus-core/src/api" "$root/Tests/Practice/checkpoint.cpp" \
    -L"$bin/Core" -lmupen64plus -o checkpoint
ln -s "$bin/Core/libmupen64plus.so" libmupen64plus.so.2
timeout -k 1 10 ./checkpoint "$bin/Data"

build="$root/Build/Release/Source"
"$cxx" -std=c++20 -Wall -Wextra -Werror -I"$src/RMG-Core" -I"$src/n02" \
    "$root/Tests/Practice/session.cpp" "$src/RMG-Core/Practice/Session.cpp" \
    "$src/RMG-Core/Practice/Search.cpp" "$src/RMG-Core/Practice/Defense.cpp" \
    "$src/RMG-Core/Replay/Smash64Memory.cpp" "$build/n02/libn02.a" \
    "$build/3rdParty/libjuice/libjuice-static.a" -pthread -o session
timeout -k 1 10 ./session
