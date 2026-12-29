// SPDX-License-Identifier: GPL-3.0-or-later
// RC2's health and ammunition stay on the screen. RC2 shows its health for some seconds after a change and then slides
// it out. Every tick this does what the game's own two "show it" calls do (rac2-decomp menu_set_flag_restart_fades,
// menu_set_screen_value_restart_fades; the SDK cannot call them): their fields, all plain writes.
#include "guest.hpp"

namespace {

constexpr openrac::gaddr kResident = 0x001A8CFCu;  // g_resident_data_base: the HUD's memory, 0 before it is loaded
constexpr openrac::gaddr kStatus = 0x376C8, kMeter = 0x37EB0;  // in it: the ammunition and bolts, the health
constexpr openrac::gaddr kSelected = 0x0018B068u;  // g_hero_state +0x1248: the item in his hand
constexpr openrac::gaddr kRow = 0x00139568u, kItems = 0x00239BA0u, kItemSize = 0xE0;  // upgrades.cpp; +0x3C its icon
constexpr std::int32_t kShown = 120;  // ticks the panels stay from now on, renewed every tick

}  // namespace

void hud(openrac::Mod& mod) {
    mod.on_frame([&mod] {
        if (!placed(mod) || mod.play_status().phase != OPENRAC_PLAY_PLAYING) return;
        auto m = mod.memory();
        const auto base = m.read<openrac::gaddr>(mod.relocate(kResident));
        if (base < 0x00100000u || base > 0x02000000u - 0x40000u) return;
        const auto get = [&](openrac::gaddr a) { return m.read<std::int32_t>(a); };
        const auto put = [&](openrac::gaddr a, std::int32_t v) { m.write<std::int32_t>(a, v); };
        const auto direction = [&](openrac::gaddr fade) {  // fade_start_direction(fade, 1)
            put(fade + 0x1C, 1);
            if (!get(fade + 0x28)) m.write<float>(fade + 0x18, 0.0f), put(fade + 0x28, 1);
        };
        const auto forward = [&](openrac::gaddr fade) {  // fade_start_forward(fade, 0)
            m.write<float>(fade + 0x10, 0.0f), put(fade + 0x14, 1), put(fade + 0x1C, 1);
        };

        const auto meter = base + kMeter;
        if (get(meter + 0x3F4) < kShown) put(meter + 0x3F4, kShown);
        if (get(meter + 0x400)) {
            put(meter + 0x400, 0), put(meter + 0x0C, 1);
            for (const openrac::gaddr fade : {0x1D4, 0x25C, 0x2E4, 0x36C}) direction(meter + fade);
        }

        const auto item = m.read<std::int32_t>(mod.relocate(kSelected));
        if (item <= 0 || item >= 56) return;
        const auto status = base + kStatus;
        if (get(status + 0x1564) < kShown) put(status + 0x1564, kShown);
        if (get(status + 0x1568)) {
            put(status + 0x1568, 0);
            for (const openrac::gaddr fade : {0xF1C, 0xFB0, 0x1044, 0x1160}) forward(status + fade);
            direction(status + 0x10D8);
        }
    });
}
