// SPDX-License-Identifier: GPL-3.0-or-later
// OpenRAC mixes the clips staged by tools/quiet_pack.py on the same output as the game.
// No second playback device. RC2 itself handles the wrench and Hyper-Strike grunts.
#include "guest.hpp"
#include <array>
#include <string>

namespace {
struct Reactions {
    std::array<int, 4> hurt;
    unsigned hurts = 0;
    int previous = -1;
    std::uint32_t voice = 0;
    bool loaded = false, failed = false;

    template<class Clips>
    bool load(const openrac::Mod& mod, int bank_sound, Clips& clips) {
        for (unsigned i = 0; i < clips.size(); ++i) {
            clips[i] = mod.sound_load("voices/" + std::to_string(bank_sound) + "-" + std::to_string(i) + ".wav");
            if (clips[i] < 0) return false;
        }
        return true;
    }

    void frame(const openrac::Mod& mod) {
        if (failed || !placed(mod) || mod.play_status().phase != OPENRAC_PLAY_PLAYING) return;
        if (!loaded) {
            loaded = load(mod, 34, hurt);
            if (!loaded) {
                failed = true;
                return mod.warn("Ratchet voice clips unavailable, keeping native sounds only");
            }
            mod.info("Ratchet: 4 voice clips ready");
        }
        openrac_pose p{};
        if (!mod.hero_pose(p)) return;
        if (p.state == previous) return;
        previous = p.state;

        // Only state entries count. Shielded hits never enter 140. KH2's hits
        // normally take zero HP in RC2, so the game omits the pain reaction.
        // Jumps get no voice: RC2's own jump sound effects are all they have.
        if (p.state != 140) return;
        if (voice) mod.sound_stop(voice);
        voice = mod.sound_play(hurt[hurts++ % hurt.size()], .75f);
    }
};
}

void voices(openrac::Mod& mod) {
    mod.on_frame([&mod, reactions = Reactions{}]() mutable { reactions.frame(mod); });
}
