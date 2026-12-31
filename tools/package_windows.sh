#!/bin/sh
# Makes a zip for 64-bit Windows, from macOS or Linux. Needs CMake, mingw-w64, zip
# and the source of SDL3 (https://github.com/libsdl-org/SDL/releases).
# Usage: tools/package_windows.sh path/to/SDL3-source
set -e
[ -f "$1/include/SDL3/SDL.h" ] || { echo "Usage: $0 path/to/SDL3-source" >&2; exit 1; }
sdl=$(cd "$1" && pwd)
cd "$(dirname "$0")/.."
top=$PWD; out=$top/build-windows; name=PDF-Reader-Windows
tool=-DCMAKE_TOOLCHAIN_FILE=$top/cmake/windows-x64.cmake

cmake -S "$sdl" -B "$out/sdl" "$tool" -DCMAKE_BUILD_TYPE=Release -DSDL_SHARED=ON -DSDL_STATIC=OFF \
  -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF -DSDL_HIDAPI_LIBUSB=OFF -DCMAKE_INSTALL_PREFIX="$out/sdl3" >/dev/null
cmake --build "$out/sdl" -j8 >/dev/null
cmake --install "$out/sdl" --strip >/dev/null
cmake -S . -B "$out/reader" "$tool" -DSDL3_DIR="$out/sdl3/lib/cmake/SDL3" >/dev/null
cmake --build "$out/reader" --target reader -j8

rm -rf "$out/$name" "$out/$name.zip"
mkdir "$out/$name" "$out/$name/licenses"
x86_64-w64-mingw32-strip -o "$out/$name/PDF Reader.exe" "$out/reader/reader.exe"
cp "$out/sdl3/bin/SDL3.dll" "$out/$name/"
# Text files get Windows line ends.
crlf() { awk '{ sub(/\r$/, ""); printf "%s\r\n", $0 }' "$1" > "$2"; }
crlf LICENSE "$out/$name/licenses/PDF Reader.txt"
crlf "$sdl/LICENSE.txt" "$out/$name/licenses/SDL3.txt"
runtime=$(dirname "$(dirname "$(readlink -f "$(command -v x86_64-w64-mingw32-gcc)")")")/../COPYING
[ ! -f "$runtime" ] || crlf "$runtime" "$out/$name/licenses/mingw-w64.txt"
crlf tools/windows_readme.txt "$out/$name/README.txt"
(cd "$out" && zip -qrX "$name.zip" "$name")
echo "$out/$name.zip"
