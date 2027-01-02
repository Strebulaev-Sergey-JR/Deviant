#!/usr/bin/env bash
# Compiles programs the way a game is prepared, and runs them from what is on disk: they have to say
# the same as with the reference, and hardly anything may be compiled while they run.
# Usage: store.sh ENGINE [CLASS_LIBRARY]
set -uo pipefail
engine=$(realpath "$1")
folder=$(realpath "${2:-/usr/lib/mono/4.5}")
here=$(dirname "$(realpath "$0")")
export LC_ALL=C.UTF-8 TERM=dumb OLDER_REFERENCE=1
failed=0
prepare() { # a program, and where to
  mkdir "$2/game" "$2/store"
  for library in mscorlib System System.Core System.Xml System.Configuration System.Security Mono.Security System.Numerics; do cp "$folder/$library.dll" "$2/game/" 2> /dev/null || cp /usr/lib/mono/gac/$library/4*/$library.dll "$2/game/"; done
  # The reference knows the code pages of its own libraries of I18N; a game that asks for them brings them along.
  for library in "$folder"/I18N*.dll; do [ ! -e "$library" ] || cp "$library" "$2/game/"; done
  mcs -nologo -optimize -unsafe -r:System.Core.dll -r:System.dll -r:System.Xml.dll -out:"$2/$name.exe" "$1" > "$2/mcs.log" 2>&1 || { cat "$2/mcs.log"; return 9; }
  cp "$2/$name.exe" "$2/game/$name.dll"
  timeout 100 "$engine" --prepare "$2/game" - "$2/store" 2> "$2/prepare.err"
}
for source in "$here"/programs/*.cs; do
  name=$(basename "$source" .cs)
  work=$(mktemp -d)
  prepare "$source" "$work" || { ended=$?; failed=1; echo "failed  $name is refused: $ended"; }
  echo "        $name: $(tail -1 "$work/store/verdict"), $(du -k "$work/store/code" | cut -f1) KB on disk"
  head -30 "$work/store/verdict" | cut -c1-600
  tail -5 "$work/prepare.err"
  [ -e "$work/store/code" ] || continue
  if [ -e "$here/programs/$name.txt" ]; then
    cp "$here/programs/$name.txt" "$work/right"
    right=0
  else
    timeout 60 mono "$work/$name.exe" > "$work/right" 2> /dev/null
    right=$?
  fi
  CLR_TELL=1 CLR_STORE="$work/store" timeout 60 "$engine" "$work/game" "$work/game/$name.dll" > "$work/ours" 2> "$work/ours.err"
  ours=$?
  compiled=$(grep -ac "^compiled: " "$work/ours.err")
  sed -i "s/$name\.dll/$name.exe/g" "$work/ours"
  if [ $right = $ours ] && cmp -s "$work/right" "$work/ours"; then
    # A few are generic ones that only show while a program runs. Many would mean the file is not used.
    if [ $compiled -gt 60 ]; then failed=1; echo -n "failed  "; else echo -n "ok      "; fi
    echo "$name, $compiled methods compiled while it ran"
    grep -a "^compiled: " "$work/ours.err" | head -${MOST:-8}
    # What was compiled then is there for the next start, also when the game was ended in the middle of
    # writing: the piece that is cut short goes, and all before it stays.
    for cut in 0 3; do
      truncate -s -$cut "$work/store/code.more"
      CLR_TELL=1 CLR_STORE="$work/store" timeout 60 "$engine" "$work/game" "$work/game/$name.dll" > "$work/ours" 2> "$work/ours.err"
      ours=$?
      again=$(grep -ac "^compiled: " "$work/ours.err")
      sed -i "s/$name\.dll/$name.exe/g" "$work/ours"
      if [ $right != $ours ] || ! cmp -s "$work/right" "$work/ours"; then
        failed=1
        echo "failed  $name from what was added, cut by $cut: ended with $ours instead of $right"
        diff -a "$work/right" "$work/ours" | head -20
      elif [ $again -gt $compiled ] || { [ $cut = 0 ] && [ $(stat -c %s "$work/store/code.more") -gt 8192 ] && [ $again -ge $compiled ]; }; then
        failed=1
        echo "failed  $name: $again methods compiled again, though they were kept"
      fi
    done
  else
    failed=1
    echo "failed  $name: ended with $ours instead of $right"
    diff -a "$work/right" "$work/ours" | head -20
    grep -av "^compiled: " "$work/ours.err" | tail -20
  fi
  rm -rf "$work"
done
# What the engine cannot do has to be found out before the start, or at the latest while it runs.
for source in "$here"/refused/*.cs; do
  name=$(basename "$source" .cs)
  work=$(mktemp -d)
  prepare "$source" "$work"
  ended=$?
  if [ "$name" = late ]; then
    [ $ended = 0 ] || { echo "failed  $name did not even start"; failed=1; head -5 "$work/store/verdict"; continue; }
    CLR_STORE="$work/store" timeout 60 "$engine" "$work/game" "$work/game/$name.dll" > "$work/ours" 2>&1
    # It has to get to the place in question, or this proves nothing.
    [ "$(tr '\n' ' ' < "$work/ours")" = "MissingMethodException over " ] || { echo "failed  $name did not run as meant"; failed=1; tail -20 "$work/ours"; }
    taken=$(head -1 "$work/store/verdict")
    # Another check with the same engine must not say yes again.
    timeout 100 "$engine" --prepare "$work/game" - "$work/store" 2> /dev/null && { echo "failed  $name gets a yes again"; failed=1; }
    [ "$taken" = no ] || { echo "failed  $name: the verdict was not taken back"; failed=1; }
  fi
  if [ "$(head -1 "$work/store/verdict")" = no ]; then
    echo "ok      $name gets a no: $(sed -n 2p "$work/store/verdict" | cut -c1-240)"
  else
    echo "failed  $name would be run"
    failed=1
    head -12 "$work/store/verdict"
  fi
  rm -rf "$work"
done
exit $failed
