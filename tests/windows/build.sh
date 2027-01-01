#!/bin/sh
# Builds the programs the device test runs, as a PC game would be built: for x86.
set -e
cd "$(dirname "$0")"
out="${1:?output folder}"
mkdir -p "$out"
x86_64-w64-mingw32-gcc -O2 -static window.c -o "$out/window.exe" -mwindows -lgdi32 -lwinmm -ldinput8 -ldxguid -lm
i686-w64-mingw32-gcc -O2 -static window.c -o "$out/window32.exe" -mwindows -lgdi32 -lwinmm -ldinput8 -ldxguid -lm
videos="-lmfplat -lmfreadwrite -lmfuuid -lole32 -luuid"
x86_64-w64-mingw32-gcc -O2 -static video.c -o "$out/video.exe" -mwindows $videos
i686-w64-mingw32-gcc -O2 -static video.c -o "$out/video32.exe" -mwindows $videos
x86_64-w64-mingw32-gcc -O2 -static memory.c -o "$out/memory.exe" -mwindows
# The Vulkan headers are the system's own; nothing else from there may get into a Windows build.
headers=$(mktemp -d)
cp -r /usr/include/vulkan /usr/include/vk_video "$headers/"
x86_64-w64-mingw32-gcc -O2 -static -I "$headers" vulkan.c -o "$out/vulkan.exe" -mwindows -ldxguid
