#!/bin/bash
# Runs the app on a real Android system in a container and drives Windows test programs through it.
# Usage: run.sh APK PROGRAMS_FOLDER RESULTS_FOLDER
set -u
apk=$1 programs=$2 results=$3
mkdir -p "$results"
package=app.gamedeck
files=/data/user/0/$package/files
prefix=$files/wine/prefix
failed=0
launch=0

# A system that stops answering must fail the test, not sit until the job is thrown away with its logs.
device() { timeout 180 adb -s localhost:5555 "$@"; }
on() { device shell "$@"; }
as_app() { on "run-as $package sh -c '$1'"; }

say() { echo "== $(date +%T) $*"; }
check() { # description, pattern, file
    if grep -qE "$2" "$3" 2>/dev/null; then say "PASS $1"; else say "FAIL $1"; failed=1; fi
}

say "starting Android"
docker run -d --name android --privileged -p 5555:5555 redroid/redroid:14.0.0_64only-latest \
    androidboot.redroid_gpu_mode=guest androidboot.redroid_width=1280 androidboot.redroid_height=720 >/dev/null
for _ in $(seq 120); do
    adb connect localhost:5555 >/dev/null 2>&1
    [ "$(on getprop sys.boot_completed 2>/dev/null | tr -d '\r')" = 1 ] && break
    sleep 2
