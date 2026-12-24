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

device() { adb -s localhost:5555 "$@"; }
on() { device shell "$@"; }
as_app() { on "run-as $package sh -c '$1'"; }

say() { echo "== $*"; }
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
for file in "$programs"/*.exe; do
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

say "32-bit window"
start window32.exe ""
wait_for '^window' 180
sleep 8
collect window32
check "a 32-bit window appeared" '^window 1280 720 bits 32' "$results/window32.test.log"

say "a downloaded game, found and started the way Play does it"
as_app "mkdir -p files/games/999/bin && cp files/test/window.exe files/games/999/bin/Game.exe"
launch=$((launch + 1))
on am force-stop $package
as_app "rm -f files/wine/prefix/drive_c/gamedeck-test.log"
device logcat -c
on "am start -n $package/.play.GameActivity --el launch $launch --ei app 999"
wait_for '^window' 180
sleep 5
collect game
check "Play finds and starts the program" '^window 1280 720' "$results/game.test.log"

say "Direct3D 11"
# Android's built-in software driver lacks features Direct3D needs, so the game is given Mesa's, the
# way it is given Turnip on a Snapdragon. It is copied next to what it needs, where the app may load it.
libraries=$(mktemp -d)
queue=(hw/vulkan.lvp.so)
while [ ${#queue[@]} -gt 0 ]; do
    library=${queue[0]}
    queue=("${queue[@]:1}")
    name=$(basename "$library")
    [ -e "$libraries/$name" ] && continue
    if ! device pull "/vendor/lib64/$library" "$libraries/$name" >/dev/null 2>&1; then
        # Mesa's compiler is not where the driver is. Everything else from the system is found anyway.
        case $name in libLLVM*) ;; *) continue ;; esac
        found=$(on "find /system /system_ext /apex /vendor -name $name 2>/dev/null" | head -1 | tr -d '\r')
        echo "$name: ${found:-missing}"
        [ -n "$found" ] && device pull "$found" "$libraries/$name" >/dev/null || continue
    fi
    for needed in $(readelf -d "$libraries/$name" | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p'); do
        queue+=("$needed")
    done
done
for file in "$libraries"/*; do
    name=$(basename "$file")
    device push "$file" /data/local/tmp/ >/dev/null
    as_app "cp /data/local/tmp/$name files/test/$name"
done
as_app "ls -l files/test"
folder=/data/user/0/$package/files
runtime=$(as_app "ls files/runtime" | grep amphora | head -1 | tr -d '\r')
start d3d.exe "WINE_ANDROID_VULKAN_HAL=$folder/test/vulkan.lvp.so;LD_LIBRARY_PATH=$folder/runtime/$runtime/lib:$folder/test"
wait_for 'frames 200|device [89a-f]' 300
sleep 3
collect d3d
check "Direct3D shows frames" 'frames 200' "$results/d3d.test.log"

say "Valve's Steam client installs and opens"
on am force-stop $package
device logcat -c
launch=$((launch + 1))
on "am start -n $package/.play.GameActivity --el launch $launch --ez steam true --es variables 'WINEDEBUG=err+all,+process,+seh'"
for _ in $(seq 100); do
    device logcat -d | grep -qE 'GameDeck: (failed|the desktop ended)' && break
    as_app "ls \"files/wine/prefix/drive_c/Program Files (x86)/Steam/logs\"" 2>/dev/null | grep -q . && break
    sleep 6
done
# The client now updates itself, which takes long under translation.
for minute in $(seq 10); do
    sleep 60
    on screencap -p /sdcard/shot.png && device pull /sdcard/shot.png "$results/steam-$minute.png" >/dev/null
    on ps -A -o PID,RSS,ARGS | grep -i 'steam' | cut -c1-200 > "$results/steam-$minute.ps.txt"
done
collect steam
as_app "ls -la \"files/wine/prefix/drive_c/Program Files (x86)/Steam\" \"files/wine/prefix/drive_c/Program Files (x86)/Steam/logs\"" > "$results/steam.files.txt" 2>&1

steam="files/wine/prefix/drive_c/Program Files (x86)/Steam"
for log in console_log bootstrap_log steamui_html cef_log webhelper_js connection_log; do
    as_app "cat \"$steam/logs/$log.txt\"" > "$results/steam.$log.txt" 2>&1
done

head -50 "$results"/*.test.log
exit $failed
