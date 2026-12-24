#!/bin/bash
# Takes a picture of every page of the app, upright and sideways, in several languages.
# Usage: screens.sh APK ANDROID_VERSION RESULTS_FOLDER
set -u
apk=$1 version=$2 results=$3
mkdir -p "$results"
package=app.gamedeck
failed=0

device() { timeout 60 adb -s localhost:5555 "$@"; }
on() { device shell "$@"; }
say() { echo "== $(date +%T) $*"; }

docker run -d --name android --privileged -p 5555:5555 "redroid/redroid:${version}.0.0_64only-latest" \
    androidboot.redroid_gpu_mode=guest androidboot.redroid_width=1080 androidboot.redroid_height=2340 androidboot.redroid_dpi=420 >/dev/null
for _ in $(seq 90); do
    adb connect localhost:5555 >/dev/null 2>&1
    [ "$(on getprop sys.boot_completed 2>/dev/null | tr -d '\r')" = 1 ] && break
    sleep 2
done
on svc power stayon true
on settings put secure immersive_mode_confirmations confirmed
device install -g "$apk" || exit 1

shot() { # name
    on screencap -p /data/local/tmp/shot.png && device pull /data/local/tmp/shot.png "$results/$1.png" >/dev/null
}
look() { on uiautomator dump /data/local/tmp/ui.xml >/dev/null 2>&1; on cat /data/local/tmp/ui.xml > "$results/ui.xml" 2>/dev/null; }
tap() { # what to look for in a node: a resource name, or words
    for _ in 1 2 3 4; do
        look
        at=$(python3 - "$1" "$results/ui.xml" <<'P'
import re, sys, xml.etree.ElementTree as tree
want = sys.argv[1]
try: nodes = list(tree.parse(sys.argv[2]).iter("node"))
except Exception: sys.exit()
for n in nodes:
    if n.get("resource-id", "").endswith("/" + want) or want in (n.get("text"), n.get("content-desc")):
        a, b, c, d = map(int, re.findall(r"-?\d+", n.get("bounds")))
        if c > a and d > b: print((a + c) // 2, (b + d) // 2); break
P
)
        [ -n "$at" ] && { on input tap $at; sleep 1.5; return 0; }
        sleep 1
    done
    say "FAIL nothing to tap: $1"
    failed=1
    return 1
}
screen() { on wm size "$1"; on wm density "$2"; sleep 2; }
speak() { # Android 13 and later can be told from outside
    [ "$version" -ge 13 ] && on cmd locale set-app-locales $package --user 0 --locales "$1"
}
demo() { on am force-stop $package; on am start -W -n $package/.DemoActivity "$@" >/dev/null; }

pages() { # prefix, name of the first game's launch settings
    demo; sleep "${PATIENCE:-6}"; shot "$1-library"
    on input swipe 500 900 500 300 200; sleep 1.5; shot "$1-scrolled"
    demo; sleep 3
    tap resume && shot "$1-game"
    tap "$2" && shot "$1-options"
    on input swipe 500 900 500 200 200; sleep 1; shot "$1-options-end"
    tap tab_settings && shot "$1-settings"
    on input swipe 500 900 500 200 200; sleep 1; shot "$1-settings-end"
}

say "signing in"
on am start -W -n $package/.SignInActivity >/dev/null; sleep 7; shot signin-upright
tap use_password && shot signin-password
screen 2340x1080 420; sleep 1; shot signin-password-sideways
on input keyevent KEYCODE_BACK
on am force-stop $package; on am start -W -n $package/.SignInActivity >/dev/null; sleep 5; shot signin-sideways

say "choosing a language in the app"
screen 1080x2340 420
demo; sleep 4
tap tab_settings && tap Language && shot language-list
tap "Deutsch" && sleep 2; shot language-chosen
look
if grep -q 'text="Einstellungen"' "$results/ui.xml"; then say "PASS the app speaks the chosen language"; else say "FAIL the app speaks the chosen language"; failed=1; fi
on input keyevent KEYCODE_HOME; on am force-stop $package
demo; sleep 4; look
if grep -q 'text="Bibliothek"' "$results/ui.xml"; then say "PASS it is remembered"; else say "FAIL it is remembered"; failed=1; fi
tap tab_settings && tap Sprache && tap English && sleep 2

say "every page"
pages upright-en "Launch settings"
screen 2340x1080 420; pages sideways-en "Launch settings"
if speak ru; then
    screen 720x1280 320; pages small-ru $'\u041d\u0430\u0441\u0442\u0440\u043e\u0439\u043a\u0438 \u0437\u0430\u043f\u0443\u0441\u043a\u0430'
    screen 1280x720 320; pages smallsideways-ru $'\u041d\u0430\u0441\u0442\u0440\u043e\u0439\u043a\u0438 \u0437\u0430\u043f\u0443\u0441\u043a\u0430'
    screen 1080x2340 420
    for l in uk de fr es pt-BR pl tr zh-CN ja ko; do
        speak $l; demo; sleep 3; tap tab_settings && shot "speaks-$l"
    done
    speak en
fi

say "a page of Steam, an empty library, a filter"
screen 1080x2340 420
demo; sleep 4; tap filter_phone && shot filter
tap sort && shot sort
demo --ez empty true; sleep 5; shot empty
tap tab_steam; sleep 3; shot steam

say "a game that starts, and one that cannot"
screen 2340x1080 420
on settings put global http_proxy 127.0.0.1:9
on am force-stop $package
on "am start -n $package/.play.GameActivity --el launch 1 --ei app 620 --es title 'Portal 2' --es art https://cdn.cloudflare.steamstatic.com/steam/apps/620/header.jpg" >/dev/null
sleep 6; shot game-failed

look
device logcat -d | grep -A25 -E 'FATAL EXCEPTION' > "$results/crash.txt"
if [ -s "$results/crash.txt" ]; then say "FAIL the app crashed"; head -40 "$results/crash.txt"; failed=1; else say "PASS nothing crashed"; fi

cd "$results" && rm -f ui.xml
montage() { command montage "$@" 2>/dev/null; }
montage signin-upright.png signin-password.png language-list.png language-chosen.png upright-en-*.png filter.png sort.png empty.png steam.png -tile 7x -geometry 420x+8+8 sheet-upright.jpg
montage signin-sideways.png signin-password-sideways.png sideways-en-*.png game-failed.png -tile 2x -geometry 1100x+8+8 sheet-sideways.jpg
[ -e small-ru-library.png ] && montage small-ru-*.png -tile 7x -geometry 420x+8+8 sheet-small.jpg
[ -e smallsideways-ru-library.png ] && montage smallsideways-ru-*.png -tile 2x -geometry 1100x+8+8 sheet-smallsideways.jpg
[ -e speaks-de.png ] && montage speaks-*.png -tile 5x -geometry 420x+8+8 sheet-languages.jpg
exit $failed