done
on settings put global hidden_api_policy 1
on svc power stayon true
on settings put secure immersive_mode_confirmations confirmed
device install -g "$apk" || exit 1
as_app "mkdir -p files/test"
for file in "$programs"/*.exe "$programs"/*.dll; do
    # One by one: the app may open a file in /data/local/tmp but not list the folder.
    name=$(basename "$file")
    device push "$file" /data/local/tmp/ >/dev/null
    as_app "cp /data/local/tmp/$name files/test/$name"
done
as_app "ls -l files/test"

test_log() { as_app "cat files/wine/prefix/drive_c/gamedeck-test.log" 2>/dev/null | tr -d '\r'; }

start() { # program, extra variables
    launch=$((launch + 1))
    on am force-stop $package
    as_app "rm -f files/wine/prefix/drive_c/gamedeck-test.log"
    device logcat -c
    on "am start -n $package/.play.GameActivity --el launch $launch --es program 'Z:\\data\\user\\0\\$package\\files\\test\\$1' --es variables '$2'"
}

wait_for() { # pattern, seconds
    for i in $(seq $(($2 / 3))); do
        test_log | grep -qE "$1" && return 0
        # A game that has ended will not say anything more.
        [ "$i" -gt 5 ] && ! on pidof $package:game >/dev/null && return 1
        sleep 3
    done
    return 1
}

collect() { # name
    on screencap -p /sdcard/shot.png && device pull /sdcard/shot.png "$results/$1.png" >/dev/null
    test_log > "$results/$1.test.log"
    as_app "cat files/wine/wine.log" > "$results/$1.wine.log" 2>&1
    device logcat -d > "$results/$1.logcat.txt"
    on ps -A -o PID,RSS,NAME,ARGS > "$results/$1.ps.txt"
}

if [ "${ONLY:-}" = steamtime ]; then
logs="files/wine/prefix/drive_c/Program Files (x86)/Steam/logs"
state() { as_app "cat \"$logs/$1.txt\"" 2>/dev/null | grep -c "$2"; }
part() { printf '%s' "$1" | base64 -w0 | tr '+/' '-_' | tr -d '='; }
claims='{"iss":"steam","sub":"76561197960287930","aud":["client","web","renew","derive"],"exp":2000000000,"nbf":1700000000,"iat":1700000000,"jti":"0001_00000001_00001","oat":1700000000,"rt_exp":2000000000,"per":1,"ip_subject":"1.1.1.1","ip_confirmer":"1.1.1.1"}'
fake_token="$(part '{"typ":"JWT","alg":"EdDSA"}').$(part "$claims").$(head -c 64 /dev/zero | base64 -w0 | tr '+/' '-_' | tr -d '=')"
signin="--es signin gamedecktest:76561197960287930:$fake_token"
here=$(cd "$(dirname "$0")" && pwd)
# Which part of the whole test makes Steam's browser come up?
part_of_test() { # first line, line after the last
    eval "$(awk -v from="$1" -v to="$2" 'index($0, from) == 1 { on = 1 } index($0, to) == 1 { on = 0 } on' "$0")"
}
case $ORDER in
input) part_of_test 'say "64-bit window, input' 'say "32-bit window"' ;;
download) part_of_test 'say "a downloaded game' 'say "3D picture"' ;;
legacy) part_of_test 'say "3D picture"' "say \"GameDeck's own Direct3D 11" ;;
direct3d) part_of_test "say \"GameDeck's own Direct3D 11" "say \"GameDeck's own translator" ;;
translator) part_of_test "say \"GameDeck's own translator" 'if grep -q gamedeckcpu' ;;
esac
on am force-stop $package
sleep 3
launch=$((launch + 1))
say "first start of Steam, $ORDER"
on "am start -n $package/.play.GameActivity --el launch $launch --ez steam true --es variables '' $signin"
for i in $(seq 60); do [ "$(state steamui_login SetLoginState)" -ge 1 ] && break; sleep 3; done
say "ready: $(state steamui_html CreateResponse) created, $(state steamui_html BrowserReady) ready, $(state steamui_login SetLoginState) signing in"
collect first
for log in steamui_html webhelper cef_log; do as_app "cat \"$logs/$log.txt\"" > "$results/first.$log.txt" 2>&1; done
on am force-stop $package
sleep 5
for hive in system user; do as_app "cat files/wine/prefix/$hive.reg" > "$results/$hive.reg" 2>&1; done
as_app "find files -type f -size -200000k ! -name \"*.log\" -exec md5sum {} +" > "$results/files.txt" 2>&1
exit 0
if [ "$(state steamui_html BrowserReady)" = 0 ]; then
    # Steam was the first program ever here. Does it change anything if another one was there before?
    start window.exe ""
    wait_for '^window' 120
    sleep 5
    launch=50
    on am force-stop $package
    on "am start -n $package/.play.GameActivity --el launch 51 --ez steam true $signin"
    for i in $(seq 20); do [ "$(state steamui_login SetLoginState)" -ge 1 ] && break; sleep 3; done
    say "after another program: $(state steamui_html CreateResponse) created, $(state steamui_html BrowserReady) ready, $(state steamui_login SetLoginState) signing in"
    collect second
fi
as_app "mkdir -p files/games/999/bin files/settings"
as_app "cp files/test/window.exe files/games/999/bin/Game.exe"
as_app "touch files/games/999/bin/steam_api64.dll"
# Where each thread of the browser stands. The container's processes are the host's as well.
stacks() { # name
    for pid in $(pgrep -f 'cef.win64.steamwebhelper.exe'); do
        sudo cat "/proc/$pid/maps" > "$results/$1.$pid.maps"
        tr '\0' ' ' < "/proc/$pid/cmdline" | cut -c1-600 > "$results/$1.$pid.cmd"
        for t in /proc/"$pid"/task/*; do echo "${t##*/} $(sudo cat "$t/stat" | cut -d' ' -f3,14,15) $(sudo cat "$t/syscall")"; done > "$results/$1.$pid.tasks" 2>&1
        sudo STACKS="$results/$1.$pid.stacks" timeout 60 gdb -q -batch -nx -iex 'set auto-solib-add off' -iex 'set debuginfod enabled off' \
            -p "$pid" -x "$here/stacks.py" > "$results/$1.$pid.gdb" 2>&1 &
    done
    wait
    sudo chmod a+r "$results"/*
}
# Which of the other tests makes Steam's browser come up? One after the other, with Steam after each.
opens() { # name, variables
    ready=$(state steamui_html BrowserReady)
    launch=$((launch + 1))
    on am force-stop $package
    sleep 2
    on "am start -n $package/.play.GameActivity --el launch $launch --ez steam true $signin --es variables '$2'" >/dev/null
    for i in $(seq 25); do [ "$(state steamui_html BrowserReady)" -gt "$ready" ] && break; sleep 1; done
    say "Steam after $1: ready $(($(state steamui_html BrowserReady) - ready))"
    collect "after-$1"
}
opens nothing ''
opens traced 'WINEDEBUG=err+all,+msg,+win,+pid,+timestamp'
opens again ''
start window.exe "WINEDEBUG=err+all,+loaddll"
wait_for '^window' 60; sleep 3
on input tap 750 300; sleep 1
on input keyevent KEYCODE_A; sleep 1
on input swipe 1142 626 1142 626 300; sleep 3
opens touched ''
start window32.exe "WINEDEBUG=err+all,+loaddll"
wait_for '^window' 60; sleep 5
opens window32 ''
start vulkan.exe "WINEDEBUG=err+all"
wait_for 'frames 200|failed|no device|cannot|missing' 60; sleep 3
opens vulkan ''
echo '{"program":null,"screen":"AUTO","frameLimit":"GAME","controls":"GAMEPAD","touch":"DIRECT","startSteam":false,"translator":"OWN"}' > "$results/0.json"
device push "$results/0.json" /data/local/tmp/0.json >/dev/null
as_app "cp /data/local/tmp/0.json files/settings/0.json"
for round in 1 2 3; do
    start cpu64.exe 'GAMEDECK_TEST_FILE=C:\\gamedeck-test.log;WINEDEBUG=err+all'
    wait_for '^[0-9]+ failed' 120
    collect "looking$round"
    grep -E 'FAILED|looking|alone|of 4000|not there|code number|ended with|failed$' "$results/looking$round.test.log"
done
opens cpu64 ''
exit 0
fi

if [ "${ONLY:-}" != steam ]; then
say "64-bit window, input, sound"
start window.exe "WINEDEBUG=err+all,warn+explorer,+explorer,+process,+android,+loaddll"
# The first start downloads the runtime and sets Windows up.
wait_for '^window' 900
sleep 8
# Somewhere the on-screen controller does not cover.
on input tap 750 300
sleep 1
on input keyevent KEYCODE_A
sleep 1
# The controller drawn on the screen: its A button.
on input swipe 1142 626 1142 626 300
sleep 4
collect window
check "a window appeared" '^window 1280 720 bits 64' "$results/window.test.log"
# Nothing else can work without this one.
if [ $failed = 1 ]; then
    grep -v 'Downloading' "$results/window.logcat.txt" | grep -E 'GameDeck|wine|AndroidRuntime|DEBUG' | tail -40
    tail -150 "$results/window.wine.log" | cut -c1-200
    exit 1
fi
check "a tap reached it" '^left ' "$results/window.test.log"
check "a key reached it" '^key 65' "$results/window.test.log"
check "a controller is seen" '^controller connected' "$results/window.test.log"
check "a screen button is pressed" '^buttons 1000' "$results/window.test.log"
check "sound plays" '^sound write 0 played [1-9]' "$results/window.test.log"

say "menu and switching away"
on input tap 640 15
sleep 2
on screencap -p /sdcard/shot.png && device pull /sdcard/shot.png "$results/menu.png" >/dev/null
on input keyevent KEYCODE_BACK
on input keyevent KEYCODE_HOME
sleep 4
on ps -A -o PID,STAT,NAME,ARGS > "$results/background.ps.txt"
on "am start -n $package/.play.GameActivity"
sleep 3
on input tap 900 300
sleep 3
test_log > "$results/after.test.log"
check "it goes on after switching away" '^left (8|9)[0-9][0-9] ' "$results/after.test.log"
as_app "cat files/wine/wine.log" | grep 'gamedeck: put to rest' > "$results/rest-early.log"
check "a waiting game is stopped" '^ *[0-9]+ T.*window\.exe' "$results/background.ps.txt"
if [ -s "$results/rest-early.log" ]; then say "FAIL a waiting game keeps its memory"; failed=1; else say "PASS a waiting game keeps its memory"; fi
# What Android says when it is running out of memory.
on input keyevent KEYCODE_HOME
sleep 3
on am send-trim-memory $package:game RUNNING_CRITICAL
sleep 5
on ps -A -o PID,STAT,NAME,ARGS > "$results/rested.ps.txt"
as_app "cat files/wine/wine.log" | grep 'gamedeck: put to rest' > "$results/rest.log"
head -5 "$results/rest.log"
check "a waiting game gives its memory up when Android runs short" 'put to rest [1-9]' "$results/rest.log"
check "it is stopped again after that" '^ *[0-9]+ T.*window\.exe' "$results/rested.ps.txt"

say "32-bit window"
start window32.exe ""
wait_for '^window' 180
sleep 8
collect window32
check "a 32-bit window appeared" '^window 1280 720 bits 32' "$results/window32.test.log"

say "a downloaded game, found and started the way Play does it"
as_app "mkdir -p files/games/999/bin && cp files/test/window.exe files/games/999/bin/Game.exe"
# Without Steam here; going through it is tried further on, once it is installed.
echo '{"program":null,"screen":"AUTO","frameLimit":"GAME","controls":"GAMEPAD","touch":"DIRECT","startSteam":false}' > "$results/999.json"
device push "$results/999.json" /data/local/tmp/999.json >/dev/null
as_app "mkdir -p files/settings && cp /data/local/tmp/999.json files/settings/999.json"
launch=$((launch + 1))
on am force-stop $package
as_app "rm -f files/wine/prefix/drive_c/gamedeck-test.log"
device logcat -c
on "am start -n $package/.play.GameActivity --el launch $launch --ei app 999"
wait_for '^window' 180
sleep 5
collect game
check "Play finds and starts the program" '^window 1280 720' "$results/game.test.log"
check "Windows programs wait for one another the fast way" 'fsync: up and running' "$results/game.wine.log"

say "3D picture"
start vulkan.exe "WINEDEBUG=err+all,warn+vulkan,+vulkan"
wait_for 'frames 200|failed|no device|cannot|missing' 300
sleep 3
collect vulkan
check "a game's Direct3D is the translator" 'DXVK: v' "$results/vulkan.wine.log"
# Frames cannot be checked here: Wine presents only on drivers that can hand Android a fence, as
# phones' drivers do and the software one does not.
check "a 3D game reaches the graphics driver" '^vulkan device ' "$results/vulkan.test.log"

say "3D picture with the DXVK for older graphics chips"
as_app "touch files/dxvk-legacy"
start vulkan.exe "WINEDEBUG=err+all,warn+vulkan,+vulkan"
wait_for 'frames 200|failed|no device|cannot|missing' 300
sleep 3
collect vulkan-legacy
# 0x807001 is 2.7.1 the way Vulkan writes a version.
check "the older translator loads" 'Engine name "DXVK", engine version 0x807001' "$results/vulkan-legacy.wine.log"
check "a 3D game reaches the graphics driver through it" '^vulkan device ' "$results/vulkan-legacy.test.log"
as_app "rm files/dxvk-legacy"

say "GameDeck's own Direct3D 11"
echo '{"program":null,"screen":"AUTO","frameLimit":"GAME","controls":"GAMEPAD","touch":"DIRECT","startSteam":false,"direct3d":"OWN"}' > "$results/0.json"
device push "$results/0.json" /data/local/tmp/0.json >/dev/null
as_app "mkdir -p files/settings && cp /data/local/tmp/0.json files/settings/0.json"
for program in direct3d direct3d32; do
    # Without the tests that show a picture, for the same reason as above.
    start "$program.exe|-shown" 'GAMEDECK_TEST_FILE=C:\\gamedeck-test.log'
    wait_for '^[0-9]+ tests|^no device|the device is gone' 300
    collect $program
    # The container's driver is too old to draw with, and a phone's is not: what is drawn is checked
    # by the d3d workflow, on an ARM machine as well.
    check "$program: it is the one that is asked" 'gamedeck: (Direct3D on|.* is needed|.* lacks|the driver cannot)' "$results/$program.wine.log"
    check "$program: it draws, or says that it cannot" '^[0-9]+ tests, 0 failed|^no device: 887a0004' "$results/$program.test.log"
done
as_app "rm files/settings/0.json"

say "GameDeck's own translator of instructions"
echo '{"program":null,"screen":"AUTO","frameLimit":"GAME","controls":"GAMEPAD","touch":"DIRECT","startSteam":false,"translator":"OWN","avx":true}' > "$results/0.json"
device push "$results/0.json" /data/local/tmp/0.json >/dev/null
as_app "cp /data/local/tmp/0.json files/settings/0.json"
for bits in 64 32; do
    start "cpu$bits.exe" 'GAMEDECK_TEST_FILE=C:\\gamedeck-test.log;WINEDEBUG=err+all,+loaddll'
    wait_for '^[0-9]+ failed' 180
    collect "cpu$bits"
    check "$bits bits: it is the one that is asked" "gamedeckcpu$bits" "$results/cpu$bits.wine.log"
    check "$bits bits: programs run right" '^0 failed' "$results/cpu$bits.test.log"
    check "$bits bits: they are told about AVX" '^ok +AVX' "$results/cpu$bits.test.log"
done
for program in window window32; do
    start "$program.exe" "WINEDEBUG=err+all,+loaddll"
    wait_for '^window' 180
    sleep 8
    on input tap 750 300
    sleep 4
    collect "own-$program"
    if grep -qi fex "$results/own-$program.wine.log"; then say "FAIL $program: FEX is not there"; failed=1; else say "PASS $program: FEX is not there"; fi
    check "$program: it appears" '^window 1280 720' "$results/own-$program.test.log"
    check "$program: a tap reaches it" '^left ' "$results/own-$program.test.log"
    check "$program: sound plays" '^sound write 0 played [1-9]' "$results/own-$program.test.log"
done
as_app "rm files/settings/0.json"
# And back to the ready-made one, as somebody would who is not content with ours.
start window.exe "WINEDEBUG=err+all,+loaddll"
wait_for '^window' 180
collect back
check "the ready-made one comes back" '^window 1280 720' "$results/back.test.log"
if grep -q gamedeckcpu "$results/back.wine.log"; then say "FAIL ours is out of the way then"; failed=1; else say "PASS ours is out of the way then"; fi

fi

say "Valve's Steam client installs and opens"
steam_logs="files/wine/prefix/drive_c/Program Files (x86)/Steam/logs"
part() { printf '%s' "$1" | base64 -w0 | tr '+/' '-_' | tr -d '='; }
claims='{"iss":"steam","sub":"76561197960287930","aud":["client","web","renew","derive"],"exp":2000000000,"nbf":1700000000,"iat":1700000000,"jti":"0001_00000001_00001","oat":1700000000,"rt_exp":2000000000,"per":1,"ip_subject":"1.1.1.1","ip_confirmer":"1.1.1.1"}'
fake_token="$(part '{"typ":"JWT","alg":"EdDSA"}').$(part "$claims").$(head -c 64 /dev/zero | base64 -w0 | tr '+/' '-_' | tr -d '=')"
watch_steam() { # name, extra variables
    on am force-stop $package
    as_app "rm -f \"$steam_logs/steamui_html.txt\""
    device logcat -c
    launch=$((launch + 1))
    # A sign-in that Steam will refuse, to see that the client takes it up.
    on "am start -n $package/.play.GameActivity --el launch $launch --ez steam true --es variables '$2' --es signin gamedecktest:76561197960287930:$fake_token"
    # The client first downloads itself, which takes long under translation.
    steam_failed=0
    for minute in $(seq "${STEAM_MINUTES:-9}"); do
        sleep 60
        on screencap -p /sdcard/shot.png && device pull /sdcard/shot.png "$results/$1-$minute.png" >/dev/null
        # A refusal is final: nothing more will happen.
        if device logcat -d | grep -q 'GameDeck: failed' ||
            as_app "cat \"$steam_logs/steamui_html.txt\"" 2>/dev/null | grep -q 'Timed out waiting for webhelper'; then
            steam_failed=1
            break
        fi
    done
    collect "$1"
    on ps -A -o PID,RSS,ARGS | grep -i 'steam' | cut -c1-300 > "$results/$1.ps.txt"
    as_app "cat \"$steam_logs/steamui_html.txt\"" > "$results/$1.html.txt" 2>&1
}
watch_steam steam "${STEAM_VARIABLES:-}"
check "Steam opens its window" 'CreateResponse' "$results/steam.html.txt"
as_app "cat \"files/wine/prefix/drive_c/users/steamuser/AppData/Local/Steam/local.vdf\"" > "$results/steam.local.txt" 2>&1
check "the app's sign-in is handed to Steam" 'ConnectCache' "$results/steam.local.txt"
as_app "ls -la \"$steam_logs\"" > "$results/steam.logs.txt" 2>&1

steam="files/wine/prefix/drive_c/Program Files (x86)/Steam"
for log in console_log bootstrap_log steamui_html cef_log webhelper_js connection_log steamui_login; do
    as_app "cat \"$steam/logs/$log.txt\"" > "$results/steam.$log.txt" 2>&1
done
echo "--- what Steam did with the sign-in"
cat "$results/steam.steamui_login.txt" | tail -8
grep -E 'U:1:22202|Log session|Logging' "$results/steam.connection_log.txt" | head -5
grep -iE 'gamedecktest|logon|logging on|connectcache|token|refresh|auto' "$results"/steam.connection_log.txt "$results"/steam.console_log.txt | tail -30

say "Play through a Steam that nobody has signed in to"
on am force-stop $package
as_app "rm -f files/settings/999.json files/wine/prefix/drive_c/gamedeck-test.log"
# Steam is started only for a game that carries its library.
as_app "touch files/games/999/bin/steam_api64.dll"
device logcat -c
launch=$((launch + 1))
on "am start -n $package/.play.GameActivity --el launch $launch --ei app 999"
wait_for '^window' 600
sleep 5
collect game-steam
check "the game starts although Steam never signed in" '^window 1280 720' "$results/game-steam.test.log"

head -50 "$results"/*.test.log
exit $failed
