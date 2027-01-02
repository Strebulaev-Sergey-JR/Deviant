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
# The update is tried from the app as it is released now.
first=$apk
[ "${ONLY:-}" != upgrade ] || first=$programs/app-before.apk
device install -g "$first" || exit 1
as_app "mkdir -p files/test"
for file in "$programs"/*.exe "$programs"/*.dll "$programs"/*.wmv "$programs"/*.mp4; do
    [ -e "$file" ] || continue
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
    held > "$results/$1.memory.txt"
    on dumpsys meminfo $package:game > "$results/$1.app.txt"
    pieces > "$results/$1.pieces.txt"
}

# What each program of the app holds: what is shared counts by the part of it, in kilobytes.
held() {
    as_app 'for p in /proc/[0-9]*; do
        [ -r $p/smaps_rollup ] || continue
        # Not with echo, which would take the "\t" in a Windows path for a tab.
        printf "%s\n" "$(grep -E "^(Pss|Pss_Anon|Pss_File|Rss|SwapPss):" $p/smaps_rollup | tr -s " " | cut -d" " -f1,2 | tr "\n" " ") $(tr "\0" " " < $p/cmdline | cut -c1-150)"
    done' 2>/dev/null | sort -t' ' -k4 -rn
}

# The largest pieces of memory that the largest programs hold, in kilobytes: in memory, of these its
# own, and set aside.
pieces() {
    for id in $(on ps -A -o PID,RSS,ARGS | grep -E 'exe|:game' | sort -k2 -rn | head -4 | tr -s ' ' | sed 's/^ //' | cut -d' ' -f1); do
        echo "== $(as_app "cat /proc/$id/cmdline" 2>/dev/null | tr '\0' ' ' | cut -c1-120)"
        as_app "cat /proc/$id/smaps" 2>/dev/null | tr -d '\r' | awk '
            /^[0-9a-f]+-[0-9a-f]+ / { name = $1 " " $2; for (i = 6; i <= NF; i++) name = name " " $i }
            /^Size:/ { size = $2 } /^Pss:/ { pss = $2 }
            /^Private_Dirty:/ { dirty = $2 }
            /^VmFlags:/ { if (pss > 0) print pss, dirty, size, name }' | sort -rn | head -40
    done
}

# The room that the app's files take on the disk, in kilobytes.
room() { # name
    as_app "du -ak files cache" > "$results/$1.room.txt" 2>/dev/null
    say "room taken: $(as_app "du -sk files/runtime files/wine files/shaders cache" 2>/dev/null | tr '\t\n' '  ')"
}

taken() { as_app "du -sk $1" 2>/dev/null | cut -f1; }
below() { # description, kilobytes, limit
    if [ "${2:-0}" -gt 0 ] && [ "$2" -lt "$3" ]; then say "PASS $1: $2"; else say "FAIL $1: $2"; failed=1; fi
}

# What all programs of a run held together, where memory that several share counts once.
together() { sed -n 's/^.* Pss: \([0-9]*\) .*linker64 .*/\1/p' "$results/$1.memory.txt" | awk '{ all += $1 } END { print all + 0 }'; }

# Nothing of DXVK or FEX is in what runs Windows programs, and no program has loaded any of it.
without_others() { # the runs whose logs to look at
    local run found=0
    for run in "$@"; do
        if grep -aiE 'libarm64ecfex|libwow64fex|[\\/]dxvk' "$results/$run.wine.log" | head -5 | grep .; then found=1; fi
    done
    as_app "find files/runtime files/wine/prefix/drive_c/windows -iname \"*fex*\" -o -iname \"*dxvk*\"" > "$results/others.txt" 2>&1
    head -5 "$results/others.txt"
    if [ $found = 0 ] && [ ! -s "$results/others.txt" ]; then say "PASS no DXVK and no FEX: $*"; else say "FAIL no DXVK and no FEX: $*"; failed=1; fi
}

if [ "${ONLY:-}" = upgrade ]; then
    say "a Windows folder of the app as it is released now"
    start window.exe "WINEDEBUG=err+all,+loaddll"
    wait_for '^window' 900
    sleep 8
    collect before
    check "the released app runs" '^window 1280 720' "$results/before.test.log"
    on am force-stop $package
    say "the same, updated to this one"
    device install -r -d -g "$apk" || exit 1
    start window.exe "WINEDEBUG=err+all,+loaddll"
    # It first downloads the new runtime.
    sleep 20
    wait_for '^window' 900
    sleep 8
    collect updated
    check "a 64-bit program runs after the update" '^window 1280 720 bits 64' "$results/updated.test.log"
    start window32.exe "WINEDEBUG=err+all,+loaddll"
    wait_for '^window' 300
    sleep 8
    collect updated32
    check "a 32-bit program runs after the update" '^window 1280 720 bits 32' "$results/updated32.test.log"
    for bits in 64 32; do
        start "cpu$bits.exe" 'GAMEDECK_TEST_FILE=C:\\gamedeck-test.log;WINEDEBUG=err+all,+loaddll'
        wait_for '^[0-9]+ failed' 180
        collect "updated-cpu$bits"
        check "$bits bits: programs run right after the update" '^0 failed' "$results/updated-cpu$bits.test.log"
    done
    without_others updated updated32 updated-cpu64 updated-cpu32
    as_app "cat files/wine/prefix/system.reg" > "$results/system.reg"
    check "Windows names our translator for 64 bits" 'gamedeckcpu64\.dll' "$results/system.reg"
    check "Windows names our translator for 32 bits" 'gamedeckcpu32\.dll' "$results/system.reg"
    exit $failed
fi

