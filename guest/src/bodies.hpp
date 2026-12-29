// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <functional>
#include <vector>
#include "guest.hpp"

// A foe's body, RC2 units: a standing capsule over its feet. KH2's figures differ; this is a Shadow's to a Soldier's.
constexpr float kFoeRadius = 0.9f, kFoeHeight = 1.8f;
struct Foe {
    std::uint32_t id;
    float at[3];          // feet, RC2 units
    std::int32_t max_hp;  // KH2's
};
// A hit RC2's own code gave a foe's body this tick.
struct BodyHit {
    std::uint32_t foe, mask;
    openrac::gaddr by;         // the moby that struck: a shot, the wrench, a gun
    int kind, oclass;          // of the hit, and the striker's class
    float damage, way[3];      // RC2's damage, the way it pushes
    // No hit, nothing else set but foe: the Sheepinator turned the body into a sheep; the Zodiac's lightning reached it.
    bool sheep = false, zodiac = false;
};
void bodies_place(openrac::Mod& mod, const std::vector<Foe>& foes, const float hero[3], std::uint32_t aimed, std::int32_t no_sheep);
                                                       // each tick, after bodies_hits; the aimed foe's body reaches
                                                       // to the height of Ratchet's gun; foes of `no_sheep` HP or more
                                                       // (0: all are fair game) are kept out of the Sheepinator's aim
void bodies_hits(openrac::Mod& mod, const std::function<void(const BodyHit&)>& struck);
openrac::gaddr body_of(std::uint32_t foe);             // its moby, 0 none
void bodies_rest(openrac::Mod& mod);                   // no foes: every body out of the game's sight
