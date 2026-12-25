#!/usr/bin/env bash
# Builds GameDeck's own translator of x86 code for Wine. Usage: cpu.sh OUTPUT_FOLDER
set -euo pipefail

TOOLCHAIN=llvm-mingw-20260721-ucrt-ubuntu-22.04-x86_64
TOOLCHAIN_SHA256=4a9fd7ac5bda8a0a514f33c4ad7864a76e58c56ed958be18221c5ca0ac0a2b10

out=$(realpath -m "$1")
here=$(realpath "$(dirname "$0")/../native/cpu/src")
work=${CPU_WORK:-$(mktemp -d)}
mkdir -p "$work" "$out"
cd "$work"

if [ ! -d "$TOOLCHAIN" ]; then
  curl -fsSL --retry 5 --retry-all-errors -o toolchain.tar.xz "https://github.com/mstorsjo/llvm-mingw/releases/download/20260721/$TOOLCHAIN.tar.xz"
  echo "$TOOLCHAIN_SHA256  toolchain.tar.xz" | sha256sum -c -
  tar -xJf toolchain.tar.xz
  rm toolchain.tar.xz
fi
export PATH="$work/$TOOLCHAIN/bin:$PATH"

# It is loaded before any other library but these two, so it may ask nothing of the rest.
llvm-dlltool -m arm64 -d "$here/windows/ntdll.def" -l libntdll-only.a
llvm-dlltool -m arm64 -d "$here/windows/wow64.def" -l libwow64-only.a
objects=()
failed=0
for source in "$here"/*.cpp "$here"/windows/*.cpp; do
  object="$(basename "$source" .cpp).o"
  aarch64-w64-mingw32-clang++ -std=c++20 -O2 -march=armv8-a -fno-exceptions -fno-rtti -fno-math-errno -fno-threadsafe-statics \
    -fno-stack-protector -mno-outline-atomics -ffunction-sections -fdata-sections -DUNICODE -D_WIN32_WINNT=0x0A00 -Wall -Wextra -Wno-unused-parameter \
    -Wno-missing-field-initializers -c -o "$object" "$source" || failed=1
  objects+=("$object")
done
[ $failed = 0 ]
builtins=$(aarch64-w64-mingw32-clang++ -print-libgcc-file-name)
aarch64-w64-mingw32-clang++ -shared -nostdlib -s -Wl,--gc-sections,-e,DllMainCRTStartup -o "$out/gamedeckcpu32.dll" \
  "$here/windows/cpu32.def" "${objects[@]}" libntdll-only.a libwow64-only.a "$builtins"
llvm-readobj --coff-imports "$out/gamedeckcpu32.dll" | grep 'Name:' | sort | uniq -c
ls -l "$out"
