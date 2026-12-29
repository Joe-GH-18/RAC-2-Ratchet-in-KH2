#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build/host
cc=${MINGW_CC:-x86_64-w64-mingw32-gcc}
if ! command -v "$cc" >/dev/null; then
    cc=build/host/toolchain/usr/bin/x86_64-w64-mingw32-gcc-posix
fi
"$cc" -std=c11 -O2 -Wall -Wextra -Werror -shared -static-libgcc plugin/probe.c plugin/overlay.c plugin/hits.c plugin/saves.c plugin/boss.c -o "${1:-build/host/ratchet.dll}"
