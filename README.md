# Ratchet in Kingdom Hearts II

Ratchet from Ratchet & Clank 2 in Sora's place in Kingdom Hearts II Final Mix on PC, with his own moves, wrench and weapons.
Ratchet & Clank 2 runs beside KH2 on [OpenRAC](https://github.com/OpenRAC/OpenRAC) and takes one step for each of KH2's
frames; a plugin draws him into KH2's scene and turns his hits into KH2 hits. [Video](https://www.youtube.com/watch?v=lM4xF6EINIA)

| ![The Lingering Will fight, with RC2's HUD and weapons](docs/images/kh2-field.jpg) | ![Ratchet's helpers fire along](docs/images/kh2-hit.jpg) |
|---|---|
| The Lingering Will fight, with RC2's HUD and weapons | Ratchet's helpers fire along |

**This is source code of a work in progress. There is no installer and no ready download.** It has only run on the author's
Linux computer. No game data is in this repository: everything of both games is read from your own copies.

## What you need

- Linux with Steam and Proton Experimental, a 64-bit MinGW (`x86_64-w64-mingw32-gcc`), CMake, Ninja and Python 3
- **Kingdom Hearts HD 1.5+2.5 ReMIX on Steam**, Steam Global 1.0.0.10. Another build is refused
- **Ratchet & Clank 2, USA v1.01**, your own disc, extracted by OpenRAC into `build/rac2/data`
- **OpenRAC** with its launcher in `/usr/lib/OpenRAC Launcher` (else set `RC2_GAME`), and its mod SDK (`OPENRAC_SDK=/path/to/sdk`)
- **[OpenKH](https://github.com/OpenKH/OpenKh)**, its release zip as `build/host/openkh.zip`. `plugin/stage.py` checks for the exact file

## Running

```sh
OPENRAC_SDK=/path/to/sdk ./play.sh
```

It builds both parts, makes a private KH2 folder in `build/host` (your Steam install is not changed), starts KH2 and then RC2
beside it. Load a save. Ctrl+C gives Sora back. Set KH2 to **60 FPS**: at 120 the mod is missing on alternate frames.

## What is in here

- `plugin/`: the KH2 plugin (C), loaded by OpenKH's Panacea
- `guest/`: the OpenRAC mod that plays Ratchet. The files in `guest/data` were made by `tools/effects_glb.py`
- `bridge/`: `guest.py`, which runs RC2 in step with KH2, and the layouts both sides share
- `tools/`: room collision, lighting, sounds and the cursor, made from your own game files
- `tests/`: checks without KH2, and helpers for a second test copy

## Licence and credits

GPL-3.0-or-later, see `LICENSE`. `tools/kh2/egs_extract.py` is a port of OpenKH code under the Apache License 2.0; its licences are
beside it. Addresses and layouts were checked against KH2-Lua-Library, nmc-recomp and rac2-decomp.

Kingdom Hearts is a trademark of Disney and Square Enix, Ratchet & Clank of Sony Interactive Entertainment. This project is not
affiliated with them.
