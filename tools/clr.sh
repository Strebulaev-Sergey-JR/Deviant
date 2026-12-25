#!/usr/bin/env bash
# Builds Deviant's own engine for C# programs. Usage: clr.sh linux OUTPUT_FOLDER, on an ARM machine
set -euo pipefail

target=$1
out=$(realpath -m "$2")
here=$(realpath "$(dirname "$0")/../native/clr")
objects=$(mktemp -d)
mkdir -p "$out"

# The way back of an exception follows the chain of frames, so every function keeps one.
flags=(-std=c++20 -O2 -g -march=armv8-a -fno-exceptions -fno-rtti -fno-omit-frame-pointer -mno-omit-leaf-frame-pointer -fno-strict-aliasing
  -fno-math-errno -mno-outline-atomics -fno-stack-protector -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -I"$here/src")

# All files at once, and what each of them has to say in its own turn.
build() {
  local compiler=$1 source jobs=0
  shift
  for source in "$@"; do
    ( "$compiler" "${flags[@]}" -c -o "$objects/$(basename "$source" .cpp).o" "$source" > "$objects/$(basename "$source").log" 2>&1 || touch "$objects/failed" ) &
    jobs=$((jobs + 1))
    [ $((jobs % $(nproc))) = 0 ] && wait
  done
  wait
  cat "$objects"/*.log
  [ ! -e "$objects/failed" ]
}

case $target in
  linux)
    build clang++ "$here"/src/*.cpp "$here"/test/run.cpp
    clang++ -rdynamic -pthread -o "$out/clr" "$objects"/*.o -ldl
    ;;
  *) echo "what for?" >&2; exit 1 ;;
esac
ls -l "$out"