if [ "${ONLY:-}" = own ]; then
    say "a game of the player's own, from a folder"
    as_app "mkdir -p \"files/test/Test Game/Test Game/data\""
    device push "$programs/window.exe" /data/local/tmp/ >/dev/null
    as_app "cp /data/local/tmp/window.exe \"files/test/Test Game/Test Game/window.exe\" && echo level > \"files/test/Test Game/Test Game/data/level.dat\""
    device push "$programs/own.zip" /data/local/tmp/ >/dev/null
    as_app "cp /data/local/tmp/own.zip files/test/own.zip"
    own() { # extras
        on am force-stop $package
        ask "$1"
    }
    ask() { # the same to the app as it runs
        as_app "rm -f files/own.txt"
        on "am start -n $package/.OwnTestActivity $1" >/dev/null
        local answered=0
        for _ in $(seq 60); do
            as_app "cat files/own.txt" 2>/dev/null | grep -qE 'done|failed' && { answered=1; break; }
            sleep 2
        done
        # Without an answer every later step would wait as long again, until the job is out of time.
        if [ $answered = 0 ]; then
            say "FAIL the app did not write files/own.txt when asked: $1"
            device logcat -d | tail -500 > "$results/own-device.txt"
            exit 1
        fi
        as_app "cat files/own.txt" | tr -d '\r' | tee "$results/own.txt"
    }
    number() { sed -n 's/^game \(-[0-9]*\) deleted=false installed=true.*/\1/p' "$results/own.txt" | head -1; }
    own "--es folder \"$files/test/Test Game\""
    cp "$results/own.txt" "$results/own-folder.txt"
    game=$(number)
    check "a folder becomes a game" '^game -1000000000 deleted=false installed=true' "$results/own-folder.txt"
    as_app "ls files/games/$game" > "$results/own-files.txt"
    check "the one folder around it is left out" '^window\.exe' "$results/own-files.txt"
    # It starts the way Play starts it.
    on am force-stop $package
    as_app "rm -f files/wine/prefix/drive_c/gamedeck-test.log"
    on "am start -n $package/.play.GameActivity --el launch 901 --ei app $game --es variables 'WINEDEBUG=err+all,+loaddll'"
    wait_for '^window' 900
    sleep 8
    collect own-run
    check "it runs" '^window 1280 720' "$results/own-run.test.log"
    say "delete it, keeping what it saved, and add it again"
    on am force-stop $package
    as_app "echo progress > files/games/$game/save.dat"
    own "--ez delete true"
    check "it is gone and remembered" '^game -1000000000 deleted=true installed=false' "$results/own.txt"
    own "--es folder \"$files/test/Test Game\""
    check "the same game gets the same number" '^game -1000000000 deleted=false installed=true' "$results/own.txt"
    as_app "cat files/games/$game/save.dat" > "$results/own-save.txt"
    check "its save is back" '^progress' "$results/own-save.txt"
    say "the same from a zip"
    own "--es archive $files/test/own.zip --es name Zipped"
    check "a zip becomes a game" '^game -1000000001 deleted=false installed=true Zipped' "$results/own.txt"
    as_app "ls files/games/-1000000001 files/import" > "$results/own-zip.txt"
    check "it is unpacked" '^window\.exe' "$results/own-zip.txt"
    drive="$prefix/drive_c"
    install() { # name, installer, arguments, folder it installs to
        say "install with $1"
        device push "$programs/$2" /data/local/tmp/ >/dev/null
        as_app "cp /data/local/tmp/$2 files/test/$2"
        own "--es installer $files/test/$2 --es name \"$1\""
        check "$1: it waits to be run" '^job INSTALL ' "$results/own.txt"
        own "--ez install true"
        path=$(sed -n 's/^run //p' "$results/own.txt")
        on am force-stop $package
        device logcat -c
        begun=$(date +%s)
        on "am start -n $package/.play.GameActivity --el launch $begun --ei app -2147483648 --es install '$path' --es install_arguments '$3'" >/dev/null
        sleep 10
        for _ in $(seq 100); do
            on pidof $package:game >/dev/null || break
            sleep 3
        done
        say "$1 took $(($(date +%s) - begun)) s"
        collect "own-install-$2"
        own "--ez taken true"
        installed=$(sed -n "s/^game \(-[0-9]*\) deleted=false installed=true $1/\1/p" "$results/own.txt")
        check "$1: what it installed is a game" "^game -[0-9]* deleted=false installed=true $1" "$results/own.txt"
        as_app "ls files/games/$installed \"$drive/$4/\"" > "$results/own-installed.txt"
        check "$1: the old path leads to it" '\.exe' "$results/own-installed.txt"
        on am force-stop $package
        as_app "rm -f files/wine/prefix/drive_c/gamedeck-test.log"
        on "am start -n $package/.play.GameActivity --el launch $((begun + 1)) --ei app $installed --es variables 'WINEDEBUG=err+all'" >/dev/null
        wait_for '^window' 300
        sleep 5
        collect "own-run-$2"
        check "$1: what was installed starts" '^window 1280 720' "$results/own-run-$2.test.log"
    }
    install "Nsis Game" nsis-setup.exe "/S" "Program Files/Nsis Game"
    install "Msi Game" msi-setup.msi "/qn" "Program Files/Msi Game"
    say "delete leaves no link"
    own "--ez delete true"
    as_app "ls -la \"$drive/Program Files\"" > "$results/own-links.txt"
    if grep -qE 'Nsis Game|Msi Game' "$results/own-links.txt"; then say "FAIL the links are gone"; failed=1; else say "PASS the links are gone"; fi

    say "a torrent from a seeder on this machine, stopped in the middle"
    # One by one: runners come with aria2c, not with mktorrent.
    command -v aria2c >/dev/null || sudo apt-get install -y -qq aria2 >/dev/null
    command -v mktorrent >/dev/null || sudo apt-get install -y -qq mktorrent >/dev/null
    seed=$(mktemp -d)
    mkdir -p "$seed/Torrent Game"
    (cat "$programs/window.exe"; echo torrent) > "$seed/Torrent Game/window.exe"
    head -c 30M /dev/urandom > "$seed/Torrent Game/data.bin"
    (cd "$seed" && mktorrent -l 18 -o game.torrent "Torrent Game" >/dev/null)
    hash=$(aria2c -S "$seed/game.torrent" | sed -n 's/^Info Hash: //p')
    [ -n "$hash" ] || { say "FAIL no torrent could be made to seed"; exit 1; }
    host=$(docker network inspect bridge -f '{{(index .IPAM.Config 0).Gateway}}')
    aria2c -d "$seed" -V --seed-ratio=0.0 --listen-port=6881 --enable-dht=false --bt-enable-lpd=false \
        --max-overall-upload-limit=1M "$seed/game.torrent" > "$results/seeder.log" 2>&1 &
    seeder=$!
    own "--es magnet \"magnet:?xt=urn:btih:$hash&x.pe=$host:6881\""
    for _ in $(seq 30); do
        ask "--ez loading true"
        grep -qE '^loaded [1-9]' "$results/own.txt" && break
    done
    ask "--ez pause true"
    check "it stops in the middle" '^loaded [1-9][0-9]* of 3[0-9]{7}' "$results/own.txt"
    part=$(as_app "du -sk files/import" | cut -f1)
    below "kilobytes there when stopped" "$part" 31000
    ask "--ez resume true"
    for _ in $(seq 40); do
        ask "--ez nothing true"
        grep -qE 'installed=true Torrent Game' "$results/own.txt" && break
        sleep 3
    done
    check "it goes on and becomes a game" 'installed=true Torrent Game' "$results/own.txt"
    kill $seeder 2>/dev/null
    exit $failed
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
on input swipe 1062 578 1062 578 300
sleep 1
# And from there to X beside it, without lifting the finger.
on input swipe 1062 578 986 486 900
sleep 4
collect window
as_app "cat files/presses" > "$results/presses.txt"; cat "$results/presses.txt"
on cmd locale set-app-locales $package --locales ru
on wm density 320
sleep 5
on input tap 640 24
sleep 2
on screencap -p /sdcard/shot.png && device pull /sdcard/shot.png "$results/menu-ru.png" >/dev/null
# Closed again, for the tap below to open it rather than to fall beside it.
on input keyevent KEYCODE_BACK
on wm density reset
on cmd locale set-app-locales $package --locales en
check "a window appeared" '^window 1280 720 bits 64' "$results/window.test.log"
# Nothing else can work without this one.
if [ $failed = 1 ]; then
    grep -v 'Downloading' "$results/window.logcat.txt" | grep -E 'Deviant|wine|AndroidRuntime|DEBUG' | tail -40
    tail -150 "$results/window.wine.log" | cut -c1-200
    exit 1
