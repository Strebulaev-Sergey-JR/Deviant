#!/usr/bin/env bash
# Runs every program with the distribution's Mono and with our engine, which has to say the same.
# Usage: programs.sh ENGINE [CLASS_LIBRARY]
set -uo pipefail
engine=$(realpath "$1")
library=$(realpath "${2:-/usr/lib/mono/4.5}")
here=$(dirname "$(realpath "$0")")
work=$(mktemp -d)
export LC_ALL=C.UTF-8 TERM=dumb OLDER_REFERENCE=1
failed=0
for source in "$here"/programs/*.cs "$here"/programs/*.il; do
  name=$(basename "$source")
  name=${name%.*}
  if [ "${source##*.}" = il ]; then
    ilasm -quiet -output:"$work/$name.exe" "$source" > "$work/mcs.log" 2>&1 || { cat "$work/mcs.log"; failed=1; continue; }
  else
    mcs -nologo -optimize -unsafe -r:System.Core.dll -r:System.dll -r:System.Xml.dll -out:"$work/$name.exe" "$source" > "$work/mcs.log" 2>&1 || { cat "$work/mcs.log"; failed=1; continue; }
  fi
  if [ -e "${source%.cs}.txt" ]; then
    # Where the reference itself fails, what is right is written down.
    cp "${source%.cs}.txt" "$work/right"
    right=0
  else
    LC_ALL=${REFERENCE_LOCALE:-$LC_ALL} timeout 60 mono "$work/$name.exe" > "$work/right" 2> "$work/right.err"
    right=$?
    [ $right -gt 7 ] || [ -s "$work/right.err" ] && { echo "the reference says: $name"; tail -12 "$work/right.err"; }
  fi
  timeout 60 "$engine" "$library" "$work/$name.exe" > "$work/ours" 2> "$work/ours.err"
  ours=$?
  way=
  if [ $right = $ours ] && cmp -s "$work/right" "$work/ours"; then
    way=" in steps"
    CLR_STEPS=1 timeout 60 "$engine" "$library" "$work/$name.exe" > "$work/ours" 2> "$work/ours.err"
    ours=$?
    if [ $right = $ours ] && cmp -s "$work/right" "$work/ours"; then
      echo "ok      $name"
      continue
    fi
  fi
  failed=1
  echo "failed  $name$way: ended with $ours instead of $right"
  diff -a "$work/right" "$work/ours" | head -40
  tail -30 "$work/ours.err"
  [ $ours -ge 128 ] && gdb -q -batch -ex run -ex 'info registers' -ex 'x/12i $pc-24' -ex 'bt 24' -ex 'thread apply all bt 8' --args "$engine" "$library" "$work/$name.exe" 2>&1 | grep -v "^\[\|^warning" | tail -90 | cut -c1-220
done
exit $failed
