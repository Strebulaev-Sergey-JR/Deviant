#!/usr/bin/env bash
# Builds from Unity's open source what games bring along for their C# code. Its class library asks
# the engine for other functions than the distribution's does, and its engine, as code for a PC, is
# the one that ours has to beat. Usage: unity.sh library|engine OUTPUT_FOLDER
set -euo pipefail

# The branch unity-6000.0-mbe
COMMIT=e3f5e86f047452d5ae757c195490df0059418621

what=$1
mkdir -p "$2"
out=$(realpath "$2")
source=$PWD/unity-mono
git init -q "$source"
cd "$source"
git config core.autocrlf false
git config core.longpaths true
git fetch -q --depth 1 https://github.com/Unity-Technologies/mono.git "$COMMIT"
git checkout -q FETCH_HEAD
part() { git submodule --quiet update --init --depth 1 "$@"; }
part --recursive external/bdwgc

case $what in
  library)
    part external/{Newtonsoft.Json,api-doc-tools,api-snapshot,aspnetwebstack,binary-reference-assemblies,cecil,cecil-legacy,corefx,corert,ikdasm,ikvm,linker,nuget-buildtasks,nunit-lite,roslyn-binaries,rx,xunit-binaries}
    { ./autogen.sh --prefix="$PWD/installed" --with-glib=embedded --disable-nls --with-mcs-docs=no --with-monotouch=no --disable-btls \
      --with-profile4_x=no --with-unityjit=yes --with-unityaot=no --with-runtime-preset=unityjit CFLAGS="-O1 -w"; } > configure.log 2>&1 || { tail -60 configure.log; exit 1; }
    tail -45 configure.log
    make -j"$(nproc)" > make.log 2>&1 || { grep -n -B12 'error\|\*\*\*' make.log | tail -90; exit 1; }
    for system in linux win32; do
      make -j"$(nproc)" -C mcs PROFILE=unityjit HOST_PLATFORM=$system NO_DIR_CHECK=1 > $system.log 2>&1 || { grep -n -B12 'error\|\*\*\*' $system.log | tail -60; exit 1; }
    done
    ls -d mcs/class/lib/*
    for system in linux win32; do
      mkdir -p "$out/$system"
      cp mcs/class/lib/unityjit-$system/*.dll "$out/$system/"
    done
    ;;
  engine)
    # In the shell of a Windows machine.
    export MSYS_NO_PATHCONV=1
    msbuild=$('/c/Program Files (x86)/Microsoft Visual Studio/Installer/vswhere.exe' -latest -requires Microsoft.Component.MSBuild -find 'MSBuild\**\Bin\MSBuild.exe' | head -1 | tr -d '\r')
    "$(cygpath "$msbuild")" 'msvc\mono.sln' /m /v:m /nologo /t:Build "/p:Configuration=Release;Platform=x64;PlatformToolset=v143;MONO_TARGET_GC=boehm;MONO_USE_STATIC_C_RUNTIME=true" > make.log 2>&1 || { grep -a ' error ' make.log | sort -u | head -40; tail -30 make.log; }
    find msvc -name 'mono-2.0*.dll' -o -name 'mono-bdwgc.exe' | tee found
    cp "$(grep 'mono-2.0-bdwgc.dll' found | head -1)" "$out/"
    ;;
esac
ls -l "$out" "$out"/* | head -60