fi
check "a tap reached it" '^left ' "$results/window.test.log"
check "a key reached it" '^key 65' "$results/window.test.log"
check "a controller is seen" '^controller connected' "$results/window.test.log"
check "a screen button is pressed" '^buttons 1000' "$results/window.test.log"
check "a finger slides from one button to the next" '^buttons 4000' "$results/window.test.log"
check "DirectInput finds the controller" '^dinput device ' "$results/window.test.log"
check "DirectInput sees a button" '^dinput buttons [0-9a-f]*[1-9a-f]' "$results/window.test.log"
check "raw input hears the controller" '^rawinput report' "$results/window.test.log"
check "the report tells how the buttons were pressed" '^  A 2 times, middle hold [0-9]+ ms, shortest [0-9]+, 0 from near an edge' "$results/presses.txt"
check "sound plays" '^sound write 0 played [1-9]' "$results/window.test.log"
check "left to itself the app takes its own translator" 'gamedeckcpu64' "$results/window.wine.log"
check "a crash helper is not started" '^crash helper refused 2$' "$results/window.test.log"
as_app "cat files/wine/prefix/user.reg" > "$results/user.reg"
check "no window of tray icons over the game" '"ShowSystray"=dword:00000000' "$results/user.reg"
say "another resolution while the program runs"
# Half the screen and back to all of it, as the menu does it: the program is not started again.
resolution() { # setting, width and height
    on "am start -n $package/.play.GameActivity --es screen $1" >/dev/null
    # Only the last word counts: an earlier one of the same size would pass for it.
    for _ in $(seq 30); do
        [ "$(test_log | grep '^display ' | tail -1)" = "display $2" ] && break
        sleep 3
    done
    check "the running window is told of $2" "^display $2\$" <(test_log | grep '^display ' | tail -1)
}
resolution LOW "640 360"
resolution AUTO "1280 720"
test_log > "$results/resolution.test.log"
room window
below "Windows' libraries are on the disk once" "$(taken files/wine)" 60000
below "the runtime has no pages of zeros on the disk" "$(taken files/runtime)" 560000
for name in tabtip start cmd conhost; do
    if grep -q "$name\.exe" "$results/window.ps.txt"; then say "FAIL no $name beside the game"; failed=1; else say "PASS no $name beside the game"; fi
done

