#!/usr/bin/env bash
# Builds Deviant's own Direct3D for Windows programs. Usage: d3d.sh OUTPUT_FOLDER ARCHITECTURE...
# with arm64ec (64-bit games on a phone), i386 (32-bit games) and x86_64 (for the tests).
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
common=(-std=c++20 -O3 -fno-exceptions -fno-rtti -ffunction-sections -fdata-sections -fno-math-errno
  -DUNICODE -D_WIN32_WINNT=0x0A00 "${warnings[@]}" -isystem "$work/Vulkan-Headers/include" -isystem "$work/SPIRV-Headers/include")

build() {
  local triple=$1 folder=$2
  shift 2
  local objects="$work/objects-$folder" failed=0 source
  rm -rf "$objects"
  mkdir -p "$objects/8" "$objects/9" "$objects/split" "$out/$folder"
  # Every file is tried, so that one run tells all that is wrong.
  printf '%s\0' "$here"/src/*.cpp "$here"/src9/*.cpp "$here"/src8/*.cpp | xargs -0 -P "$(nproc)" -I{} sh -c '
    name=$(basename "$1" .cpp); shift
    objects=$1; shift
    "$@" -c -o "$objects/$name.o" 2> "$objects/$name.log" || echo "$name" >> "$objects/failed"
  ' sh {} "$objects" "$triple-clang++" "${common[@]}" "$@" {}
  for source in "$objects"/*.log; do
    [ -s "$source" ] || continue
    echo "== $(basename "$source" .log)"
    grep -E -A6 'error:|warning:' "$source" | head -n 400
  done
  if [ -e "$objects/failed" ]; then
    echo "Not built for $folder: $(tr '\n' ' ' < "$objects/failed")"
    return 1
  fi
  local version
  for version in 8 9; do
    for source in "$here/src$version"/*.cpp; do
      mv "$objects/$(basename "$source" .cpp).o" "$objects/$version/"
    done
  done
  # What a 32-bit game sees of an engine that is not translated with it, see native/d3d/split.
  local front8=() front9=() front11=()
  if [ "$folder" = i386-windows ]; then
    for source in "$here"/split/game/*.cpp; do
      "$triple-clang++" "${common[@]}" "$@" -c -o "$objects/split/$(basename "$source" .cpp).o" "$source" || failed=1
    done
    [ "$failed" = 0 ] || return 1
    front8=("$objects"/split/front{,8}.o)
    front9=("$objects"/split/front{,9}.o)
    front11=("$objects"/split/front{,10,11}.o)
  fi
  local link=("$triple-clang++" "$@" -shared -static -s -Wl,--gc-sections,--enable-stdcall-fixup,--kill-at,--file-alignment=4096)
  "${link[@]}" -o "$out/$folder/dxgi.dll" "$here/src/dxgi.def" "$objects"/{dxgi,chain,chain12,chip,com,meter,vk,log}.o -luser32
  "$triple-clang++" "${common[@]}" "$@" -shared -static -s -Wl,--enable-stdcall-fixup,--kill-at,--file-alignment=4096 -o "$out/$folder/d3d10core.dll" "$here"/src10/d3d10core.{def,cpp}
  # What draws, without what only one of the libraries exports.
  local engine=() object
  for object in "$objects"/*.o; do
    case $object in */dxgi.o | */chain12.o | */d3d11.o) ;; *) engine+=("$object") ;; esac
  done
  "${link[@]}" -o "$out/$folder/d3d11.dll" "$here/src/d3d11.def" "$objects/d3d11.o" "${engine[@]}" "${front11[@]}" -luser32 -lgdi32
  # The same engine draws for Direct3D 9, inside a library of its own, and for 8 by way of 9.
  "${link[@]}" -o "$out/$folder/d3d9.dll" "$here/src9/d3d9.def" "$objects"/9/*.o "${engine[@]}" "${front9[@]}" -luser32 -lgdi32
  rm "$objects/9/d3d9.o"
  "${link[@]}" -o "$out/$folder/d3d8.dll" "$here/src8/d3d8.def" "$objects"/[89]/*.o "${engine[@]}" "${front8[@]}" -luser32 -lgdi32
  # Beside them, for the phone only: what changes the size of the desktop while a game runs.
  [ "$folder" != aarch64-windows ] || "$triple-clang++" "${common[@]}" "$@" -municode -mwindows -static -s -Wl,--file-alignment=4096 \
    -o "$out/$folder/screen.exe" "$here/screen/screen.cpp" -ladvapi32 -luser32
  # A section that does not begin on a page of its file is copied by Wine into every process, not mapped.
  local library
  for library in "$out/$folder"/*.dll; do
    [[ $(llvm-readobj --file-headers "$library") == *'FileAlignment: 4096'* ]] || { echo "$library is not aligned to pages"; return 1; }
  done
}

# The engine by itself, for 32-bit games on a phone, see native/d3d/split.
native() {
  local objects="$work/objects-native" source library="$out/aarch64-windows/d3dnative.dll" failed=0
  rm -rf "$objects"
  mkdir -p "$objects" "$out/aarch64-windows"
  # The threads it works on are not prepared for thread_local, and those of a game give it 256 KB of stack.
  for source in "$here"/{src,src9,src8,split/native}/*.cpp; do
    case $source in */dxgi.cpp | */chain12.cpp | */d3d11.cpp | */d3d9.cpp) continue ;; esac
    aarch64-w64-mingw32-clang++ "${common[@]}" -march=armv8-a -DGD_APART -D_USER32_ -D_GDI32_ -femulated-tls -Wframe-larger-than=12000 \
      -c -o "$objects/$(basename "$source" .cpp).o" "$source" || failed=1
  done
  [ "$failed" = 0 ] || return 1
  aarch64-w64-mingw32-clang++ -march=armv8-a -femulated-tls -shared -static -s -Wl,--gc-sections,--file-alignment=4096 -o "$library" "$objects"/*.o -lntdll
  [[ $(llvm-readobj --file-headers "$library") == *'FileAlignment: 4096'* ]] || { echo "$library is not aligned to pages"; return 1; }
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
