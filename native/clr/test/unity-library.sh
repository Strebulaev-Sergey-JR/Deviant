#!/usr/bin/env bash
# Builds the class library that games bring along, from Unity's open source: it asks the engine for
# other functions than the distribution's does. Usage: unity-library.sh OUTPUT_FOLDER
set -euo pipefail

# The branch unity-6000.0-mbe
COMMIT=e3f5e86f047452d5ae757c195490df0059418621

mkdir -p "$1"
out=$(realpath "$1")
git init -q unity-mono
cd unity-mono
git fetch -q --depth 1 https://github.com/Unity-Technologies/mono.git "$COMMIT"
git checkout -q FETCH_HEAD
git submodule --quiet update --init --depth 1 --recursive external/bdwgc
git submodule --quiet update --init --depth 1 external/{Newtonsoft.Json,api-doc-tools,api-snapshot,aspnetwebstack,binary-reference-assemblies,cecil,cecil-legacy,corefx,corert,ikdasm,ikvm,linker,nuget-buildtasks,nunit-lite,roslyn-binaries,rx,xunit-binaries}
./autogen.sh --prefix="$PWD/installed" --with-glib=embedded --disable-nls --with-mcs-docs=no --with-monotouch=no --disable-btls \
  --with-profile4_x=no --with-unityjit=yes --with-unityaot=no --with-runtime-preset=unityjit CFLAGS="-O1 -w" > configure.log 2>&1 || { tail -60 configure.log; exit 1; }
make -j"$(nproc)" > make.log 2>&1 || { grep -n -B12 'error\|\*\*\*' make.log | tail -90; exit 1; }
for system in linux win32; do
  make -j"$(nproc)" -C mcs PROFILE=unityjit HOST_PLATFORM=$system NO_DIR_CHECK=1 > $system.log 2>&1 || { grep -n -B12 'error\|\*\*\*' $system.log | tail -60; exit 1; }
  mkdir -p "$out/$system"
  cp mcs/class/lib/unityjit-$system/Facades/*.dll "$out/$system/"
  cp mcs/class/lib/unityjit-$system/*.dll "$out/$system/"
done
ls -l "$out"/*