say "menu and switching away"
on input tap 640 15
sleep 2
on screencap -p /sdcard/shot.png && device pull /sdcard/shot.png "$results/menu.png" >/dev/null
on uiautomator dump /sdcard/menu.xml > /dev/null
on cat /sdcard/menu.xml > "$results/menu.xml"
# The middle of a row of the menu that is open, by its words.
row() {
    tr '>' '\n' < "$results/menu.xml" | sed -n "s/.*text=\"$1\".*bounds=\"\[\([0-9]*\),\([0-9]*\)\]\[\([0-9]*\),\([0-9]*\)\]\".*/\1 \2 \3 \4/p" | head -1 | awk '{ print int(($1 + $3) / 2), int(($2 + $4) / 2) }'
}
place=$(row Screenshot)
on input tap ${place:-640 15}
sleep 4
device logcat -d > "$results/screenshot.logcat.txt"
check "the menu saves the game's picture" 'Deviant *: screenshot saved' "$results/screenshot.logcat.txt"
on ls -l /sdcard/Pictures/Deviant
on input keyevent KEYCODE_HOME
sleep 4
on ps -A -o PID,STAT,NAME,ARGS > "$results/background.ps.txt"
on "am start -n $package/.play.GameActivity"
sleep 3
# A game that is come back to waits under the menu until the player leaves the menu.
on ps -A -o PID,STAT,NAME,ARGS > "$results/menu.ps.txt"
check "a game come back to waits in the menu" '^ *[0-9]+ T.*window\.exe' "$results/menu.ps.txt"
on input keyevent KEYCODE_BACK
sleep 3
# Above the on-screen R3, which also takes a finger that misses it by a little.
on input tap 900 230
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
sleep 25
on ps -A -o PID,STAT,NAME,ARGS > "$results/rested.ps.txt"
as_app "cat files/wine/wine.log" | grep 'gamedeck: put to rest' > "$results/rest.log"
head -5 "$results/rest.log"
check "a waiting game gives its memory up when Android runs short" 'put to rest [1-9]' "$results/rest.log"
check "it is stopped again after that" '^ *[0-9]+ T.*window\.exe' "$results/rested.ps.txt"
on "am start -n $package/.play.GameActivity"
sleep 3
on input keyevent KEYCODE_BACK
sleep 6
on input tap 700 300
sleep 3
collect returned
check "its memory is brought back when the player returns" 'Deviant *: [1-9][0-9]* MB came back' "$results/returned.logcat.txt"
check "and it goes on" '^left (69|70)[0-9] ' "$results/returned.test.log"

say "a download from Steam, by nobody in particular"
fetch() { # name, more for the start
    launch=$((launch + 1))
    device logcat -c
    on "am start -n $package/.FetchActivity --el launch $launch --ei app 1007 $2"
    for _ in $(seq 60); do
        sleep 3
        device logcat -d > "$results/$1.logcat.txt"
        grep -qE 'Deviant *: (not )?fetched' "$results/$1.logcat.txt" && break
        [ -n "$2" ] && ! on pidof $package >/dev/null && break
    done
    grep -A12 -E 'Deviant *: (not )?fetched' "$results/$1.logcat.txt" | head -20
}
over_net() { sed -n 's/.*Deviant *: fetched .* bytes, \([0-9]*\) over the net.*/\1/p' "$results/$1.logcat.txt"; }
sums() { as_app "cd files/games/1007 && find . -type f -exec md5sum {} +" 2>/dev/null | tr -d '\r' | sort -k2 > "$results/$1.sums.txt"; }
fetch fetch ""
check "files arrive whole" 'Deviant *: fetched [1-9]' "$results/fetch.logcat.txt"
as_app "ls -lR files/games/1007" | head -20
sums fetch
whole=$(over_net fetch)
fetch nothing ""
check "a download that is there already takes nothing from the net" 'bytes, 0 over the net' "$results/nothing.logcat.txt"
# A file that is broken and one that is gone.
damaged=$(as_app "cd files/games/1007 && find . -type f -size +16 | sort" | tr -d '\r' | head -2)
as_app "cd files/games/1007 && printf broken >> \"$(echo "$damaged" | sed -n 1p)\" && rm \"$(echo "$damaged" | sed -n 2p)\""
fetch repair ""
sums repair
if [ -s "$results/fetch.sums.txt" ] && cmp -s "$results/fetch.sums.txt" "$results/repair.sums.txt"; then say "PASS what is damaged is made whole"; else say "FAIL what is damaged is made whole"; failed=1; fi
below "that takes only what is missing from the net" "$(over_net repair)" "${whole:-0}"
# Cut off in the middle, as Android may do at any time.
as_app "rm -r files/games"
fetch cut "--ei stop 60"
fetch resumed ""
sums resumed
if [ -s "$results/fetch.sums.txt" ] && cmp -s "$results/fetch.sums.txt" "$results/resumed.sums.txt"; then say "PASS a download that was cut off is finished"; else say "FAIL a download that was cut off is finished"; failed=1; fi
below "it goes on from where it was" "$(over_net resumed)" $((${whole:-0} * 3 / 4))
as_app "rm -r files/games"

say "32-bit window"
start window32.exe ""
wait_for '^window' 180
sleep 8
collect window32
check "a 32-bit window appeared" '^window 1280 720 bits 32' "$results/window32.test.log"
check "a 32-bit program may use more than 2 GB" '^space [3-9][0-9]{3}$' "$results/window32.test.log"
# On a phone that had nothing of the app before.
without_others window window32

as_app "cat files/wine/prefix/system.reg" > "$results/system.reg"
# Windows forgets a font that was registered from another folder, and Steam's windows need this one.
check "Windows knows its own fonts" '^"Tahoma .TrueType."="tahoma\.ttf"' "$results/system.reg"

say "a game that holds more than it uses"
for saving in false true; do
    echo '{"program":null,"screen":"AUTO","frameLimit":"GAME","controls":"GAMEPAD","touch":"DIRECT","startSteam":false,"saveMemory":'$saving'}' > "$results/0.json"
    device push "$results/0.json" /data/local/tmp/0.json >/dev/null
    as_app "mkdir -p files/settings && cp /data/local/tmp/0.json files/settings/0.json && rm -f files/wine/prefix/drive_c/gamedeck-go.txt"
    # Ten times as fast as for a player.
    start memory.exe "GAMEDECK_KEEP_PACE=500"
    wait_for '^filled' 180
    sleep 45
    collect memory-$saving
    as_app 'for f in files/keep/state-*; do echo "$f $(cat $f)"; done' > "$results/memory-$saving.states.txt" 2>&1
    as_app "ls -la files/code" > "$results/memory-$saving.code.txt" 2>&1
    as_app "touch files/wine/prefix/drive_c/gamedeck-go.txt"
    wait_for '^wrong' 90
    test_log > "$results/memory-$saving.test.log"
    check "saving $saving: nothing of its memory is lost" '^wrong 0,' "$results/memory-$saving.test.log"
    say "saving $saving: $(together memory-$saving) KB, $(tail -1 "$results/memory-$saving.test.log")"
