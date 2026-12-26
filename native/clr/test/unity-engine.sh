#!/usr/bin/env bash
# Builds Unity's engine for C# from its open source as code for a PC: the one that ours has to beat.
# It runs in the shell of a Windows machine. Usage: unity-engine.sh OUTPUT_FOLDER
set -euo pipefail

# The branch unity-6000.0-mbe
COMMIT=e3f5e86f047452d5ae757c195490df0059418621

mkdir -p "$1"
out=$(realpath "$1")
git init -q unity-mono
cd unity-mono
git config core.autocrlf false
git config core.longpaths true
git fetch -q --depth 1 https://github.com/Unity-Technologies/mono.git "$COMMIT"
git checkout -q FETCH_HEAD
git -c core.longpaths=true submodule --quiet update --init --depth 1 external/corefx
git submodule --quiet update --init --depth 1 --recursive external/bdwgc
export MSYS_NO_PATHCONV=1
msbuild=$('/c/Program Files (x86)/Microsoft Visual Studio/Installer/vswhere.exe' -latest -requires Microsoft.Component.MSBuild -find 'MSBuild\**\Bin\MSBuild.exe' | head -1 | tr -d '\r')
# Some of its many parts are of no use here, so that only the library itself has to be there.
"$(cygpath "$msbuild")" 'msvc\mono.sln' /m /v:m /nologo /t:Build "/p:Configuration=Release;Platform=x64;PlatformToolset=v143;MONO_TARGET_GC=boehm;MONO_USE_STATIC_C_RUNTIME=true" > make.log 2>&1 || grep -a ' error ' make.log | sort -u | head -40
cp msvc/build/boehm/x64/bin/Release/mono-2.0-bdwgc.dll "$out/"
find . -name "mono-2.0-bdwgc.pdb" -size +100k -exec cp {} "$out/" \;
ls -l "$out"
