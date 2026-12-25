#!/usr/bin/env bash
# Builds Deviant's own Direct3D for Windows programs. Usage: d3d.sh OUTPUT_FOLDER ARCHITECTURE...
# with arm64ec (64-bit games on a phone, and what draws for 32-bit ones), i386 (32-bit games) and x86_64 (for the tests).
set -euo pipefail

TOOLCHAIN=llvm-mingw-20260721-ucrt-ubuntu-22.04-x86_64
TOOLCHAIN_SHA256=4a9fd7ac5bda8a0a514f33c4ad7864a76e58c56ed958be18221c5ca0ac0a2b10
VULKAN_HEADERS=234c4b7370a8ea3239a214c9e871e4b17c89f4ab
SPIRV_HEADERS=8b246ff75c6615ba4532fe4fde20f1be090c3764

out=$(realpath -m "$1")
shift
here=$(realpath "$(dirname "$0")/../native/d3d")
work=${D3D_WORK:-$(mktemp -d)}
mkdir -p "$work"
cd "$work"

if [ ! -d "$TOOLCHAIN" ]; then
  curl -fsSL --retry 5 --retry-all-errors -o toolchain.tar.xz "https://github.com/mstorsjo/llvm-mingw/releases/download/20260721/$TOOLCHAIN.tar.xz"
  echo "$TOOLCHAIN_SHA256  toolchain.tar.xz" | sha256sum -c -
  tar -xJf toolchain.tar.xz
  rm toolchain.tar.xz
fi
headers() {
  [ -d "$1" ] && return
  git init -q "$1"
  git -C "$1" fetch -q --depth 1 "https://github.com/KhronosGroup/$1" "$2"
  git -C "$1" checkout -q FETCH_HEAD
}
headers Vulkan-Headers "$VULKAN_HEADERS"
headers SPIRV-Headers "$SPIRV_HEADERS"
export PATH="$work/$TOOLCHAIN/bin:$PATH"

warnings=(-Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wno-non-virtual-dtor -Wno-delete-non-abstract-non-virtual-dtor)
common=(-std=c++20 -O2 -fno-exceptions -fno-rtti -ffunction-sections -fdata-sections -fno-math-errno
  -DUNICODE -D_WIN32_WINNT=0x0A00 "${warnings[@]}" -isystem "$work/Vulkan-Headers/include" -isystem "$work/SPIRV-Headers/include")

# compile OBJECTS COMPILER_AND_FLAGS... -- SOURCES...
# Every file is tried, so that one run tells all that is wrong.
compile() {
  local objects=$1 how=() source
  shift
  while [ "$1" != -- ]; do how+=("$1"); shift; done
  shift
  mkdir -p "$objects"
  printf '%s\0' "$@" | xargs -0 -P "$(nproc)" -I{} sh -c '
    name=$(basename "$1" .cpp); shift
    objects=$1; shift
    "$@" -c -o "$objects/$name.o" 2> "$objects/$name.log" || echo "$name" >> "$objects/failed"
  ' sh {} "$objects" "${how[@]}" {}
  for source in "$objects"/*.log; do
    [ -s "$source" ] || continue
    echo "== $(basename "$source" .log)"
    grep -E -A6 'error:|warning:' "$source" | head -n 400
  done
  if [ -e "$objects/failed" ]; then
    echo "Not built: $(tr '\n' ' ' < "$objects/failed")"
    return 1
  fi
}

build() {
  local triple=$1 folder=$2 objects="$work/objects-$2"
  shift 2
  local how=("$triple-clang++" "${common[@]}" "$@") all=true
  rm -rf "$objects"
  mkdir -p "$out/$folder"
  compile "$objects" "${how[@]}" -- "$here"/src/*.cpp || all=false
  compile "$objects/9" "${how[@]}" -- "$here"/src9/*.cpp || all=false
  compile "$objects/8" "${how[@]}" -- "$here"/src8/*.cpp || all=false
  # What a 32-bit game sees of an engine that is not translated with it.
  local front8=() front9=() front11=()
  if [ "$folder" = i386-windows ]; then
    compile "$objects/split" "${how[@]}" -- "$here"/split/game/*.cpp || all=false
    front8=("$objects"/split/front{,8}.o)
    front9=("$objects"/split/front{,9}.o)
    front11=("$objects"/split/front{,11}.o)
  fi
  $all || return 1
  local link=("$triple-clang++" "$@" -shared -static -s -Wl,--gc-sections,--enable-stdcall-fixup,--kill-at)
  local engine=() object
  for object in "$objects"/*.o; do
    case $object in */dxgi.o|*/d3d11.o) ;; *) engine+=("$object") ;; esac
  done
  "${link[@]}" -o "$out/$folder/dxgi.dll" "$here/src/dxgi.def" "$objects"/{dxgi,chip,com,vk,log,ready}.o -luser32
  "$triple-clang++" "${common[@]}" "$@" -shared -static -s -Wl,--enable-stdcall-fixup,--kill-at -o "$out/$folder/d3d10core.dll" "$here"/src10/d3d10core.{def,cpp}
  "${link[@]}" -o "$out/$folder/d3d11.dll" "$here/src/d3d11.def" "$objects/d3d11.o" "${engine[@]}" "${front11[@]}" -luser32 -lgdi32
  # The same engine draws for Direct3D 9, inside a library of its own, and for 8 by way of 9.
  "${link[@]}" -o "$out/$folder/d3d9.dll" "$here/src9/d3d9.def" "$objects"/9/*.o "${engine[@]}" "${front9[@]}" -luser32 -lgdi32
  rm "$objects/9/d3d9.o"
  "${link[@]}" -o "$out/$folder/d3d8.dll" "$here/src8/d3d8.def" "$objects"/[89]/*.o "${engine[@]}" "${front8[@]}" -luser32 -lgdi32
}

# The engine by itself, for 32-bit games on a phone, see native/d3d/split.
native() {
  local objects="$work/objects-native" sources=() source
  for source in "$here"/{src,src9,src8,split/native}/*.cpp; do
    case $source in */dxgi.cpp|*/d3d11.cpp|*/d3d9.cpp) ;; *) sources+=("$source") ;; esac
  done
  rm -rf "$objects"
  mkdir -p "$out/aarch64-windows"
  # The threads it works on are not prepared for thread_local, and those of a game give it 256 KB of stack.
  compile "$objects" aarch64-w64-mingw32-clang++ "${common[@]}" -march=armv8-a -DGD_APART -D_USER32_ -D_GDI32_ -femulated-tls -Wframe-larger-than=12000 -- "${sources[@]}"
  aarch64-w64-mingw32-clang++ -march=armv8-a -femulated-tls -shared -static -s -Wl,--gc-sections -o "$out/aarch64-windows/d3dnative.dll" "$objects"/*.o -lntdll
}

for architecture in "$@"; do
  case $architecture in
    arm64ec)
      build arm64ec-w64-mingw32 aarch64-windows -march=armv8-a
      native
      ;;
    i386) build i686-w64-mingw32 i386-windows -march=nocona -mfpmath=sse -mstackrealign ;;
    x86_64) build x86_64-w64-mingw32 x86_64-windows -march=x86-64-v2 ;;
    *) echo "unknown architecture $architecture"; exit 2 ;;
  esac
done
ls -l "$out"/*