done
cat "$results/memory-true.states.txt"
# A piece at a time, or every look at all that a game uses would take a while now and then.
below "what it uses stays at hand, in milliseconds" "$(sed -n 's/.*longest look \([0-9]*\) ms.*/\1/p' "$results/memory-true.test.log")" 120
below "it takes less than half of what it took" "$(together memory-true)" $(($(together memory-false) / 2))

# As on a phone with little memory: large memory lies in a file from the start.
as_app "rm -f files/wine/prefix/drive_c/gamedeck-go.txt"
start memory.exe "GAMEDECK_KEEP_PACE=500;GAMEDECK_KEEP_WAY=file"
wait_for '^filled' 180
sleep 15
as_app 'for f in files/keep/state-*; do echo "$f $(cat $f)"; done' > "$results/memory-file.states.txt" 2>&1
as_app "touch files/wine/prefix/drive_c/gamedeck-go.txt"
wait_for '^wrong' 90
test_log > "$results/memory-file.test.log"
check "memory in a file: nothing of it is lost" '^wrong 0,' "$results/memory-file.test.log"
check "memory in a file: it does lie there" 'backed [1-9][0-9]{4}' "$results/memory-file.states.txt"
as_app "rm files/settings/0.json"

say "what times the drivers of a graphics chip"
place=$(on pm path $package | tr -d '\r' | sed -n 's/^package:\(.*\)\/base.apk$/\1/p')
as_app "/system/bin/linker64 $place/lib/arm64/libgamedeck_passes.so 256 144" > "$results/passes.txt" 2>&1
check "it is in the app, and tells the times or why there are none" '^frame [0-9.]+ ms|^failed: ' "$results/passes.txt"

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
# Frames cannot be checked here: Wine presents only on drivers that can hand Android a fence, as
# phones' drivers do and the software one does not.
check "a 3D game reaches the graphics driver" '^vulkan device ' "$results/vulkan.test.log"

say "what old games draw with"
for program in opengl opengl32bit directdraw directdraw32bit; do
    start "$program.exe" "WINEDEBUG=err+all,warn+d3d,warn+ddraw,+loaddll"
    wait_for ' done$|failed|no context|no picture format|no shaders' 300
    sleep 3
    collect $program
done
for program in opengl opengl32bit; do
    check "$program: fixed functions draw" '^opengl fixed picture right' "$results/$program.test.log"
    check "$program: a shader draws" '^opengl shader picture right' "$results/$program.test.log"
done
for program in directdraw directdraw32bit; do
    check "$program: Direct3D 7 and copies draw" '^directdraw picture right' "$results/$program.test.log"
    check "$program: a screen of 256 colours" '^directdraw palette screen right' "$results/$program.test.log"
done

say "videos as games play them"
for program in video video32; do
    start "$program.exe" "WINEDEBUG=err+all,warn+mfplat,+loaddll"
    wait_for '^video done' 180
    collect $program
    for clip in wmv1.wmv wmv2.wmv wmv9.wmv vc1.wmv h264.mp4; do
        check "$program: $clip plays" "^video $clip frames [1-9][0-9]" "$results/$program.test.log"
    done
done

say "Deviant's own Direct3D 11"
echo '{"program":null,"screen":"AUTO","frameLimit":"GAME","controls":"GAMEPAD","touch":"DIRECT","startSteam":false}' > "$results/0.json"
device push "$results/0.json" /data/local/tmp/0.json >/dev/null
as_app "mkdir -p files/settings && cp /data/local/tmp/0.json files/settings/0.json"
for program in direct3d direct3d32; do
    # Without the tests that show a picture, for the same reason as above.
    # Ours by name: a phone without Vulkan 1.3, as this system is, is given Wine's otherwise.
    start "$program.exe|-shown" 'GAMEDECK_TEST_FILE=C:\\gamedeck-test.log;WINEDLLOVERRIDES=d3d11,d3d10core,dxgi=n,b'
    wait_for '^[0-9]+ tests|^no device|the device is gone' 300
    collect $program
    # The container's driver is too old to draw with, and a phone's is not: what is drawn is checked
    # by the d3d workflow, on an ARM machine as well.
    check "$program: it is the one that is asked" 'gamedeck: (Direct3D on|.* is needed|.* lacks|the driver cannot)' "$results/$program.wine.log"
    check "$program: it draws, or says that it cannot" '^[0-9]+ tests, 0 failed|^no device: 887a0004' "$results/$program.test.log"
done
as_app "rm files/settings/0.json"

