#!/usr/bin/env bash
# Runs every program under Wine, called by x64 code, with Unity's own engine and with ours. Both have
# the class library that games bring along, and have to say the same. The x64 code goes through our
# translator, as in the app.
# Usage: windows.sh BUILT_FOLDER CLASS_LIBRARY UNITY_ENGINE.dll [PROGRAM...]
set -uo pipefail
built=$(realpath "$1") library=$(realpath "$2") theirs=$(realpath "$3")
here=$(dirname "$(realpath "$0")")
export WINEDEBUG=-all LC_ALL=C.UTF-8 TERM=dumb
work=$(mktemp -d)
cd "$work"
mkdir -p managed own/x86_64-windows
cp "$library"/{mscorlib,System,System.Core,System.Configuration,System.Xml,System.Security,System.Numerics,Mono.Security}.dll managed/
cp "$built/mono-2.0-bdwgc.dll" own/x86_64-windows/
cp "$built/run.exe" .
cp "$built/gamedeckcpu64.dll" ~/.wine/drive_c/windows/system32/
export HODLL64=gamedeckcpu64.dll
cp "$theirs" mono-2.0-bdwgc.dll
mcs -nologo -target:library -out:managed/Start.dll "$here/embed/Start.cs" || exit 1
shift 3
wanted=" $* "
# With these Unity's engine comes to a standstill in our translator, and in the other one it finds no
# division by zero. Until that is mended the distribution's engine, which needs neither, says what is
# right. Asked for by its name a program is compared all the same.
stuck=" i_written "
[ "$wanted" = "  " ] || stuck=
failed=0
run() { PROGRAM=$name.exe timeout 100 wine run.exe ./mono-2.0-bdwgc.dll managed managed/Start.dll Start "$@"; }
for source in "$here"/programs/*.cs; do
  name=$(basename "$source" .cs)
  [[ $wanted = "  " || $wanted = *" $name "* ]] || continue
  mcs -nologo -optimize -unsafe -r:System.Core.dll -r:System.dll -out:"$name.exe" "$source" > mcs.log 2>&1 || { cat mcs.log; failed=1; continue; }
  if [[ $stuck = *" $name "* ]]; then
    timeout 60 mono "$name.exe" > right 2> right.err
  else
    WINEDLLOVERRIDES='mscoree,mshtml=;*mono-2.0-bdwgc=n' run > right 2> right.err
  fi
  right=$?
  WINEDLLPATH=$work/own WINEDLLOVERRIDES='mscoree,mshtml=;*mono-2.0-bdwgc=b' run > ours 2> ours.err
  ours=$?
  # The distribution's engine ends lines as Linux does.
  [[ $stuck = *" $name "* ]] && sed -i 's/\r$//' ours
  way=
  if [ $right = $ours ] && cmp -s right ours; then
    way=" in steps"
    WINEDLLPATH=$work/own WINEDLLOVERRIDES='mscoree,mshtml=;*mono-2.0-bdwgc=b' run steps > ours 2> ours.err
    ours=$?
    [[ $stuck = *" $name "* ]] && sed -i 's/\r$//' ours
    if [ $right = $ours ] && cmp -s right ours; then
      echo "ok      $name: $(wc -l < ours) lines, ended with $ours"
      continue
    fi
  fi
  failed=1
  echo "failed  $name$way: ended with $ours instead of $right"
  diff -a right ours | head -${MOST:-200} | cut -c1-700
  tail -20 ours.err
done
exit $failed
