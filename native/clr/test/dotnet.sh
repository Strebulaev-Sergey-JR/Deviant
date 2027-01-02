#!/usr/bin/env bash
# Builds console programs of .NET, with the engine brought along and without, and runs each with
# .NET and with our engine, which has to say the same. Usage: dotnet.sh ENGINE
set -uo pipefail
engine=$(realpath "$1")
here=$(dirname "$(realpath "$0")")
root=$(dirname "$(readlink -f "$(command -v dotnet)")")
work=$(mktemp -d)
export LC_ALL=C.UTF-8 TERM=dumb DOTNET_CLI_TELEMETRY_OPTOUT=1 DOTNET_NOLOGO=1
failed=0
for source in "$here"/dotnet/*.cs; do
  name=$(basename "$source" .cs)
  mkdir -p "$work/$name"
  cp "$source" "$work/$name/"
  cat > "$work/$name/$name.csproj" <<PROJECT
<Project Sdk="Microsoft.NET.Sdk">
  <PropertyGroup>
    <OutputType>Exe</OutputType>
    <TargetFramework>net8.0</TargetFramework>
    <InvariantGlobalization>true</InvariantGlobalization>
    <UseSystemResourceKeys>true</UseSystemResourceKeys>
  </PropertyGroup>
</Project>
PROJECT
  for way in installed along; do
    own=false
    [ $way = along ] && own=true
    out="$work/$name/$way"
    if ! dotnet publish "$work/$name/$name.csproj" -c Release -r linux-arm64 --self-contained $own -o "$out" > "$work/build.log" 2>&1; then
      tail -20 "$work/build.log"
      echo "failed  $name: not built"
      failed=1
      continue
    fi
    DOTNET_ROOT=$root timeout 60 "$out/$name" > "$work/right" 2> "$work/right.err"
    right=$?
    timeout 60 "$engine" --dotnet "$root" "$out/$name.dll" > "$work/ours" 2> "$work/ours.err"
    ours=$?
    if [ $right = $ours ] && cmp -s "$work/right" "$work/ours"; then
      echo "ok      $name ($way)"
      continue
    fi
    failed=1
    echo "failed  $name ($way): ended with $ours instead of $right"
    diff -a "$work/right" "$work/ours" | head -30
    head -60 "$work/ours.err"
    tail -20 "$work/ours.err"
    # The methods it got to: the last ones say where it went wrong.
    CLR_TELL=1 timeout 60 "$engine" --dotnet "$root" "$out/$name.dll" 2>&1 >/dev/null | grep '^compiled:' | tail -40 | cut -c1-200
    [ $ours -ge 128 ] && gdb -q -batch -ex run -ex bt --args "$engine" --dotnet "$root" "$out/$name.dll" 2>&1 | grep -v "^\[\|^warning" | tail -40 | cut -c1-200
    # The first one that does not run says most; the others would say the same.
    [ $name = a_hello ] && exit 1
  done
done
exit $failed