say "Deviant's own translator of instructions"
echo '{"program":null,"screen":"AUTO","frameLimit":"GAME","controls":"GAMEPAD","touch":"DIRECT","startSteam":false,"avx":true}' > "$results/0.json"
device push "$results/0.json" /data/local/tmp/0.json >/dev/null
as_app "cp /data/local/tmp/0.json files/settings/0.json"
for bits in 64 32; do
    # It also looks where the time goes, at once instead of after a minute.
    start "cpu$bits.exe" 'GAMEDECK_TEST_FILE=C:\\gamedeck-test.log;GAMEDECK_TEST_WATCH=1;GAMEDECK_TEST_STOPPED=1;WINEDEBUG=err+all,+loaddll'
    wait_for '^[0-9]+ failed' 180
    collect "cpu$bits"
    check "$bits bits: it is the one that is asked" "gamedeckcpu$bits" "$results/cpu$bits.wine.log"
    check "$bits bits: programs run right" '^0 failed' "$results/cpu$bits.test.log"
    check "$bits bits: they are told about AVX" '^ok +AVX' "$results/cpu$bits.test.log"
    [ $bits = 32 ] || check "a stopped thread shows its stack" '^ok +the stack of a stopped thread' "$results/cpu$bits.test.log"
    check "$bits bits: the report is told where the time goes" 'gamedeck: it was mostly at .*%' "$results/cpu$bits.wine.log"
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
say "a game that ends at once"
play_game() {
    launch=$((launch + 1))
    on am force-stop $package
    device logcat -c
    on "am start -n $package/.play.GameActivity --el launch $launch --ei app 999 --es variables 'WINEDEBUG=err+all,+loaddll'"
}
# It only computes, writes down what came out, and is gone before it has shown anything.
as_app "cp files/test/cpu64.exe files/games/999/bin/Game.exe"
# It also looks like one made with Unity.
as_app "mkdir -p files/games/999/bin/Game_Data && echo 2021.3.5f1 > files/games/999/bin/Game_Data/globalgamemanagers"
play_game
# The game takes the whole process of the app with it as it ends.
for _ in $(seq 40); do
    sleep 3
    on pidof $package:game >/dev/null || break
    device logcat -d | grep -q 'the desktop ended with' && sleep 3 && break
done
collect gives-up-1
as_app "cat files/last-command" > "$results/gives-up-1.command.txt"
check "our translator runs it" 'gamedeckcpu64' "$results/gives-up-1.wine.log"
as_app "cp files/test/window.exe files/games/999/bin/Game.exe && rm -f files/wine/prefix/drive_c/gamedeck-test.log"
play_game
wait_for '^window' 180
sleep 3
collect gave-up
as_app "cat files/last-command" > "$results/gave-up.command.txt"
# This system cannot draw Direct3D 12, so the game is also asked to draw with 11.
check "a game made with Unity is told how to do well on a phone" 'Game.exe -nolog -job-worker-count [234] -force-d3d11$' "$results/gives-up-1.command.txt"
check "it keeps its own log after a start that came to nothing" 'Game.exe -job-worker-count [234] -force-d3d11$' "$results/gave-up.command.txt"
check "its next start works" '^window 1280 720' "$results/gave-up.test.log"
as_app "rm -rf files/parts files/games/999/bin/Game_Data"

say "a Windows folder as earlier versions of the app left it"
on am force-stop $package
as_app "cd files/wine/prefix && echo older > .gamedeck &&
    cp drive_c/windows/system32/shell32.dll shell32 && rm drive_c/windows/system32/shell32.dll && mv shell32 drive_c/windows/system32/shell32.dll &&
    cp drive_c/windows/system32/notepad.exe drive_c/windows/system32/tabtip.exe"
as_app "cd files/wine/prefix/drive_c/windows && cat system32/ntdll.dll syswow64/user32.dll system32/c_1252.nls | md5sum" > "$results/before.txt"
start window.exe "WINEDEBUG=err+all,+loaddll"
sleep 20
wait_for '^window' 300
sleep 5
collect older
check "Windows is brought up to date" '^window 1280 720' "$results/older.test.log"
as_app "cd files/wine/prefix/drive_c/windows && ls -l system32/shell32.dll system32/drivers syswow64/shell32.dll" > "$results/links.txt"
if as_app "ls files/wine/prefix/drive_c/windows/system32/tabtip.exe" 2>/dev/null | grep -q tabtip; then say "FAIL the on-screen keyboard of Windows is gone"; failed=1; else say "PASS the on-screen keyboard of Windows is gone"; fi
check "its libraries are links now" 'system32/shell32.dll -> .*/lib/wine/aarch64-windows/shell32.dll' "$results/links.txt"
as_app "cd files/wine/prefix/drive_c/windows && cat system32/ntdll.dll syswow64/user32.dll system32/c_1252.nls | md5sum" > "$results/after.txt"
if cmp -s "$results/before.txt" "$results/after.txt"; then say "PASS the runtime itself is untouched"; else say "FAIL the runtime itself is untouched"; failed=1; fi
below "Windows' libraries are still there once" "$(taken files/wine)" 60000
room older

say "a Windows folder whose setup was cut off"
on am force-stop $package
# What is left then: a registry that has only begun, and the note that it is up to date.
as_app "cd files/wine/prefix && rm .gamedeck && head -5 system.reg > cut && mv cut system.reg"
start window.exe "WINEDEBUG=err+all,+loaddll"
sleep 20
wait_for '^window' 300
sleep 5
collect cut-off
check "it is set up anew" '^window 1280 720' "$results/cut-off.test.log"

