#!/usr/bin/env bash
# Draw a test picture with the plugin's overlay on the real graphics card, in its own Proton prefix. No KH2, no window.
set -euo pipefail
cd "$(dirname "$0")/.."
cc=${MINGW_CC:-x86_64-w64-mingw32-gcc}
command -v "$cc" >/dev/null || cc=build/host/toolchain/usr/bin/x86_64-w64-mingw32-gcc-posix
steam="${STEAM_ROOT:-$HOME/.local/share/Steam}"
proton="${PROTON_DIR:-$steam/steamapps/common/Proton - Experimental}"
tmp=$(mktemp -d)
export STEAM_COMPAT_CLIENT_INSTALL_PATH="$steam" STEAM_COMPAT_DATA_PATH="$tmp/compat" SteamAppId=0 SteamGameId=0
trap 'WINEPREFIX="$tmp/compat/pfx" "$proton/files/bin/wineserver" -k 2>/dev/null || true; rm -rf "$tmp"' EXIT
mkdir "$tmp/compat"
"$cc" -std=c11 -O2 -Wall -Wextra -Werror -static-libgcc tests/overlay_host.c -o "$tmp/overlay_host.exe" -ld3d12
cd "$tmp"
code=0
timeout 90 "$proton/proton" run ./overlay_host.exe out.txt 2>err.txt || code=$?
tr -d '\r' < out.txt || tail -5 err.txt
exit $code
