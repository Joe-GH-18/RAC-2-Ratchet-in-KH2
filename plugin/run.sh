#!/usr/bin/env bash
set -euo pipefail
cd "${KH2_HOST:-$(dirname "$0")/../build/host}"
export STEAM_COMPAT_CLIENT_INSTALL_PATH="${STEAM_ROOT:-$HOME/.local/share/Steam}"
export STEAM_COMPAT_DATA_PATH="$PWD/compat"
export STEAM_COMPAT_INSTALL_PATH="$PWD/game"
export SteamAppId=2552430 SteamGameId=2552430 STEAM_COMPAT_APP_ID=2552430
# KH2_NO_PADS=1 (tests/second_kh2.sh): no pads or USB devices for this KH2. Wine's winebus hands every pad of the machine to the
# game, the user's too, while they play their own copy, and wineusb opens their USB devices; keys from xdotool still come
# through X.
export WINEDLLOVERRIDES="version=n,b${KH2_NO_PADS:+;winebus.sys=d;wineusb.sys=d}"
proton="${PROTON_DIR:-$STEAM_COMPAT_CLIENT_INSTALL_PATH/steamapps/common/Proton - Experimental}/proton"
cd game
exec "$proton" run "$PWD/KINGDOM HEARTS II FINAL MIX.exe" > ../proton.log 2>&1
