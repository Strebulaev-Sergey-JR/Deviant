#!/usr/bin/env bash
# Compiles all methods of a class library with our engine, to see which it cannot.
# Usage: libraries.sh ENGINE [CLASS_LIBRARY]
set -uo pipefail
engine=$(realpath "$1")
folder=$(realpath "${2:-/usr/lib/mono/4.5}")
log=$(mktemp)
failed=0
for library in mscorlib System System.Core System.Xml System.Numerics System.Drawing System.Runtime.Serialization System.Xml.Linq System.Data mcs.exe; do
  file=$library
  [ -e "$folder/$file" ] || file=$library.dll
  # Games do not bring the compiler along.
  [ -e "$folder/$file" ] || { echo "there is no $file"; [ $library = mcs.exe ] || failed=1; continue; }
  timeout 200 "$engine" --all "$folder" "$file" > "$log" 2>&1
  code=$?
  grep -a "methods compiled" "$log" || echo "$file: ended with $code"
  [ $code = 0 ] && continue
  # Two methods take arguments of any number, for C++ alone. A game that got to them would be refused.
  [ $library = mscorlib ] && [ $code = 1 ] && [ "$(grep -a "not compiled" "$log" | grep -avc ": System.Console:Write\(Line\)\?: arguments of any number$")" = 0 ] && continue
  failed=1
  grep -a "not compiled" "$log" | sed 's/.*: \([^:]*\)$/\1/' | sort | uniq -c | sort -rn | head -12
  grep -a "not compiled" "$log" | head -${MOST:-12}
  grep -av "not compiled\|absent" "$log" | tail -12
  [ $code = 134 ] && gdb -q -batch -ex run -ex "bt 25" --args "$engine" --all "$folder" "$file" 2>&1 | grep -a "^#" | cut -c1-200
done
exit $failed
