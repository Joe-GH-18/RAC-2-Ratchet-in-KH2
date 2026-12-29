#!/usr/bin/env bash
# Ratchet in KH2: builds and starts the private KH2 copy, then RC2 beside it. Load a save in KH2; Ratchet takes over in the room.
# Arguments go to bridge/guest.py. Ctrl+C gives Sora back, KH2 keeps running.
set -euo pipefail
cd "$(dirname "$0")"
host="${KH2_HOST:-$PWD/build/host}"
if pgrep -f "$(basename "$host").game.KINGDOM HEARTS II" >/dev/null; then
    echo "KH2 from $host is still running. Close it first, so the new plugin can be put in place."
    exit 1
fi
plugin/build.sh "$host/ratchet.dll"
guest="${RC2_GUEST:-$PWD/build/guest}"
[ -f "$guest/build.ninja" ] || cmake -S guest -B "$guest" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DOPENRAC_SDK="${OPENRAC_SDK:-$HOME/Schreibtisch/Programming/OpenRac_SDK_1.42.3}" >/dev/null
cmake --build "$guest" >/dev/null
python3 plugin/stage.py
rm -f "$host/game/ratchet.bridge"
setsid plugin/run.sh &
echo "KH2 is starting. Load a save."
for _ in $(seq 240); do
    [ "$(stat -c %s "$host/game/ratchet.bridge" 2>/dev/null)" = 256 ] && break
    sleep .5
done
sleep 1
exec python3 bridge/guest.py "$@"
