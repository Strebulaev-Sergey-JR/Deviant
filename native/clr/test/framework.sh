#!/usr/bin/env bash
# Programs of the .NET Framework on 32-bit Wine, run as a player's are: started by their own name, so
# that Windows asks our mscoree, which hands them to our engine.
# Usage: framework.sh BUILT_FOLDER NET_FOLDER, with what "clr.sh windows32 BUILT_FOLDER" made and the
# class library that "tools/net.sh" packs, unpacked.
set -uo pipefail
# One display for all of it. Wine makes its desktop for the first program that runs, and those that
# come while it still stands share it: one made without a display leaves them unable to open a window.
if [ -z "${DISPLAY:-}" ]; then
  command -v xvfb-run > /dev/null || { echo "there is no display, and no xvfb-run to make one"; exit 1; }
  exec xvfb-run -a "$BASH" "$0" "$@"
fi
built=$(realpath "$1") net=$(realpath "$2")
here=$(dirname "$(realpath "$0")")/framework
work=$(mktemp -d)
export WINEARCH=win32 WINEPREFIX=$work/prefix WINEDEBUG=-all LC_ALL=C.UTF-8
export WINEDLLOVERRIDES='mscoree,mshtml='
trap 'wineserver -k 2> /dev/null' EXIT
timeout 300 wineboot -i > "$work/boot.log" 2>&1 || { tail -30 "$work/boot.log"; exit 1; }
mkdir -p "$work/own/i386-windows" "$work/game"
cp "$built/mono-2.0-bdwgc.dll" "$work/own/i386-windows/"
cp "$built/mscoree.dll" "$WINEPREFIX/drive_c/windows/system32/mscoree.dll"
export WINEDLLPATH=$work/own WINEDLLOVERRIDES='mshtml=;mscoree=n;*mono-2.0-bdwgc=b'
export DEVIANT_NET="Z:${net//\//\\}" DEVIANT_ENGINE="Z:${work//\//\\}\\own"
cd "$work/game"
xna=()
for name in Framework Framework.Game Framework.Graphics; do
  xna+=("-r:$(ls "$net"/lib/mono/gac/Microsoft.Xna.$name/*/Microsoft.Xna.$name.dll | head -1)")
done
# What those forward to. A game made with XNA does not name it; the compiler here has to.
xna+=("-r:$(ls "$net"/lib/mono/gac/WineMono.FNA/*/WineMono.FNA.dll | head -1)")
mcs -nologo -target:library -out:Beside.dll "$here/Beside.cs" || exit 1
mcs -nologo -sdk:4.5 -platform:x86 -r:Beside.dll -r:System.Xml.Linq.dll -r:System.Configuration.dll -out:Console.exe "$here/Console.cs" || exit 1
printf '<configuration><appSettings><add key="key" value="read from the config"/></appSettings></configuration>' > Console.exe.config
mcs -nologo -platform:x86 -r:System.Windows.Forms.dll -r:System.Drawing.dll -out:Forms.exe "$here/Forms.cs" || exit 1
mcs -nologo -platform:x86 "${xna[@]}" -out:Xna.exe "$here/Xna.cs" || exit 1
failed=0
expect() { # NAME CODE_EXPECTED CODE LINE...
  local name=$1 wanted=$2 got=$3 missing=0
  shift 3
  for line in "$@"; do grep -qF -- "$line" "$name.log" || missing=1; done
  if [ "$got" = "$wanted" ] && [ $missing = 0 ]; then echo "ok      $name"; else echo "failed  $name: ended with $got"; tail -30 "$name.log"; failed=1; fi
}
timeout 120 wine Console.exe one "two words" > Console.log 2>&1
expect Console 7 $? 'arguments: one|two words' 'runtime: 32 bits' 'linq: 1683' 'module: Console.exe' 'callbacks: True' 'xml: 3' 'threads: 6' 'memory: 200' "beside: a library of the program's own" 'settings: read from the config'
timeout 120 wine Forms.exe > Forms.log 2>&1
expect Forms 0 $? clicked 'picture: 8'
timeout 180 wine Xna.exe > Xna.log 2>&1
expect Xna 0 $? 'drawn: 30 frames, True' 'the game ended'
exit $failed
