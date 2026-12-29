// SPDX-License-Identifier: GPL-3.0-or-later
// Ratchet at his strongest: every weapon he owns at its last version, and all of his Nanotech.
//
// Weapons: an item's version is its row of the weapon table, a byte at g_item_slot_to_record + item (rac2-decomp
// D_00139568). rac2.weapon.level_up moves it to the next row and fills its ammo, and does nothing at the last; the
// challenge mode's Mega rows are only kept from the experience check, not from the step itself (SDK hooks-rac2). So
// each owned weapon is stepped until its row stays.
// Nanotech: his most health is recounted each tick (hero_update_collection_progress): 4, a step for each Nanotech level
// his experience (g_experience_points, D_001A7A0C, read >> 5) has passed in a table of up to 77, and one for each of the
// ten boosts (g_collection_progress_flags, D_001A7A28), into D_001A7A00. Both are set to all; the game then counts 80,
// which goes into his most health (hero +0x24D0), as the game does only as a level starts.
// His health still shows Sora's share of KH2's HP (foes.cpp health()), now out of his greatest most. How hard his raised
// weapons hit KH2's foes is foes.cpp's round_hp: by their rounds, not by RC2's damage.
#include <cstdint>
#include <string>

#include "guest.hpp"
#include "openrac/games/rac2.hpp"

namespace {

bool g_raised = false;  // raise() ran once: each owned weapon is at its last row and was filled as it got there
constexpr openrac::gaddr kItemRow = 0x00139568u;      // u8 per item: its row of the weapon table, its version
constexpr openrac::gaddr kItemOwned = 0x001A7AF8u;    // u8 per item
constexpr openrac::gaddr kExperience = 0x001A7A0Cu;   // i32, Nanotech experience
constexpr openrac::gaddr kBoosts = 0x001A7A28u;       // u8 x 10, the Nanotech boosts found
constexpr openrac::gaddr kCounted = 0x001A7A00u;      // i32, the most health the game counts from them (run: 80)
constexpr openrac::gaddr kMostHealth = 0x0018C2F0u;   // i32, hero +0x24D0: his most; not recounted within a level (run)
constexpr int kItems = 56, kBoostCount = 10, kMostSteps = 16;
constexpr std::int32_t kAllExperience = 0x40000000;   // >> 5 past the sum of every step
constexpr unsigned kEvery = 60;                       // ticks: weapons got later are raised within a second

void raise(openrac::Mod& mod) {
    auto m = mod.memory();
    if (m.read<std::int32_t>(mod.relocate(kExperience)) < kAllExperience)
        m.write<std::int32_t>(mod.relocate(kExperience), kAllExperience);
    for (int i = 0; i < kBoostCount; ++i)
        if (!m.read<std::uint8_t>(mod.relocate(kBoosts + i))) m.write<std::uint8_t>(mod.relocate(kBoosts + i), 1);
    const std::int32_t counted = m.read<std::int32_t>(mod.relocate(kCounted));
    if (counted > m.read<std::int32_t>(mod.relocate(kMostHealth)) && counted <= 1000)
        m.write<std::int32_t>(mod.relocate(kMostHealth), counted);
    static const auto level_up = mod.hook_entry<openrac::rac2::Weapon_LevelUp>();
    if (!level_up) return void(g_raised = true);
    static bool done[kItems];  // at its last row
    for (int item = 0; item < kItems; ++item) {
        if (!m.read<std::uint8_t>(mod.relocate(kItemOwned + item))) {
            done[item] = false;
            continue;
        }
        if (done[item]) continue;
        const int from = m.read<std::uint8_t>(mod.relocate(kItemRow + item));
        int row = from;
        for (int step = 0; step < kMostSteps; ++step) {
            level_up(item);
            const int now = m.read<std::uint8_t>(mod.relocate(kItemRow + item));
            if (now == row) break;
            row = now;
        }
        done[item] = true;
        if (row != from) mod.info("item " + std::to_string(item) + " raised from row " + std::to_string(from) + " to " + std::to_string(row));
    }
    g_raised = true;
}

}  // namespace

bool strongest_done() { return g_raised; }

void strongest(openrac::Mod& mod) {
    if (!mod.has_hook_entry()) mod.error("this OpenRAC has no hook_entry: weapons stay at their versions");
    mod.on_frame([&mod] {
        static unsigned tick;
        if (++tick % kEvery || !placed(mod) || mod.play_status().phase != OPENRAC_PLAY_PLAYING) return;
        raise(mod);
    });
}
