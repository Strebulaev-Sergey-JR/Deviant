#!/bin/sh
# Builds the programs the device test runs, as a PC game would be built: for x86.
set -e
cd "$(dirname "$0")"
out="${1:?output folder}"
mkdir -p "$out"
x86_64-w64-mingw32-gcc -O2 -static window.c -o "$out/window.exe" -mwindows -lgdi32 -lwinmm -lm
i686-w64-mingw32-gcc -O2 -static window.c -o "$out/window32.exe" -mwindows -lgdi32 -lwinmm -lm
x86_64-w64-mingw32-gcc -O2 -static d3d.c -o "$out/d3d.exe" -mwindows -ld3d11 -ldxguid
