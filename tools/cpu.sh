#!/usr/bin/env bash
# Builds Deviant's own translator of x86 code for Wine. Usage: cpu.sh OUTPUT_FOLDER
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

# Loaded before any other library but these two, it may ask nothing of the rest.
build() {
  local bits=$1 machine=$2 triple=$3 failed=0 source object
  local folder="$work/objects$bits" libraries=() glue
  shift 3
  # What the compiler's calls between both kinds of code need, and the table that tells Windows of it.
  [ "$bits" = 64 ] && glue="-Wl,-u,_load_config_used -lmingwex" || glue=""
  rm -rf "$folder"
  mkdir -p "$folder"
  for source in "$@"; do
    llvm-dlltool -m "$machine" -d "$here/windows/$source.def" -l "$folder/lib$source.a"
    libraries+=("$folder/lib$source.a")
  done
  for source in "$here"/*.cpp "$here"/windows/{common,modules,pages,places,system,watch,"cpu$bits"}.cpp; do
    object="$folder/$(basename "$source" .cpp).o"
    [ "$(basename "$source")" = system_linux.cpp ] && continue
    "$triple-clang++" -std=c++20 -O2 -march=armv8-a -fno-exceptions -fno-rtti -fno-math-errno -fno-builtin-pow -fno-threadsafe-statics \
      -fno-stack-protector -mno-outline-atomics -ffunction-sections -fdata-sections -DUNICODE -D_WIN32_WINNT=0x0A00 -Wall -Wextra \
      -Wno-unused-parameter -Wno-missing-field-initializers -c -o "$object" "$source" || failed=1
  done
  [ $failed = 0 ] || return 1
  "$triple-clang++" -shared -nostdlib -s -Wl,--gc-sections,-e,DllMainCRTStartup,--file-alignment=4096 -o "$out/gamedeckcpu$bits.dll" \
    "$here/windows/cpu$bits.def" "$folder"/*.o "${libraries[@]}" $glue "$("$triple-clang++" -print-libgcc-file-name)" || return 1
  [[ $(llvm-readobj --file-headers "$out/gamedeckcpu$bits.dll") == *'FileAlignment: 4096'* ]] || return 1
  llvm-readobj --coff-imports "$out/gamedeckcpu$bits.dll" | grep 'Name:' | sort | uniq -c
}

result=0
build 32 arm64 aarch64-w64-mingw32 ntdll wow64 || result=1
build 64 arm64ec arm64ec-w64-mingw32 ntdll || result=1
ls -l "$out"
exit $result
