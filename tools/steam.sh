#!/usr/bin/env bash
# Builds the small programs that deal with the Steam client inside Windows, for the phone's own
# processor: they need no translator then, and start at once. Usage: steam.sh OUTPUT_FOLDER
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

# Not programs of the command line, or Windows would open a console beside each.
for name in signin wait; do
  "$work/$TOOLCHAIN/bin/aarch64-w64-mingw32-clang" -Os -march=armv8-a -mno-outline-atomics -Wall -Wextra -static -s -mwindows \
    -ffunction-sections -fdata-sections -Wl,--gc-sections -o "$out/gamedeck-$name.exe" "$here/$name.c" -lcrypt32 -ladvapi32
done
ls -l "$out"
