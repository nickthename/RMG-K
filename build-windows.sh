#!/usr/bin/env bash
# Run from an updated MSYS2 UCRT64 terminal.
set -euo pipefail
cd -- "$(dirname -- "$0")"
if [[ ${MSYSTEM:-} != UCRT64 ]]; then
    echo "Open MSYS2 UCRT64 from the Windows Start menu and run this script there." >&2
    exit 1
fi
if [[ "$PWD" == *" "* ]]; then
    echo "Move the extracted folder to a short path without spaces, such as C:\\src\\RMG-K-Practice." >&2
    exit 1
fi

packages=(make git curl)
for package in cmake gcc pkgconf freetype libpng sdl3 libusb hidapi speexdsp libsamplerate \
               nasm vulkan-headers libiconv minizip zlib curl qt6-base qt6-svg qt6-tools \
               qt6-websockets qt6-translations; do
    packages+=("mingw-w64-ucrt-x86_64-$package")
done
echo 'Checking build dependencies. Review the package list before accepting.'
pacman -S --needed "${packages[@]}"

# Follow the portable Windows build in .github/workflows/build.yml.
cmake -S . -B Build/Release -G "MSYS Makefiles" -DCMAKE_BUILD_TYPE=Release \
    -DNETPLAY=ON -DUSE_ANGRYLION=ON -DPORTABLE_INSTALL=ON
cmake --build Build/Release --parallel "${JOBS:-4}"
cmake --install Build/Release --strip --prefix "$PWD"
cmake --build Build/Release --target bundle_dependencies
test -f Bin/Release/RMG-K.exe
test -f Bin/Release/Core/mupen64plus.dll
touch Bin/Release/portable.txt
echo
echo "Built successfully. Open $(cygpath -w "$PWD/Bin/Release/RMG-K.exe")"
