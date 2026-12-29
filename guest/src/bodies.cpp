// SPDX-License-Identifier: GPL-3.0-or-later
// KH2's foes as enemies of RC2: for each foe one moby of the level's own (kClass, an enemy), driven by the guest, hidden,
// standing where the foe stands. RC2's own code then does what it does to its enemies: shots strike it, the Bouncer's
// ball bursts on it into its small ones, the Plasma Coil's lightning and the turrets pick it out, rockets turn to it.
//
// What RC2 reads of a moby to aim at it and to hit it (rac2-decomp; run):
//   +0x24 its class, kind (+0x46) 5: an enemy. Kept as spawned.
//   +0x34 flags: 0x1000 in the list of targets, 0x4000 takes hits, 0x20 has target vars.
//   +0x68 its vars, whose first word points to its target vars: +0 its health, above 0 it lives; +0x10 the height aimed
//         at. A spawned moby has no target vars, and RC2 followed the null pointer into garbage (run: crash).
//   +0x98 its collision: here a capsule of our own, for every body the same.
//   +0xA8 its place in the ring of hits (0x1BF200, 64 of 0x40 bytes; CollMobysSphere 00277F48, CollLine 002761F8), which
//         they write without a call of post_hit's: an earlier try with mobys watched only that and saw no hit.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "bodies.hpp"

