#!/usr/bin/env bash
# The C# compiler is a large C# program itself: run by our engine it has to make the same file as
# when the reference runs it. Usage: compiler.sh ENGINE
set -uo pipefail
engine=$(realpath "$1")
here=$(dirname "$(realpath "$0")")
work=$(mktemp -d)
export LC_ALL=C.UTF-8 TERM=dumb
folder=/usr/lib/mono/4.5
# The identity of a module and the time are different every time.
rest() { monodis "$1" | grep -av "// MVID\|^\.module\|Image base" ; }
seconds() { /usr/bin/time -f "%e s, %M KB" "$@" 2> "$work/time"; }
arguments=(-nologo -optimize -unsafe -r:System.Core.dll -r:System.dll)
failed=0
for source in "$here"/programs/{b_numbers,c_objects,h_more}.cs; do
  name=$(basename "$source" .cs)
  seconds mono "$folder/mcs.exe" "${arguments[@]}" -out:"$work/right.exe" "$source" > /dev/null || exit 1
  echo "$name, the reference: $(tail -1 "$work/time")"
  seconds timeout 120 "$engine" "$folder" "$folder/mcs.exe" "${arguments[@]}" -out:"$work/ours.exe" "$source" > "$work/log" || { echo "failed: ended with $?"; tail -20 "$work/log" "$work/time"; failed=1; continue; }
  echo "$name, our engine:    $(tail -1 "$work/time")"
  mv "$work/right.exe" "$work/$name.exe"; rest "$work/$name.exe" > "$work/right.il"
  mv "$work/ours.exe" "$work/$name.exe"; rest "$work/$name.exe" > "$work/ours.il"
  cmp "$work/right.il" "$work/ours.il" || { diff -a "$work/right.il" "$work/ours.il" | head -20; failed=1; }
done
exit $failed
