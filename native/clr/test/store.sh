#!/usr/bin/env bash
# Compiles programs the way a game is prepared, and runs them from what is on disk: they have to say
# the same as with the reference, and hardly anything may be compiled while they run.
# Usage: store.sh ENGINE
set -uo pipefail
engine=$(realpath "$1")
here=$(dirname "$(realpath "$0")")
export LC_ALL=C.UTF-8 TERM=dumb
failed=0
for source in "$here"/programs/*.cs; do
  name=$(basename "$source" .cs)
  work=$(mktemp -d)
  mkdir "$work/game" "$work/store"
  for library in mscorlib System System.Core System.Xml System.Configuration System.Security Mono.Security System.Numerics; do cp "/usr/lib/mono/4.5/$library.dll" "$work/game/" 2> /dev/null || cp /usr/lib/mono/gac/$library/4*/$library.dll "$work/game/"; done
  mcs -nologo -optimize -unsafe -r:System.Core.dll -r:System.dll -out:"$work/$name.exe" "$source" > "$work/mcs.log" 2>&1 || { cat "$work/mcs.log"; failed=1; continue; }
  cp "$work/$name.exe" "$work/game/$name.dll"
  timeout 100 "$engine" --prepare "$work/game" - "$work/store" 2> "$work/prepare.err" || { ended=$?; failed=1; echo "failed  $name is refused: $ended"; }
  echo "        $name: $(tail -1 "$work/store/verdict"), $(du -k "$work/store/code" | cut -f1) KB on disk"
  head -30 "$work/store/verdict" | cut -c1-600
  tail -5 "$work/prepare.err"
  [ -e "$work/store/code" ] || continue
  timeout 60 mono "$work/$name.exe" > "$work/right" 2> /dev/null
  right=$?
  CLR_TELL=1 CLR_STORE="$work/store" timeout 60 "$engine" "$work/game" "$work/game/$name.dll" > "$work/ours" 2> "$work/ours.err"
  ours=$?
  compiled=$(grep -ac "^compiled: " "$work/ours.err")
  sed -i "s/$name\.dll/$name.exe/g" "$work/ours"
  if [ $right = $ours ] && cmp -s "$work/right" "$work/ours"; then
    echo "ok      $name, $compiled methods compiled while it ran"
    grep -a "^compiled: " "$work/ours.err" | head -${MOST:-8}
  else
    failed=1
    echo "failed  $name: ended with $ours instead of $right"
    diff -a "$work/right" "$work/ours" | head -20
    grep -av "^compiled: " "$work/ours.err" | tail -20
  fi
  rm -rf "$work"
done
exit $failed