namespace {

constexpr int kClass = 2701;  // an enemy of Oozla's; others of its enemies crashed without vars of their own (run)
constexpr int kBodies = 16;
constexpr openrac::gaddr kHeroMoby = 0x0018C0B0u, kHits = 0x001BF200u, kHitSize = 0x40u, kMobySize = 0x100u;
constexpr int kHitCount = 64;
constexpr openrac::gaddr kCollisionSize = 0x40, kVarsSize = 0x80, kAims = 0x20;
constexpr std::uint16_t kLive = 0x1000 | 0x4000 | 0x20;
constexpr float kHealth = 1000.0f, kGun = 1.0f, kSlack = 4.0f;  // his gun over his feet; how far a body is stretched to it

struct Body {
    int slot = -1;
    openrac::gaddr at = 0, vars = 0, collision = 0;
    std::uint32_t foe = 0;
};
struct {
    Body list[kBodies];
    std::uint32_t loads = ~0u;
    int made = 0;
} b;

// One capsule, its axis up, as RC2 has a moby's (func_00277F48): bytes +4 of primitives from +0x10, each 0x20: +0 kind 3,
// +2 flags (1 seen by sight lines, 2 by shots, sign: the last), +4 its axis' length, +0x10 its lower middle and radius, all
// in 1/1024 units.
// Flag 1 is left out, so the bodies stop no one: with it Ratchet ran against them (run), and KH2 keeps its figures apart.
void write_collision(openrac::Memory m, openrac::gaddr at, float below, float above) {
    std::memset(m.pointer(at), 0, kCollisionSize);
    m.write<std::int32_t>(at + 4, 0x20);
    m.write<std::int8_t>(at + 0x10, 3);
    m.write<std::uint16_t>(at + 0x12, 0x8002);
    m.write<float>(at + 0x14, (kFoeHeight - 2 * kFoeRadius + 0.2f + below + above) * 1024.0f);
    m.write<float>(at + 0x28, (kFoeRadius - below) * 1024.0f);
    m.write<float>(at + 0x2C, kFoeRadius * 1024.0f);
}

// A body's moby, of the level's own kind. False: the level has no room for it.
bool spawn(openrac::Mod& mod, Body& x, const float at[3]) {
    auto m = mod.memory();
    const openrac::gaddr hero = m.read<std::uint32_t>(mod.relocate(kHeroMoby));
    const int own = hero ? mod.moby_slot_of(hero) : -1;
    if (own < 0) return false;
    openrac_moby pose{};
    pose.size = sizeof pose, pose.oclass = kClass, pose.scale = 1;
    std::memcpy(pose.position, at, sizeof pose.position);
    x.foe = 0;
    x.slot = mod.moby_spawn(kClass, pose);
    if (x.slot < 0) return false;
    x.at = hero + static_cast<openrac::gaddr>(x.slot - own) * kMobySize;
    m.write<std::uint32_t>(x.vars, x.vars + kAims);
    m.write<float>(x.vars + kAims + 0x10, kFoeHeight * 0.5f);
    m.write<std::uint8_t>(x.vars + kAims + 0x0A, static_cast<std::uint8_t>(kFoeRadius * 8));
    m.write<std::uint32_t>(x.at + 0x64, 0);  // no update: the port runs its class's own though the guest drives it (run)
    m.write<std::uint32_t>(x.at + 0x68, x.vars);
    mod.moby_hide(x.slot, true);
    return true;
}

// Whether a body's moby is still ours: the Sheepinator makes a sheep of it, in its own place in the moby table (run).
bool whole(openrac::Mod& mod, const Body& x) {
    auto m = mod.memory();
    return m.read<std::int16_t>(x.at + 0xAA) == kClass && m.read<std::uint8_t>(x.at + 0x20) < 0x80
        && m.read<std::uint32_t>(x.at + 0x68) == x.vars;
}

bool make(openrac::Mod& mod, const float at[3]) {
    const std::uint32_t loads = mod.play_status().loads;
    if (b.loads == loads) return b.made > 0;
    const openrac::gaddr block = spare(mod, kBodies * (kVarsSize + kCollisionSize));
    if (!block) return false;
    b = {};
    b.loads = loads;
    auto m = mod.memory();
    std::memset(m.pointer(block), 0, kBodies * (kVarsSize + kCollisionSize));
    for (int i = 0; i < kBodies; ++i) {
        b.list[i].vars = block + static_cast<openrac::gaddr>(i) * (kVarsSize + kCollisionSize);
        b.list[i].collision = b.list[i].vars + kVarsSize;
        b.made += spawn(mod, b.list[i], at);
    }
    if (b.made) mod.info("bodies for KH2's foes: " + std::to_string(b.made) + " of class " + std::to_string(kClass));
    else mod.error("no bodies for KH2's foes: Ratchet's weapons do not hit them");
    return b.made > 0;
}

void wake(openrac::Mod& mod, Body& x, bool on) {
    auto m = mod.memory();
    const auto flags = m.read<std::uint16_t>(x.at + 0x34);
    m.write<std::uint16_t>(x.at + 0x34, static_cast<std::uint16_t>(on ? flags | kLive : (flags & ~kLive) | 0x20));
    m.write<std::uint8_t>(x.at + 0x31, on ? 1 : 0);  // near: without it nothing picks it as a target (002AF580)
    m.write<std::uint32_t>(x.at + 0x98, on ? x.collision : 0);
    m.write<float>(x.vars + kAims, on ? kHealth : 0.0f);
    m.write<std::int8_t>(x.at + 0xA8, -1);
}

}  // namespace

