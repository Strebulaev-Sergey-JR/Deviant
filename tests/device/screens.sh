#!/bin/bash
# Takes a picture of every page of the app, upright and sideways, in several languages.
# Usage: screens.sh APK ANDROID_VERSION RESULTS_FOLDER PART, where a part is one of the functions at the end.
set -u
apk=$1 version=$2 results=$3 part=$4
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

pages() { # prefix
    demo; sleep "${PATIENCE:-6}"; shot "$1-library"
    on input swipe 500 900 500 300 200; sleep 1.5; shot "$1-scrolled"
    demo; sleep 3
    tap resume && shot "$1-game"
    # The first row of a game that is on the phone: its launch settings.
    tap row_name && shot "$1-options"
    on input swipe 500 900 500 200 200; sleep 1; shot "$1-options-end"
    tap tab_settings && shot "$1-settings"
    on input swipe 500 900 500 200 200; sleep 1; shot "$1-settings-end"
    tap tab_steam && sleep 12 && shot "$1-steam"
    tap steam_tab_chat && shot "$1-chat" && tap Alex && shot "$1-talk"
}

# Words that must be on the screen for a step to count as done.
expect() {
    look
    if grep -q "$1" "$results/ui.xml"; then say "PASS $2"; else say "FAIL $2"; failed=1; fi
}

steam() {
    demo; sleep 4; tap tab_steam; sleep 15; shot f-store
    expect 'id/item_name' "the store's shelves are filled"
    on input swipe 500 1800 500 500 300; sleep 3; shot f-store-scrolled
    tap steam_search && sleep 2 && on input text portal && sleep 10 && shot f-search
    expect 'Portal 2' "the search finds a game"
    tap "Portal 2" && sleep 15 && shot f-game
    expect 'id/product_buy' "a game's page opens"
    on input swipe 500 1800 500 500 300; sleep 3; shot f-game-scrolled
    on input swipe 500 1800 500 200 200; sleep 3; shot f-game-end
    tap steam_back && sleep 2 && shot f-back
    tap steam_tab_wishlist && sleep 10 && shot f-wishlist
    tap steam_tab_community && sleep 30 && shot f-community
    on input swipe 500 1800 500 500 300; sleep 5; shot f-community-scrolled
    tap steam_cart && sleep 30 && shot f-cart
    tap steam_back && sleep 2
    tap steam_more && shot f-more
    expect 'id/steam_back' "everything else of Steam has its screen"
    on input swipe 500 1800 500 300 300; sleep 2; shot f-more-scrolled
    on input keyevent KEYCODE_BACK; sleep 1
    tap steam_tab_chat && sleep 2 && shot f-chat
    tap Alex && sleep 2 && shot f-talk
    tap talk_line && sleep 2 && on input text hello && sleep 1 && shot f-typing
    tap talk_send && sleep 2 && shot f-sent
    expect 'text="hello"' "what was typed is in the conversation"
    expect 'id/steam_call' "a conversation can be called from"
    tap steam_call && sleep 30 && shot f-call
}

language() {
    say "signing in"
    on am start -W -n $package/.SignInActivity >/dev/null; sleep 6; shot a-signin
    tap use_password && shot b-password
    screen 2340x1080 420; shot x-password-sideways
    on am force-stop $package; on am start -W -n $package/.SignInActivity >/dev/null; sleep 5; shot x-signin-sideways

    say "choosing a language in the app"
    screen 1080x2340 420
    demo; sleep 4
    tap tab_settings && tap Language && shot c-languages
    tap "Deutsch" && sleep 2; shot d-chosen
    look
    if grep -q 'text="Einstellungen"' "$results/ui.xml"; then say "PASS the app speaks the chosen language"; else say "FAIL the app speaks the chosen language"; failed=1; fi
    demo; sleep 4; look
    if grep -q 'text="Bibliothek"' "$results/ui.xml"; then say "PASS it is remembered"; else say "FAIL it is remembered"; failed=1; fi
    screen 2340x1080 420; pages x-de
}

upright() {
    pages a
    demo; sleep 4; tap filter && shot b-filter && tap "Downloaded  2"
    tap sort && shot b-sort
    demo; sleep 4; tap tab_settings && tap Theme && shot d-themes && tap "Plum" && sleep 3 && shot d-plum
    # Leaving the app puts the icon of the theme on the home screen.
    on input keyevent KEYCODE_HOME; sleep 5
    icon=$(on cmd package resolve-activity --brief -a android.intent.action.MAIN -c android.intent.category.LAUNCHER $package | tail -1 | tr -d '\r')
    case $icon in *icon.ThemePlum) say "PASS the icon follows the theme" ;; *) say "FAIL the icon follows the theme: $icon"; failed=1 ;; esac
    on am start -W -n "$icon" >/dev/null; sleep 5; shot d-plum-icon
    if on dumpsys activity activities | grep -q "ResumedActivity.*$package/"; then say "PASS the app opens from that icon"; else say "FAIL the app opens from that icon"; failed=1; fi
    on input keyevent KEYCODE_HOME; sleep 2; on input swipe 540 1800 540 300 300; sleep 3; shot d-plum-home
    demo; sleep 4; shot d-plum-library; tap resume && tap row_name && tap "Settings preset" && shot d-presets
    demo; sleep 4; tap resume && tap Favorite && shot d-favorite-page && tap game_back && shot d-favorite
    demo --es web https://store.steampowered.com/app/620/; sleep 25; shot e-steam-page
    on input swipe 500 1800 500 400 300; sleep 3; shot e-steam-page-scrolled
    demo --ez empty true; sleep 5; shot c-empty
    steam
}

sideways() {
    screen 2340x1080 420; pages x
    say "a game that cannot start"
    # Nothing of this one is on the phone, so there is no program to run.
    on "am start -n $package/.play.GameActivity --el launch 1 --ei app 70 --es title Half-Life --es art https://cdn.cloudflare.steamstatic.com/steam/apps/70/capsule_616x353.jpg" >/dev/null
    sleep 4; shot x-starting
    for _ in $(seq 24); do
        look; grep -q failed_why "$results/ui.xml" && break
        sleep 2
    done
    if grep -q failed_why "$results/ui.xml"; then say "PASS it says why"; else say "FAIL it says why"; failed=1; fi
    shot x-failed
    tap failed_details && shot x-failed-log
}

small() {
    speak ru
    screen 720x1280 320; pages a
    screen 1280x720 320; pages x
}

languages() {
    for l in ru uk de fr es pt-BR pl tr zh-CN ja ko; do
        speak $l; demo; sleep 3; tap resume && shot "$l-a"; tap row_name && shot "$l-b"; tap tab_settings && shot "$l-c"
        tap tab_steam && sleep 8 && shot "$l-d"
    done
}

$part

look
device logcat -d | grep -A25 -E 'FATAL EXCEPTION' > "$results/crash.txt"
if [ -s "$results/crash.txt" ]; then say "FAIL the app crashed"; head -40 "$results/crash.txt"; failed=1; else say "PASS nothing crashed"; fi

cd "$results" && rm -f ui.xml
# All of them on one sheet each way, to be looked at together.
ls x-*.png >/dev/null 2>&1 && montage x-*.png -tile 2x -geometry 1000x+8+8 sheet-sideways.jpg
upright=$(ls | grep 'png$' | grep -v '^x-')
[ -n "$upright" ] && montage $upright -tile 6x -geometry 420x+8+8 sheet-upright.jpg
exit $failed
