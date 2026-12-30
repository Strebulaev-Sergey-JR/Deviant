#!/usr/bin/env bash
# Builds the small program that deals with the Steam client inside Windows, for the phone's own
# processor: it needs no translator then, and starts at once. Usage: steam.sh OUTPUT_FOLDER
set -euo pipefail

TOOLCHAIN=llvm-mingw-20260721-ucrt-ubuntu-22.04-x86_64
TOOLCHAIN_SHA256=4a9fd7ac5bda8a0a514f33c4ad7864a76e58c56ed958be18221c5ca0ac0a2b10

out=$(realpath -m "$1")
here=$(realpath "$(dirname "$0")/../native/steam-signin")
work=${CPU_WORK:-$(mktemp -d)}
mkdir -p "$work" "$out"
cd "$work"

if [ ! -d "$TOOLCHAIN" ]; then
  curl -fsSL --retry 5 --retry-all-errors -o toolchain.tar.xz "https://github.com/mstorsjo/llvm-mingw/releases/download/20260721/$TOOLCHAIN.tar.xz"
  echo "$TOOLCHAIN_SHA256  toolchain.tar.xz" | sha256sum -c -
  tar -xJf toolchain.tar.xz
  rm toolchain.tar.xz
fi

# Not a program of the command line, or Windows would open a console beside it.
"$work/$TOOLCHAIN/bin/aarch64-w64-mingw32-clang" -Os -march=armv8-a -mno-outline-atomics -Wall -Wextra -static -s -mwindows \
  -ffunction-sections -fdata-sections -Wl,--gc-sections -o "$out/gamedeck-wait.exe" "$here/wait.c" -ladvapi32
# The trial that hosts Valve's library, which is made for x86-64, and so is its host.
"$work/$TOOLCHAIN/bin/x86_64-w64-mingw32-clang++" -Os -std=c++20 -fno-exceptions -fno-rtti -Wall -Wextra -static -s -mwindows \
  -ffunction-sections -fdata-sections -Wl,--gc-sections -o "$out/gamedeck-host.exe" "$here/host.cpp" -ladvapi32
ls -l "$out"
