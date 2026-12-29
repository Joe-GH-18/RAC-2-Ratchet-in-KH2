#!/usr/bin/env bash
# A second KH2 with our plugin on a virtual display, beside (or instead of) the user's own: own folder, own prefix,
# own picture file. Builds and stages the plugin, starts Xvfb and KH2, and prints what to export for bridge/guest.py.
#   tests/second_kh2.sh            start
#   tests/second_kh2.sh stop       end KH2 and Xvfb of this copy only
#   tests/second_kh2.sh shot FILE  a screenshot of the virtual display
#   tests/second_kh2.sh hold K S [FILE]  hold key K for S seconds, then a screenshot into FILE
#   tests/second_kh2.sh keys K...  xdotool keys into KH2 (the first is often lost, so send a harmless one first, e.g. Scroll_Lock; Shift is a game key. Return confirms, BackSpace goes back)
set -euo pipefail
cd "$(dirname "$0")/.."
export KH2_HOST="${KH2_HOST:-$PWD/build/host-dev}"
export DISPLAY="${SECOND_DISPLAY:-:77}"
export RATCHET_PICTURE='Z:\dev\shm\ratchet-dev.picture' KH2_PICTURE=/dev/shm/ratchet-dev.picture
xvfb="$PWD/build/xvfb"

window() { xdotool search --name "^KINGDOM HEARTS" | tail -1; }

case "${1:-start}" in
stop)
    pkill -f "$(basename "$KH2_HOST").game.KINGDOM HEARTS II" || true
    [ -f "$xvfb/pid" ] && kill "$(cat "$xvfb/pid")" 2>/dev/null || true
    # Wine's services of this copy's prefix stay behind otherwise (seen: hours after).
    WINEPREFIX="$KH2_HOST/compat/pfx" "${STEAM_ROOT:-$HOME/.local/share/Steam}/steamapps/common/Proton - Experimental/files/bin/wineserver" -k 2>/dev/null || true
    exit 0 ;;
shot)
    import -window root "${2:?file}"
    exit 0 ;;
keys)
    shift
    w=$(window)
    xdotool windowfocus --sync "$w" 2>/dev/null || xdotool windowfocus "$w"
    for k in "$@"; do xdotool key --delay 80 "$k"; sleep .4; done
    exit 0 ;;
hold)
    w=$(window)
    xdotool windowfocus "$w"; xdotool key Scroll_Lock; sleep .2
    xdotool keydown "$2"; sleep "$3"; xdotool keyup "$2"
    [ -z "${4:-}" ] || import -window root "$4"
    exit 0 ;;
esac

if pgrep -f "$(basename "$KH2_HOST").game.KINGDOM HEARTS II" >/dev/null; then
    echo "KH2 from $KH2_HOST is already running"; exit 1
fi
if ! xdpyinfo -display "$DISPLAY" >/dev/null 2>&1; then
    "$xvfb/usr/bin/Xvfb" "$DISPLAY" -screen 0 "${KH2_TEST_SCREEN:-1920x1080}x24" >"$xvfb/log" 2>&1 &
    echo $! >"$xvfb/pid"
    sleep 1
fi
plugin/build.sh "$KH2_HOST/ratchet.dll"
python3 plugin/stage.py
rm -f "$KH2_HOST/game/ratchet.bridge"
KH2_NO_PADS=1 setsid plugin/run.sh >"$KH2_HOST/run.log" 2>&1 &  # never the user's controller
echo $! >"$KH2_HOST/pid"
echo "KH2 starts on $DISPLAY. For the guest:"
echo "  KH2_HOST=$KH2_HOST KH2_PICTURE=$KH2_PICTURE RC2_WORK=$PWD/build/rac2-dev RC2_GUEST=$PWD/build/guest-dev python3 bridge/guest.py"