void bodies_hits(openrac::Mod& mod, const std::function<void(const BodyHit&)>& struck) {
    if (b.loads != mod.play_status().loads) return;
    auto m = mod.memory();
    for (Body& x : b.list) {
        if (x.slot < 0) continue;
        if (!whole(mod, x)) {
            BodyHit h{};
            h.foe = x.foe, h.sheep = true;
            x.slot = -1, x.foe = 0;  // the game's now
            if (h.foe) struck(h);
            continue;
        }
        // The Zodiac strikes no one: it takes 20 a tick from a target of more than 100, and ends the others (class 3784's
        // update, L00_00408E58). Nothing else takes from the health here.
        if (x.foe && m.read<float>(x.vars + kAims) < kHealth) {
            BodyHit h{};
            h.foe = x.foe, h.zodiac = true;
            struck(h);
        }
        const int place = m.read<std::int8_t>(x.at + 0xA8);
        if (place < 0 || place >= kHitCount) continue;
        const openrac::gaddr hit = mod.relocate(kHits) + static_cast<openrac::gaddr>(place) * kHitSize;
        m.write<std::int8_t>(x.at + 0xA8, -1);
        if (m.read<std::uint32_t>(hit + 0x38) != x.at) continue;
        m.write<std::uint32_t>(hit + 0x38, 0);
        if (!x.foe) continue;
        BodyHit h{};
        h.foe = x.foe;
        for (int i = 0; i < 3; ++i) h.way[i] = m.read<float>(hit + 0x10 + 4 * i);
        h.by = m.read<std::uint32_t>(hit + 0x20);
        h.mask = m.read<std::uint32_t>(hit + 0x24);
        h.kind = m.read<std::uint16_t>(hit + 0x28);
        h.oclass = m.read<std::uint16_t>(hit + 0x2A);
        h.damage = m.read<float>(hit + 0x2C);
        struck(h);
    }
}

void bodies_place(openrac::Mod& mod, const std::vector<Foe>& foes, const float hero[3], std::uint32_t aimed, std::int32_t no_sheep) {
    if (!make(mod, hero)) return;
    for (Body& x : b.list)
        if (x.slot < 0 && spawn(mod, x, hero)) break;  // one lost to the Sheepinator, made anew
    const auto listed = [&](std::uint32_t id) { return std::any_of(foes.begin(), foes.end(), [id](const Foe& f) { return f.id == id; }); };
    for (Body& x : b.list)
        if (x.slot >= 0 && x.foe && !listed(x.foe)) x.foe = 0, wake(mod, x, false);
    for (const Foe& f : foes) {
        Body* own = nullptr;
        for (Body& x : b.list)
            if (x.slot >= 0 && x.foe == f.id) { own = &x; break; }
        if (!own)
            for (Body& x : b.list)
                if (x.slot >= 0 && !x.foe) { own = &x, x.foe = f.id, wake(mod, x, true); break; }
        if (!own) continue;
        // RC2's guns shoot level, and KH2 has foes in the air and on steps: the aimed one's body reaches up or down to the
        // gun, no farther than kSlack.
        const float gun = hero[2] + kGun - f.at[2];
        const bool stretch = f.id == aimed;
        write_collision(mod.memory(), own->collision, stretch ? std::clamp(kGun - gun, 0.0f, kSlack) : 0,
                        stretch ? std::clamp(gun + 0.3f - kFoeHeight, 0.0f, kSlack) : 0);
        openrac_moby pose{};
        pose.size = sizeof pose, pose.slot = own->slot, pose.oclass = kClass;
        std::memcpy(pose.position, f.at, sizeof pose.position);
        mod.moby_pose(own->slot, pose);
        mod.memory().write<std::uint8_t>(own->at + 0x31, 1);  // near, cleared by moby_hide: else no target (002AF580)
        // The Sheepinator passes over a target of 3 here, but so does Ratchet's own aim: only while he holds it.
        mod.memory().write<std::uint8_t>(own->vars + kAims + 0x0E, no_sheep > 0 && f.max_hp >= no_sheep ? 3 : 0);
        mod.memory().write<float>(own->vars + kAims, kHealth);  // the game takes health it must not run out of
    }
}

openrac::gaddr body_of(std::uint32_t foe) {
    for (const Body& x : b.list)
        if (foe && x.slot >= 0 && x.foe == foe) return x.at;
    return 0;
}

void bodies_rest(openrac::Mod& mod) {
    if (b.loads != mod.play_status().loads) return;
    for (Body& x : b.list)
        if (x.slot >= 0 && x.foe) {
            if (whole(mod, x)) wake(mod, x, false), x.foe = 0;
            else x.slot = -1, x.foe = 0;
        }
}
