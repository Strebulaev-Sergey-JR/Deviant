#!/usr/bin/env bash
# Builds Deviant's own light Steam: the libraries a game loads as Valve's client.
# Usage: steamclient.sh OUTPUT_FOLDER ARCHITECTURE...
# with arm64ec (64-bit games on a phone), i386 (32-bit games) and x86_64 (for the tests).
set -euo pipefail

TOOLCHAIN=llvm-mingw-20260721-ucrt-ubuntu-22.04-x86_64
TOOLCHAIN_SHA256=4a9fd7ac5bda8a0a514f33c4ad7864a76e58c56ed958be18221c5ca0ac0a2b10

out=$(realpath -m "$1")
shift
here=$(realpath "$(dirname "$0")/../native/steam")
work=${D3D_WORK:-$(mktemp -d)}
mkdir -p "$work" "$out"
cd "$work"

if [ ! -d "$TOOLCHAIN" ]; then
  curl -fsSL --retry 5 --retry-all-errors -o toolchain.tar.xz "https://github.com/mstorsjo/llvm-mingw/releases/download/20260721/$TOOLCHAIN.tar.xz"
  echo "$TOOLCHAIN_SHA256  toolchain.tar.xz" | sha256sum -c -
  tar -xJf toolchain.tar.xz
  rm toolchain.tar.xz
fi
export PATH="$work/$TOOLCHAIN/bin:$PATH"

mkdir -p steamclient
python3 -B "$here/make.py" tables "$here/src/calls.h" steamclient/tables.inc
# What the app compares with the names a game carries.
python3 -B "$here/make.py" versions "$out/versions.txt"

build() {
  local triple=$1 file=$2
  shift 2
  "$triple-clang++" "$@" -std=c++20 -O2 -fno-exceptions -fno-rtti -ffunction-sections -fdata-sections -D_WIN32_WINNT=0x0A00 \
    -Wall -Wextra -Wno-unused-parameter -Isteamclient -shared -static -s -Wl,--gc-sections,--enable-stdcall-fixup,--kill-at,--file-alignment=4096 \
    -o "$out/$file" "$here/src/steamclient.def" "$here"/src/*.cpp -lws2_32
  [[ $(llvm-readobj --file-headers "$out/$file") == *'FileAlignment: 4096'* ]]
}

for architecture in "$@"; do
  case $architecture in
    arm64ec) build arm64ec-w64-mingw32 steamclient64.dll -march=armv8-a ;;
    x86_64) build x86_64-w64-mingw32 steamclient64.dll -march=x86-64-v2 ;;
    i386) build i686-w64-mingw32 steamclient.dll -march=nocona -mfpmath=sse -mstackrealign ;;
    *) echo "unknown architecture $architecture"; exit 2 ;;
  esac
done
ls -l "$out"
