// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <vector>
#include "openrac/mod.hpp"
#define _Static_assert static_assert
#include "../../bridge/protocol.h"
#include "../../bridge/picture.h"

bool placed(const openrac::Mod& mod);  // the KH2 room is in place in the level being played
// mod.cpp: `bytes` (up to 4 KB, 16-aligned) of game memory no one else uses while the room is in place, 0 none
openrac::gaddr spare(const openrac::Mod& mod, std::size_t bytes);
void leave_room();  // discard targets and attacks from the previous KH2 room
void picture(openrac::Mod& mod, volatile Bridge* link, const char* path);
void foes(openrac::Mod& mod, PictureHead* head, volatile Bridge* link);  // foes.cpp: Ratchet's aim at and hits on KH2's foes
void strongest(openrac::Mod& mod);  // upgrades.cpp: every weapon at its last version, all Nanotech
bool strongest_done();  // upgrades.cpp: they were raised once (raising fills a weapon's rounds)
void voices(openrac::Mod& mod);  // voices.cpp: gameplay reactions from the local RC2 bank
void hud(openrac::Mod& mod);  // hud.cpp: health and ammunition always on the screen