say "the launch test, and a game in C# that our engine is to run"
on am force-stop $package
# The app would first ask about the game that was just closed so abruptly.
as_app "rm -f files/last-run"
# Made of our own test code and Mono's class library. Its player only names functions, and its code
# is never run: no game made with Unity can be had here.
as_app "mkdir -p files/games/999/bin/Game_Data/Managed files/games/999/bin/MonoBleedingEdge/EmbedRuntime && cp files/test/window.exe files/games/999/bin/Game.exe && touch files/games/999.done"
for file in "$programs"/csharp/*.dll; do
    name=$(basename "$file")
    case $name in
        mono-*) to=MonoBleedingEdge/EmbedRuntime ;;
        UnityPlayer.dll) to=. ;;
        *) to=Game_Data/Managed ;;
    esac
    device push "$file" /data/local/tmp/ >/dev/null
    as_app "cp /data/local/tmp/$name files/games/999/bin/$to/$name"
done
page() { on uiautomator dump /sdcard/page.xml >/dev/null 2>&1; on cat /sdcard/page.xml | tr '>' '\n' > "$results/page.xml"; }
middle() { # what a node of the page has in it: where to tap it
    grep -m 1 "$1" "$results/page.xml" | sed -n 's/.*bounds="\[\([0-9]*\),\([0-9]*\)\]\[\([0-9]*\),\([0-9]*\)\]".*/\1 \2 \3 \4/p' |
        awk '{ print int(($1 + $3) / 2), int(($2 + $4) / 2) }'
}
open_settings() {
    on am start -W -n $package/.DemoActivity >/dev/null
    for _ in $(seq 10); do
        sleep 3
        page
        at=$(middle '/tab_settings"')
        [ -n "$at" ] && break
    done
    on input tap ${at:-0 0}
    sleep 2
}
launch_test() {
    open_settings
    local fold unfolded=
    for _ in $(seq 20); do
        page
        at=$(middle 'text="Game launch test"')
        [ -n "$at" ] && break
        # It is folded under the diagnostic tools, at the end of the page.
        fold=$(middle 'text="Diagnostic tools"')
        if [ -n "$fold" ] && [ -z "${unfolded:-}" ]; then on input tap $fold; unfolded=1; sleep 1; continue; fi
        on input swipe 700 560 700 260 500
        sleep 1
    done
    on input tap ${at:-0 0}
}
report() { # what it says when the wait is over, seconds, name
    for _ in $(seq $(($2 / 3))); do
        page
        # The report is folded away until it is asked for.
        if ! grep -q '/windows_report"' "$results/page.xml"; then
            at=$(middle 'text="Show details"')
            if [ -n "$at" ]; then on input tap $at; sleep 1; page; else on input swipe 700 560 700 260 500; fi
        fi
        sed -n '/\/windows_report"/s/.* text="\([^"]*\)".*/\1/p' "$results/page.xml" | sed 's/&#10;/\n/g' > "$results/$3.txt"
        grep -qE "$1" "$results/$3.txt" && break
        sleep 3
    done
    on screencap -p /sdcard/shot.png && device pull /sdcard/shot.png "$results/$3.png" >/dev/null
    as_app "cat files/wine/wine.log" > "$results/$3.wine.log" 2>&1
    cat "$results/$3.txt"
}
# The variables that the programs with this in their command lines were started with.
variables() { as_app 'for p in $(pgrep -f "'"$1"'"); do tr "\0" "\n" < /proc/$p/environ; done' 2>/dev/null | tr -d '\r'; }
launch_test
report '^(Everything works|Failed)' 400 launch-test
check "the launch test comes to its end" '^Everything works' "$results/launch-test.txt"

# The game's start has its code translated first, which also tells that our engine can run it.
on am force-stop $package
as_app "rm -f files/last-run files/wine/prefix/drive_c/gamedeck-test.log"
launch=$((launch + 1))
on "am start -n $package/.play.GameActivity --el launch $launch --ei app 999"
wait_for '^window' 300
sleep 5
collect with-ours
check "the game starts" '^window 1280 720' "$results/with-ours.test.log"
as_app "cat files/csharp/999/verdict" | tr -d '\r' > "$results/with-ours.verdict.txt"
check "our engine can run the game" '^yes$' "$results/with-ours.verdict.txt"
check "the verdict tells what was done for that" '^[0-9]+ methods, [0-9]+ kept in [0-9]+ KB' "$results/with-ours.verdict.txt"
as_app "ls files/csharp/999" | tr -d '\r' > "$results/with-ours.kept.txt"
check "the translated code is kept" '^code$' "$results/with-ours.kept.txt"
variables "[.]exe|wineserve[r]" > "$results/with-ours.variables.txt"
check "Wine is to take our engine" '^WINEDLLPATH=.*/files/clr/[0-9a-f]{40}$' "$results/with-ours.variables.txt"
check "in place of the game's, which is never taken" '^WINEDLLOVERRIDES=winemenubuilder\.exe=d;gameoverlayrenderer,gameoverlayrenderer64=d;\*mono-2\.0-bdwgc=b;\*mono=b$' "$results/with-ours.variables.txt"
check "and where the code lies" '^CLR_STORE=Z:.*csharp.999$' "$results/with-ours.variables.txt"

say "a game put aside is closed from the library, and another starts"
on input keyevent KEYCODE_HOME
sleep 4
on am start -W -n $package/.DemoActivity >/dev/null
for _ in $(seq 10); do
    sleep 3
    page
    at=$(middle '/game_bar_quit"')
    [ -n "$at" ] && break
done
on input tap ${at:-0 0}
sleep 2
page
at=$(middle 'resource-id="android:id/button1"')
on input tap ${at:-0 0}
for _ in $(seq 30); do
    on pidof $package:game >/dev/null || break
    sleep 3
done
if on pidof $package:game >/dev/null; then say "FAIL the game is closed from the library"; failed=1; else say "PASS the game is closed from the library"; fi
as_app "mkdir -p files/games/998/bin && cp files/test/window.exe files/games/998/bin/Game.exe && touch files/games/998.done && rm -f files/wine/prefix/drive_c/gamedeck-test.log"
launch=$((launch + 1))
# The task began with the game that was started from here: without clearing it, Android only brings
# the library to the front and starts nothing.
on "am start --activity-clear-task -n $package/.play.GameActivity --el launch $launch --ei app 998"
wait_for '^window' 300
sleep 5
collect another
check "another game starts after that" '^window 1280 720' "$results/another.test.log"
on am force-stop $package
as_app "rm -rf files/games files/csharp files/clr files/saves-kept files/library.json"

fi

