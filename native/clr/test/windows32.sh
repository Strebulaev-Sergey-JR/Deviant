#!/usr/bin/env bash
# The engine of 32-bit games under 32-bit Wine on a PC, where x86 code runs as it is: a program that
# drives the library the way a player does, every test program next to what the distribution's Mono
# says, and all methods of the class library.
# Usage: windows32.sh BUILT_FOLDER [CLASS_LIBRARY], with what "clr.sh windows32 BUILT_FOLDER" made.
# The library is to be one for Windows, as games bring it (unity-library.sh), and the system is to
# know the locale en_US.UTF-8, which the reference speaks then.
# On an ARM machine, as on a phone, the x86 code runs through our own translator: TRANSLATOR names its
# gamedeckcpu32.dll, and the Wine is one for ARM with FEX, which sets up the prefix.
set -uo pipefail
built=$(realpath "$1")
library=$(realpath "${2:-/usr/lib/mono/4.5}")
here=$(dirname "$(realpath "$0")")
work=$(mktemp -d)
translator=
if [ -n "${TRANSLATOR:-}" ]; then
  translator=$(realpath -e "$TRANSLATOR") || exit 1
  export HODLL=libwow64fex.dll
else
  export WINEARCH=win32
fi
export WINEPREFIX=$work/prefix WINEDEBUG=-all WINEDLLOVERRIDES='mscoree,mshtml=' LC_ALL=C.UTF-8 TERM=dumb
WINE=$(command -v wine) || { echo "there is no wine"; exit 1; }
export WINE
trap 'wineserver -k 2> /dev/null' EXIT
timeout 300 wineboot -i > "$work/boot.log" 2>&1 || { tail -30 "$work/boot.log"; exit 1; }
if [ -n "$translator" ]; then
  timeout 60 wineserver -w || wineserver -k
  cp "$translator" "$WINEPREFIX/drive_c/windows/system32/gamedeckcpu32.dll" || exit 1
  export HODLL=gamedeckcpu32.dll
fi
failed=()
part() { echo "---- $1"; }
result() {
  if [ "$1" = 0 ]; then echo "ok      $2"; else echo "failed  $2"; failed+=("$2"); fi
}

part "the library, driven like a player"
# As in a game: its own engine lies next to the player, and Wine puts ours in its place.
mkdir -p "$work/game/lib" "$work/own/i386-windows"
cp "$built/host.exe" "$built/native.dll" "$work/game/"
mcs -unsafe -d:WINDOWS -target:library -out:"$work/game/Guest.dll" "$here/embed/Guest.cs" || exit 1
cp "$library"/{mscorlib,System.Core,System,System.Configuration,System.Security,System.Xml,Mono.Security}.dll "$work/game/lib/"
cp "$built/native.dll" "$work/game/mono-2.0-bdwgc.dll"
cp "$built/mono-2.0-bdwgc.dll" "$work/own/i386-windows/"
cd "$work/game"
ours() { WINEDLLPATH=$work/own WINEDLLOVERRIDES='mscoree,mshtml=;*mono-2.0-bdwgc=b' timeout "$@"; }
game() { ours 120 "$WINE" host.exe ./mono-2.0-bdwgc.dll "$@" native.dll; }

WINEDEBUG=-all${translator:+,+loaddll} game lib Guest.dll > out.log 2> wine.log
code=$?
# Every check says for itself how it went.
tr -d '\r' < out.log
grep -q '^all is well' out.log
good=$?
[ $good = 0 ] || { echo "ended with $code"; grep -v ':loaddll:' wine.log | head -c 6000; }
result $good "host test"
if [ -n "$translator" ]; then
  # What ran the x86 code has to be ours, or all of this says nothing.
  grep -qi 'loaddll:.*gamedeckcpu32\.dll' wine.log
  result $? "our translator runs the program"
fi

# A failure in x86 code below the game's C# code ends the game, instead of going round for ever.
(export WINEDLLOVERRIDES='winedbg.exe='; WINEDLLPATH=$work/own WINEDLLOVERRIDES="$WINEDLLOVERRIDES;mscoree,mshtml=;*mono-2.0-bdwgc=b" timeout 60 "$WINE" host.exe ./mono-2.0-bdwgc.dll lib Guest.dll native.dll fail; echo "ended with $?") > fail.log 2>&1
grep -q 'it fails now' fail.log && ! grep -q 'it goes on\|ended with \(0\|124\)' fail.log
good=$?
[ $good = 0 ] || sed -n '/it fails now/,$p' fail.log | head -12
result $good "a failure ends the game"

# The check before the first start, and then the game with what that has compiled.
mkdir managed store
cp lib/*.dll Guest.dll managed/
printf 'x\0mono_jit_init_version\0mono_runtime_invoke\0' > player.dll
printf 'wait-for-native-debugger=0\r\ngc-max-time-slice=0\r\n' > boot.config
ours 200 "$WINE" "$built/clr-prepare.exe" ./mono-2.0-bdwgc.dll managed player.dll store > prepare.log 2>&1 || echo "the check ended with $?"
grep -q '^yes' store/verdict
good=$?
[ $good = 0 ] || { tail -c 3000 prepare.log; head -c 6000 store/verdict; }
result $good "the check before the first start"
CLR_STORE=store game managed managed/Guest.dll > again.log 2>&1 || echo "ended with $?"
grep -q '^all is well' again.log
good=$?
[ $good = 0 ] || head -c 12000 again.log
result $good "host test with prepared code"

# The console program as an engine for the scripts that test the one for Linux.
cat > "$work/engine" <<END
#!/usr/bin/env bash
set -o pipefail
"$WINE" "$built/console.exe" "\$@" | sed -u 's/\r\$//'
END
chmod +x "$work/engine"

part "programs, next to the distribution's Mono"
# Windows under Wine speaks US English, so the reference has to do the same.
REFERENCE_LOCALE=en_US.UTF-8 "$here/programs.sh" "$work/engine" "$library"
result $? "programs"

part "all methods of the class library"
"$here/libraries.sh" "$work/engine" "$library"
result $? "class library"

if [ ${#failed[@]} != 0 ]; then
  printf 'failed: %s\n' "${failed[@]}"
  exit 1
fi
echo "all is well with the engine of 32-bit games"
