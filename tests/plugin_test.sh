#!/usr/bin/env bash
# Test the plugin's code without KH2, in a temporary Wine prefix.
set -euo pipefail
cd "$(dirname "$0")/.."
cc=${MINGW_CC:-x86_64-w64-mingw32-gcc}
command -v "$cc" >/dev/null || cc=build/host/toolchain/usr/bin/x86_64-w64-mingw32-gcc-posix
proton="${PROTON_DIR:-${STEAM_ROOT:-$HOME/.local/share/Steam}/steamapps/common/Proton - Experimental}/files/bin"
tmp=$(mktemp -d)
export WINEPREFIX="$tmp/prefix" WINEDEBUG=-all WINEDLLOVERRIDES="mscoree,mshtml,winemenubuilder.exe=d"
trap '"$proton/wineserver" -k 2>/dev/null || true; rm -rf "$tmp"' EXIT
"$cc" -std=c11 -O2 -Wall -Wextra -Werror -static-libgcc tests/plugin_host.c plugin/overlay.c plugin/hits.c plugin/saves.c plugin/boss.c -o "$tmp/plugin_host.exe"
cd "$tmp"
export RATCHET_PICTURE=ratchet.picture
"$proton/wine" plugin_host.exe | tr -d '\r'