if [ "${ONLY:-}" = programs ]; then
    head -50 "$results"/*.test.log
    exit $failed
fi
say "Valve's Steam client installs and opens"
steam_logs="files/wine/prefix/drive_c/Program Files (x86)/Steam/logs"
part() { printf '%s' "$1" | base64 -w0 | tr '+/' '-_' | tr -d '='; }
claims='{"iss":"steam","sub":"76561197960287930","aud":["client","web","renew","derive"],"exp":2000000000,"nbf":1700000000,"iat":1700000000,"jti":"0001_00000001_00001","oat":1700000000,"rt_exp":2000000000,"per":1,"ip_subject":"1.1.1.1","ip_confirmer":"1.1.1.1"}'
fake_token="$(part '{"typ":"JWT","alg":"EdDSA"}').$(part "$claims").$(head -c 64 /dev/zero | base64 -w0 | tr '+/' '-_' | tr -d '=')"
watch_steam() { # name, extra variables
    on am force-stop $package
    as_app "rm -f \"$steam_logs/steamui_html.txt\" \"$steam_logs/steamui_login.txt\""
    device logcat -c
    launch=$((launch + 1))
    # A sign-in that Steam will refuse, to see that the client takes it up.
    on "am start -n $package/.play.GameActivity --el launch $launch --ez steam true --es variables '$2' --es signin gamedecktest:76561197960287930:$fake_token"
    # The client first downloads itself, which takes long under translation.
    steam_failed=0
    for _ in $(seq $((${STEAM_MINUTES:-9} * 12))); do
        sleep 5
        # That is all this waits for. A moment later its window is drawn as well.
        if as_app "cat \"$steam_logs/steamui_login.txt\"" 2>/dev/null | grep -q SetLoginState; then
            sleep 10
            break
        fi
        # A refusal is final: nothing more will happen.
        if device logcat -d | grep -q 'Deviant: failed' ||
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
held > "$results/steam.memory.txt"
room steam
check "Steam opens its window" 'CreateResponse' "$results/steam.html.txt"
check "Steam's browser comes up in it" 'BrowserReady' "$results/steam.html.txt"
below "its programs are not in memory whole" "$(together steam)" 2300000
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

check "our translator runs it" 'gamedeckcpu64' "$results/steam.wine.log"
say "Steam without the archives it has unpacked"
as_app "rm -f \"$steam_logs/bootstrap_log.txt\""
# Where most of the memory is free, as on this machine, programs keep theirs. Told how fast to go they do
# not ask how much is free: this is the pace on a phone that is running short.
watch_steam again "GAMEDECK_KEEP_PACE=5000"
as_app "cat \"$steam_logs/bootstrap_log.txt\"" > "$results/again.bootstrap_log.txt" 2>&1
check "it starts without them" 'BrowserReady' "$results/again.html.txt"
if grep -q 'Add pending download' "$results/again.bootstrap_log.txt"; then say "FAIL it does not download them again"; failed=1; else say "PASS it does not download them again"; fi
# What it does not use has to go by itself, at the pace of a player's phone.
sleep 150
held > "$results/later.memory.txt"
as_app 'for f in files/keep/state-*; do echo "$f $(cat $f)"; done' > "$results/later.states.txt" 2>&1
say "Steam holds $(together again) KB as it opens, $(together later) KB when left alone"
below "it takes less when it is left alone" "$(together later)" $(($(together again) * 3 / 4))
below "the code translated for it stays small" "$(taken files/shaders)" 320000
below "they are gone" "$(taken "\"files/wine/prefix/drive_c/Program Files (x86)/Steam/package\"")" 20000
room again
as_app "rm -f files/settings/0.json"

say "Play through a Steam that nobody has signed in to"
on am force-stop $package
as_app "rm -f files/settings/999.json files/wine/prefix/drive_c/gamedeck-test.log"
# Steam is started only for a game that carries its library.
as_app "mkdir -p files/games/999/bin && cp files/test/window.exe files/games/999/bin/Game.exe"
as_app "touch files/games/999/bin/steam_api64.dll"
device logcat -c
launch=$((launch + 1))
on "am start -n $package/.play.GameActivity --el launch $launch --ei app 999"
wait_for '^window' 600
sleep 5
collect game-steam
check "the game starts although Steam never signed in" '^window 1280 720' "$results/game-steam.test.log"
for name in tabtip start cmd conhost steamwebhelper; do
    if grep -q "$name\.exe" "$results/game-steam.ps.txt"; then say "FAIL no $name beside the game"; failed=1; else say "PASS no $name beside the game"; fi
done

say "Valve's client goes once no game has needed it for a week"
on am force-stop $package
as_app "mkdir -p \"$steam/userdata/1\" && touch \"$steam/userdata/1/save\""
start window.exe ""
wait_for '^window' 180
as_app "ls \"$steam\"" > "$results/steam-lately.txt"
check "it stays while a game may still need it" '^steam\.exe' "$results/steam-lately.txt"
on am force-stop $package
as_app "rm -rf files/games/999 && touch -t 202001010000 \"$steam/steam.exe\" && find \"$steam/logs\" -type f -exec touch -t 202001010000 {} +"
start window.exe ""
wait_for '^window' 180
for _ in $(seq 20); do
    as_app "ls files/wine/prefix/drive_c" | grep -q gamedeck-gone || break
    sleep 3
done
as_app "ls files/wine/prefix/drive_c \"$steam\"" | tr -d '\r' > "$results/steam-gone.txt"
if grep -qiE '^(steam\.exe|package|logs|gamedeck-gone)$' "$results/steam-gone.txt"; then say "FAIL its files are gone"; failed=1; else say "PASS its files are gone"; fi
as_app "ls \"$steam/userdata/1\"" > "$results/steam-kept.txt"
check "what it keeps for the player stays" '^save' "$results/steam-kept.txt"

head -50 "$results"/*.test.log
exit $failed
