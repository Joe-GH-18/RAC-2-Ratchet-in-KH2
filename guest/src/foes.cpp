// SPDX-License-Identifier: GPL-3.0-or-later
// Ratchet's hits on KH2's foes (bridge/picture.h). The plugin lists the foes each KH2 frame; each has an enemy's body in RC2
// (bodies.cpp), so RC2's own weapons find, strike and burst on them. What strikes a body is told here to the plugin in the
// head's ring, in KH2's HP, and the plugin gives it to the KH2 figure through KH2's own hit function.
//
// While the fire button is held with a weapon in hand, Ratchet is turned to the foe he aims at (aim()), so the gun's shots
// fly at it whichever way he runs.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "bodies.hpp"

namespace {

// A foe's body, RC2 units: a standing capsule over its feet. KH2's figures differ; this is a Shadow's to a Soldier's.
constexpr float kRadius = 0.9f, kHeight = 1.8f;
constexpr int kWrench = 10, kSheepinator = 16, kZodiac = 43, kWalloper = 53;  // items
constexpr int kWrenchClass = 71, kWalloperClass = 180;  // their mobys (rac2-decomp UpdateMoby_71, L00_0038BF18; run)
constexpr int kItems = 56;
constexpr openrac::gaddr kAmmo = 0x00139688u;  // i32 per item: its rounds (mod.cpp)
// How hard Ratchet hits KH2's foes, in KH2's HP (the plugin gives it as it is): every weapon takes about half of its
// rounds to defeat Roxas (3168 HP in 12:15, live), the wrench kWrenchSwings swings. So a weapon of many rounds hits
// lightly and one of few hard, the same for every foe: a Heartless of 230 HP takes about 8 of the Lancer's 400.
constexpr float kDamageReduction = 8.0f;
constexpr float kReferenceHp = 3168.0f, kShareOfRounds = 0.5f, kWrenchSwings = 40.0f;
constexpr std::uint32_t kFire = 0x2000;  // Circle, RC2's fire, in the request's buttons
// The hero's yaw, radians: hero (0x189E20) +0x98 and +0x778. Both written turn him and his aim from the next tick (run).
constexpr openrac::gaddr kHeroYaw[] = {0x00189EB8u, 0x0018A598u};
constexpr float kAimRange = 25.0f;    // the farthest foe he turns to
constexpr float kAimCone = 0.34f;     // cosine of the widest angle off where he and the camera look that he turns by
// Ratchet's health and its most, ints: hero +0x24CC and +0x24D0 (SDK hooks-rac2: Hero_TakeDamage; run). OpenRAC 1.2.0
// refuses hero_hurt in RC2 (run: -1), so it is written here.
constexpr openrac::gaddr kHealth = 0x0018C2ECu, kMostHealth = 0x0018C2F0u, kHeroPosition = 0x00189EA0u;


// What a foe's body took and is not told yet, and the last blow of the wrench or the Walloper it took.
struct Struck {
    float hp = 0, rounds = 0, way[2] = {};
    const char* what = "a shot";
    bool heavy = false;
    std::uint32_t told = 0, blow_tick = 0;
    int blow = 0;
};

struct Rocket {
    std::uint32_t target, tick;
    std::array<float, 3> at;
};

struct Fight {
    std::map<int, Rocket> rockets;
    openrac::Mod* mod = nullptr;
    PictureHead* head = nullptr;
    volatile Bridge* link = nullptr;
    std::uint32_t aimed = 0;  // the foe he is turned to, 0 none
    std::vector<Foe> foes;
    std::array<float, 3> hero = {};  // where he stands
    std::uint32_t tick = 0, frame_seen = 0, quiet = 0, seed = 0x2545F491u;
    bool shield = false, hurts_known = false;
    unsigned hits = 0, logged = 0;
    std::uint32_t hurts_seen = 0;  // KH2's hits on Sora (head->hurts_made) already posted to him
    // Per item: the most ammo seen (its capacity: a raised weapon is filled to it, upgrades.cpp), the ammo last tick.
    std::int32_t capacity[kItems] = {}, ammo[kItems] = {};
    std::map<std::uint32_t, Struck> struck;  // by foe: what its body took and is yet to be told
    // Sora's HP last tick, and the tick it fell with no hit told in the hurt ring (0 none): some of KH2's hits take HP
    // where the plugin does not see them, and Ratchet's health fell with them but he never flinched (live, user).
    std::int32_t hp_seen = -1;
    std::uint32_t hurt_tick = 0, fell_tick = 0;
    unsigned untold = 0;
} g;

void to_rc2(const float kh2[3], float out[3]) {
    const float s = g.head->scale;
    const float* o = g.head->offset;
    out[0] = kh2[0] / s + o[0], out[1] = kh2[2] / s + o[1], out[2] = -kh2[1] / s + o[2];
}

// What RC2's hits are worth. RC2's damage is its own scale, and a round is many hits for some weapons (the Bouncer's ball
// and its fifteen small ones) and a share of one for others, so per weapon: the damage one round does to one foe standing
// in it, measured (run: tests/weapons_test.py). A round is worth round_hp(), shared over its hits by their damage.
struct Weapon {
    int item;
    float round;                 // RC2's damage by one round to one foe
    std::array<int, 3> classes;  // of what strikes: its shots, their pieces, its turrets' and drones' shots
    const char* what;
    bool sparks = false;         // its hits show nothing of their own on a body: a flash there
};
constexpr Weapon kWeapons[] = {
    {12, 240.0f, {121}, "the Bomb Glove"},
    {14, 60.0f, {172}, "the Visibomb"},
    {18, 9.0f, {177}, "the Tesla Claw"},
    {22, 24.0f, {2170}, "the Chopper"},
    {23, 80.0f, {3319}, "the Pulse Rifle"},
    {24, 24.0f, {3329}, "the Seeker Gun"},
    {25, 300.0f, {1496}, "the Hoverbomb Gun"},
    {26, 40.0f, {2801}, "the Blitz Gun", true},
    {27, 60.0f, {1498}, "the Minirocket Tube"},
    {28, 90.0f, {2473}, "the Plasma Coil"},
    {30, 8.0f, {3209, 3070}, "the Lancer", true},
    {31, 400.0f, {3259, 3315, 2818}, "a Synthenoid"},
    {37, 200.0f, {3684, 3790}, "the Bouncer"},
    {41, 60.0f, {2690, 4966, 4967}, "a turret"},
    {44, 55.0f, {3799}, "the RYNO II"},
    {45, 768.0f, {4501, 4498, 2652}, "the shield"},
};
// Those whose hits name no moby of theirs but the struck body itself (class 2701; run): told by the kind of the hit.
constexpr int kLavaHit = 0x105, kBlastHit = 0x305;
constexpr Weapon kLava = {29, 24.0f, {}, "the Lava Gun"}, kNuke = {42, 3000.0f, {}, "the Gravity Bomb"};
constexpr Weapon kSpider = {32, 4000.0f, {}, "the Spiderbot"}, kSheepBlast = {16, 55.0f, {}, "a sheep"};  // 100 a tick, 55 once

// One round of `item`, in KH2's HP.
float round_hp(int item) {
    const std::int32_t rounds = item >= 0 && item < kItems ? g.capacity[item] : 0;
    if (item == kWrench || rounds <= 0) return kReferenceHp / kWrenchSwings;  // the wrench, and what has no rounds
    return kReferenceHp / (kShareOfRounds * rounds);
}

// Each tick: the rounds of every item, for its capacity and the rounds used.
void count_rounds() {
    auto m = g.mod->memory();
    for (int item = 0; item < kItems; ++item) {
        const std::int32_t now = m.read<std::int32_t>(g.mod->relocate(kAmmo + 4u * item));
        if (now < 0 || now > 100000) continue;
        g.ammo[item] = now;
        g.capacity[item] = std::max(g.capacity[item], now);
    }
}

// KH2's MP orbs refill his weapons (the plugin counts the MP Sora took, picture.h mp_gained): each owned weapon gets
// the same share of its capacity as the MP is of Sora's most, so a whole bar of orbs fills every weapon.
constexpr openrac::gaddr kOwned = 0x001A7AF8u;  // u8 per item (upgrades.cpp)
void mp_ammo() {
    static bool known = false;
    static std::uint32_t seen = 0;
    const std::uint32_t now = g.head->mp_gained;
    const std::int32_t most = g.head->sora_max_mp;
    if (!known) return known = true, seen = now, void();
    const std::uint32_t gained = now - seen;
    seen = now;
    if (!gained || most <= 0 || gained > 100000) return;
    auto m = g.mod->memory();
    int filled = 0;
    for (int item = 0; item < kItems; ++item) {
        const std::int32_t cap = g.capacity[item], have = g.ammo[item];
        if (item == kWrench || cap <= 0 || have >= cap || !m.read<std::uint8_t>(g.mod->relocate(kOwned + item))) continue;
        const auto more = static_cast<std::int32_t>(std::ceil(static_cast<double>(cap) * gained / most));
        const std::int32_t after = std::min(cap, have + std::max(1, more));
        m.write<std::int32_t>(g.mod->relocate(kAmmo + 4u * item), after);
        g.ammo[item] = after;
        ++filled;
    }
    if (filled && g.logged < 400) {
        ++g.logged;
        g.mod->info("MP orbs: " + std::to_string(gained) + " of " + std::to_string(most) + " MP, " + std::to_string(filled) + " weapons refilled");
    }
}

// Ratchet's own save beside each KH2 slot (plugin/saves.c): his rounds and Quick Select ring go to the plugin twice a
// second, and come back when KH2 loads a slot he has a file for. Not before his weapons were raised: that fills them.
constexpr openrac::gaddr kRing = 0x001A73B8u;  // i32 per Quick Select slot: its item (tests/homing_test.py)
void kept() {
    if (!strongest_done()) return;
    auto m = g.mod->memory();
    const std::uint32_t made = __atomic_load_n(&g.head->restore_made, __ATOMIC_SEQ_CST);
    if (made != g.head->restore_done) {
        PictureKept state;
        std::memcpy(&state, const_cast<const PictureKept*>(&g.head->restore), sizeof state);
        int set = 0;
        if (state.magic == RP_KEPT_MAGIC && state.bytes == sizeof state) {
            for (int item = 0; item < kItems && item < static_cast<int>(RP_KEPT_ITEMS); ++item) {
                const std::int32_t rounds = state.ammo[item], most = g.capacity[item];
                if (item == kWrench || rounds < 0 || (most > 0 && rounds > most) || rounds > 100000) continue;
                m.write<std::int32_t>(g.mod->relocate(kAmmo + 4u * item), rounds);
                g.ammo[item] = rounds;  // not rounds used
                ++set;
            }
            for (std::uint32_t i = 0; i < RP_KEPT_RING; ++i)
                if (state.ring[i] >= 0 && state.ring[i] < kItems) m.write<std::int32_t>(g.mod->relocate(kRing + 4u * i), state.ring[i]);
        }
        g.head->restore_done = made;
        g.mod->info("saves: slot " + std::to_string(g.head->save_slot + 1) + " loaded, " + std::to_string(set) + " weapons' rounds and the Quick Select ring from his file");
    }
    if (g.tick % 30) return;
    PictureKept now{};
    now.magic = RP_KEPT_MAGIC, now.bytes = sizeof now;
    for (int item = 0; item < static_cast<int>(RP_KEPT_ITEMS); ++item)
        now.ammo[item] = item < kItems ? m.read<std::int32_t>(g.mod->relocate(kAmmo + 4u * item)) : 0;
    for (std::uint32_t i = 0; i < RP_KEPT_RING; ++i) now.ring[i] = m.read<std::int32_t>(g.mod->relocate(kRing + 4u * i));
    std::memcpy(const_cast<PictureKept*>(&g.head->kept), &now, sizeof now);
    __atomic_add_fetch(&g.head->kept_made, 1u, __ATOMIC_SEQ_CST);
}

void report(std::uint32_t id, float strength, float dx, float dy, const char* what, std::uint32_t kind = RP_HIT_LIGHT) {
    PictureHit& out = g.head->hit[g.head->hits_made % RP_HITS];
    out.id = id, out.strength = strength;
    out.from[0] = dx, out.from[1] = dy;  // RC2's x and y are KH2's x and z
    g.head->hit_kind[g.head->hits_made % RP_HITS] = kind;
    __atomic_store_n(&g.head->hits_made, g.head->hits_made + 1, __ATOMIC_SEQ_CST);
    ++g.hits;
    if (g.hits <= 4096) g.mod->info(std::string(what) + " hits foe " + std::to_string(id) + ", " + std::to_string(strength) + " HP");
}


// With a weapon in hand Ratchet aims at a foe: the one in range nearest to where he and the camera look, kept while it
// stays in range and in front. RC2's target cursor marks it (cursor()), and while he fires he faces it.
// RC2 turns him back to the stick as soon as fire is let go.
constexpr std::uint32_t kAimAfter = 10;  // ticks he still faces it after fire is let go: the Megarocket leaves only then
void aim() {
    openrac_pose hero{};
    if (!g.link || !g.mod->hero_pose(hero) || hero.item == kWrench || g.foes.empty()) {
        g.aimed = 0;
        return;
    }
    const float cam = g.mod->memory().read<float>(g.mod->relocate(0x001B5358u));  // RC2's camera, KH2's yaw (mod.cpp)
    const float looks[2][2] = {{std::cos(hero.rotation[2]), std::sin(hero.rotation[2])}, {std::cos(cam), std::sin(cam)}};
    const Foe* best = nullptr;
    float best_score = 0;
    for (const Foe& f : g.foes) {
        const float d[3] = {f.at[0] - hero.position[0], f.at[1] - hero.position[1], f.at[2] - hero.position[2]};
        const float apart = std::hypot(d[0], d[1]);
        if (apart < 0.3f || apart > kAimRange || std::fabs(d[2]) > kAimRange * 0.5f) continue;
        const float front = std::max(d[0] * looks[0][0] + d[1] * looks[0][1], d[0] * looks[1][0] + d[1] * looks[1][1]) / apart;
        if (front < (f.id == g.aimed ? -0.2f : kAimCone)) continue;
        const float score = (f.id == g.aimed ? 2.0f : 1.0f) * (1.0f + front) / (1.0f + apart * 0.1f);
        if (!best || score > best_score) best = &f, best_score = score;
    }
    g.aimed = best ? best->id : 0;
    static std::uint32_t fired = 0;
    if (g.link->buttons & kFire) fired = g.tick;
    if (!best || !fired || g.tick - fired > kAimAfter) return;
    const float yaw = std::atan2(best->at[1] - hero.position[1], best->at[0] - hero.position[0]);
    for (const openrac::gaddr a : kHeroYaw) g.mod->memory().write<float>(g.mod->relocate(a), yaw);
}

// The Shield Charger's shield (class 2652, around him while it lasts; run): told to the plugin, which keeps Sora's HP
// through KH2's hits while it is up.
// A raised Shield Charger (upgrades.cpp) makes class 4498 instead (run: the only class new after it was picked).
constexpr int kShieldClasses[] = {2652, 4498};



float random_between(float low, float high) {
    g.seed = g.seed * 1664525u + 1013904223u;
    return low + (high - low) * static_cast<float>(g.seed >> 8) / static_cast<float>(1u << 24);
}

// The effects of our own: props of the guest's own meshes (guest/data, tools/effects_glb.py), added to the picture. The
// port's particles (particle_spawn_ex) refuse every effect in Going Commando (run: -1 for each kind, size, texture).
// An arc is a jagged bolt a unit long along x, stretched from the shield's rim to the foe and turned about its length
// every other tick so it flickers; a spark is a flash a unit across, where a hit shows nothing of its own.
struct Effect {
    int prop = -1;
    std::uint32_t born = 0, until = 0;
    float from[3] = {}, to[3] = {}, color[3] = {}, size = 0, roll = 0;
};
constexpr int kArcs = 24, kSparks = 14;
struct Effects {
    std::uint32_t loads = ~0u;
    Effect arcs[kArcs], sparks[kSparks];
    unsigned refused = 0;
} fx;
constexpr std::uint32_t kArcLife = 9, kSparkLife = 8, kFlicker = 2;  // ticks
constexpr float kArcColor[3] = {0.55f, 0.85f, 1.0f};    // the shield's lightning, bluish white
constexpr float kSparkSize = 0.55f, kRimSparkSize = 0.4f;

// The props, made again with each level (they go with it).
bool effects_ready() {
    const std::uint32_t loads = g.mod->play_status().loads;
    if (fx.loads == loads) return true;
    fx.loads = loads;
    if (!g.mod->has_props()) return false;
    const auto make = [](Effect* list, int count, const char* mesh) {
        for (int i = 0; i < count; ++i) {
            list[i] = Effect{};
            list[i].prop = g.mod->prop_create(mesh);
            if (list[i].prop < 0 && fx.refused++ < 3) g.mod->error(std::string("no prop of ") + mesh + ": those hits are not drawn");
        }
    };
    make(fx.arcs, kArcs, "arc.glb");
    make(fx.sparks, kSparks, "spark.glb");
    return true;
}

Effect* free_effect(Effect* list, int count) {
    Effect* oldest = nullptr;
    for (int i = 0; i < count; ++i) {
        if (list[i].prop < 0) continue;
        if (static_cast<std::int32_t>(g.tick - list[i].until) >= 0) return &list[i];
        if (!oldest || list[i].until < oldest->until) oldest = &list[i];
    }
    return oldest;
}

void spark(const float at[3], const float color[3], float size) {
    if (!effects_ready()) return;
    Effect* e = free_effect(fx.sparks, kSparks);
    if (!e) return;
    std::memcpy(e->from, at, sizeof e->from);
    std::memcpy(e->color, color, sizeof e->color);
    e->size = size, e->born = g.tick, e->until = g.tick + kSparkLife, e->roll = random_between(0.0f, 6.2831853f);
}


// Each tick: the effects alive posed, fading, the others hidden.
void effects() {
    if (fx.loads != g.mod->play_status().loads) return;
    const auto fade = [](const Effect& e, std::uint32_t life) {
        return std::clamp(static_cast<float>(static_cast<std::int32_t>(e.until - g.tick)) / life, 0.0f, 1.0f);
    };
    for (Effect& e : fx.sparks) {
        if (e.prop < 0) continue;
        if (static_cast<std::int32_t>(g.tick - e.until) >= 0) { g.mod->prop_hide(e.prop, true); continue; }
        const float f = fade(e, kSparkLife), size = e.size * (1.6f - 0.6f * f);  // it opens as it fades
        const float c = std::cos(e.roll) * size, s = std::sin(e.roll) * size;
        const float matrix[16] = {c, s, 0, 0, -s, c, 0, 0, 0, 0, size, 0, e.from[0], e.from[1], e.from[2], 1};
        const float tint[4] = {e.color[0] * f, e.color[1] * f, e.color[2] * f, f};
        g.mod->prop_pose(e.prop, matrix, tint, OPENRAC_PROP_ADD);
        g.mod->prop_hide(e.prop, false);
    }
    for (Effect& e : fx.arcs) {
        if (e.prop < 0) continue;
        if (static_cast<std::int32_t>(g.tick - e.until) >= 0) { g.mod->prop_hide(e.prop, true); continue; }
        float d[3] = {e.to[0] - e.from[0], e.to[1] - e.from[1], e.to[2] - e.from[2]};
        const float length = std::sqrt(d[0]*d[0] + d[1]*d[1] + d[2]*d[2]);
        if (length < 1e-3f) { g.mod->prop_hide(e.prop, true); continue; }
        for (float& x : d) x /= length;
        if ((g.tick - e.born) % kFlicker == 0) e.roll = random_between(0.0f, 6.2831853f);
        float side[3] = {-d[1], d[0], 0};
        const float flat = std::hypot(side[0], side[1]);
        if (flat < 1e-3f) side[0] = 1, side[1] = 0; else side[0] /= flat, side[1] /= flat;
        const float up[3] = {d[1]*side[2] - d[2]*side[1], d[2]*side[0] - d[0]*side[2], d[0]*side[1] - d[1]*side[0]};
        const float c = std::cos(e.roll), s = std::sin(e.roll);
        float y[3], z[3];
        for (int i = 0; i < 3; ++i) y[i] = side[i] * c + up[i] * s, z[i] = up[i] * c - side[i] * s;
        const float matrix[16] = {d[0] * length, d[1] * length, d[2] * length, 0, y[0], y[1], y[2], 0,
                                  z[0], z[1], z[2], 0, e.from[0], e.from[1], e.from[2], 1};
        const float f = fade(e, kArcLife), bright = 0.55f + 0.45f * f;
        const float tint[4] = {e.color[0] * bright, e.color[1] * bright, e.color[2] * bright, bright};
        g.mod->prop_pose(e.prop, matrix, tint, OPENRAC_PROP_ADD);
        g.mod->prop_hide(e.prop, false);
    }
}

void hide_effects() {
    if (fx.loads != g.mod->play_status().loads) return;
    for (Effect& e : fx.sparks) if (e.prop >= 0 && e.until != g.tick) g.mod->prop_hide(e.prop, true), e.until = g.tick;
    for (Effect& e : fx.arcs) if (e.prop >= 0 && e.until != g.tick) g.mod->prop_hide(e.prop, true), e.until = g.tick;
}

// Where a shot without a moby strikes: a flash, and a thud no more often than kThudEvery ticks, as some guns hit each tick.
constexpr std::uint32_t kThudEvery = 6;
constexpr float kShotColor[3] = {1.0f, 0.85f, 0.55f}, kWrenchColor[3] = {1.0f, 0.95f, 0.75f};
void thud(float volume, float pitch) {
    static int sound = -2;
    static std::uint32_t last = 0;
    if (sound == -2) sound = g.mod->sound_load("thud.wav");
    if (sound < 0 || g.tick - last < kThudEvery) return;
    last = g.tick;
    g.mod->sound_play(sound, volume, pitch);
}
void impact(const float at[3]) {
    spark(at, kShotColor, kSparkSize * 1.3f);
    thud(0.45f, random_between(1.15f, 1.4f));
}

// The wrench on a foe: a big flash, a thud, and the sound RC2's wrench makes on what it hits (entry 0 of its own class's
// sounds, rac2-decomp L00_0038BF18).
void wrench_impact(const Foe& f, const float from[3]) {
    float d[2] = {from[0] - f.at[0], from[1] - f.at[1]};
    const float length = std::max(1e-3f, std::hypot(d[0], d[1]));
    const float at[3] = {f.at[0] + d[0] / length * kRadius * 0.7f, f.at[1] + d[1] / length * kRadius * 0.7f, f.at[2] + kHeight * 0.55f};
    spark(at, kWrenchColor, 1.5f);
    spark(at, kWrenchColor, 0.9f);
    thud(0.9f, random_between(0.8f, 0.95f));
    int slot = -1;
    float nearest = 3.0f;
    for (const auto& m : g.mod->moby_list()) {
        const float apart = std::hypot(m.position[0] - from[0], m.position[1] - from[1]);
        if (m.oclass == kWrenchClass && apart < nearest) nearest = apart, slot = m.slot;
    }
    if (slot >= 0) g.mod->moby_sound_play(slot, 0, false);
}

// RC2's target cursor on the foe he aims at. The game's own (DrawTargetReticle, 00272CB0) is drawn from the hero's lock,
// which UpdateHeroHeldTarget clears before it, and through RC2's camera; so it is drawn here, as the game does: three rings
// (its effect textures, tools/cursor_glb.py), two turning against each other and the blue one still, fading in as they
// close on the foe. Its numbers are the game's data at 0x1A85C0: 350 pixels a radian, 16 to 128 pixels, of a screen 448
// high (half of it is 224), fading in a sixth of a second, turning 45/60 of a degree a tick, twice that as it fades in.
constexpr float kCursorScale = 350.0f, kCursorLeast = 16.0f, kCursorMost = 128.0f, kCursorHalf = 224.0f;
constexpr float kCursorFade = 6.0f / 60.0f, kCursorTurn = 45.0f * 0.0002908882f, kCursorStill = 0.7853982f;
constexpr float kCursorOpen[3] = {2.0f, 0.0f, 1.0f};  // each ring's size as the fade starts
// Solid: as light alone it was lost before KH2's bright rooms (user, 2026-12-23). The game's sprites are half seen:
// (0x80, 0x80, 0x80, 0x40) twice and (0x20, 0x20, 0xE0, 0x30).
constexpr float kCursorColor[3][3] = {{1.8f, 1.8f, 1.8f}, {1.8f, 1.8f, 1.8f}, {0.7f, 0.9f, 3.0f}};
constexpr float kCursorAway = 1.5f;  // from the camera, RC2 units
struct Cursor {
    std::uint32_t loads = ~0u, foe = 0;
    int ring[3] = {-1, -1, -1};
    float fade = 0, angle = 0, at[3] = {};
} mark;

void hide_cursor() {
    if (mark.loads == g.mod->play_status().loads)
        for (const int ring : mark.ring) if (ring >= 0) g.mod->prop_hide(ring, true);
    mark.foe = 0, mark.fade = 0;
}

void cursor() {
    const std::uint32_t loads = g.mod->play_status().loads;
    if (mark.loads != loads) {
        mark = Cursor{};
        mark.loads = loads;
        if (!g.mod->has_props()) return;
        for (int i = 0; i < 3; ++i) mark.ring[i] = g.mod->prop_create("cursor-" + std::to_string(i) + ".glb");
        if (mark.ring[0] < 0) g.mod->warn("no target cursor");
    }
    if (mark.ring[0] < 0) return;
    const auto aimed = std::find_if(g.foes.begin(), g.foes.end(), [](const Foe& f) { return f.id == mark.foe; });
    if (g.aimed != mark.foe) {  // out on the old foe, then in on the new
        mark.fade -= kCursorFade;
        if (mark.fade <= 0) mark.fade = 0, mark.foe = g.aimed;
    } else if (mark.foe && mark.fade < 1) {
        mark.fade = std::min(1.0f, mark.fade + kCursorFade), mark.angle += kCursorTurn;
    }
    mark.angle = std::remainder(mark.angle + kCursorTurn, 6.2831853f);
    if (aimed != g.foes.end() && aimed->id == mark.foe)
        mark.at[0] = aimed->at[0], mark.at[1] = aimed->at[1], mark.at[2] = aimed->at[2] + kHeight * 0.5f;
    if (!mark.foe || mark.fade <= 0 || !g.link->camera_valid) {
        for (const int ring : mark.ring) g.mod->prop_hide(ring, true);
        return;
    }
    const float kh2[3] = {g.link->eye[0], g.link->eye[1], g.link->eye[2]};
    float eye[3], back[3];
    to_rc2(kh2, eye);
    for (int i = 0; i < 3; ++i) back[i] = eye[i] - mark.at[i];
    const float apart = std::sqrt(back[0]*back[0] + back[1]*back[1] + back[2]*back[2]);
    if (apart < 0.5f) return hide_cursor();
    for (float& v : back) v /= apart;
    const float flat = std::max(1e-3f, std::hypot(back[0], back[1]));
    const float right[3] = {-back[1] / flat, back[0] / flat, 0};
    const float up[3] = {back[1]*right[2] - back[2]*right[1], back[2]*right[0] - back[0]*right[2], back[0]*right[1] - back[1]*right[0]};
    const float zoom = g.link->zoom[1] > 0.1f ? g.link->zoom[1] : 1.43f;
    const float pixels = std::clamp(kCursorScale * std::atan2(kHeight * 0.5f, apart), kCursorLeast, kCursorMost);
    // As near the camera as the game's, which lies over the picture: at the foe itself a big one of KH2's hides it.
    const float away = std::min(kCursorAway, apart * 0.5f), nearer = apart - away;
    const float radius = pixels / kCursorHalf * away / zoom;
    const float angles[3] = {mark.angle, -mark.angle, kCursorStill};
    for (int i = 0; i < 3; ++i) {
        const float size = std::max(1e-3f, ((kCursorOpen[i] - 1.0f) * (1.0f - mark.fade) + 1.0f) * radius);
        const float c = std::cos(angles[i]) * size, s = std::sin(angles[i]) * size;
        float m[16] = {};
        for (int k = 0; k < 3; ++k) {
            m[k] = right[k] * c + up[k] * s, m[4 + k] = up[k] * c - right[k] * s, m[8 + k] = back[k] * size;
            m[12 + k] = mark.at[k] + back[k] * nearer;
        }
        m[15] = 1;
        const float tint[4] = {kCursorColor[i][0] * mark.fade, kCursorColor[i][1] * mark.fade, kCursorColor[i][2] * mark.fade, mark.fade};
        g.mod->prop_pose(mark.ring[i], m, tint, OPENRAC_PROP_ALPHA);
        g.mod->prop_hide(mark.ring[i], false);
    }
}

// The Clank Zapper (item 9): used, it runs on its own (hero_update_lock_on_weapon_fire, L00_002B2318): each two seconds
// Clank strikes an RC2 enemy within 16, 30 times. KH2's foes are not in the list it looks through, so it is done here: while
// the game has it on, an arc from Clank's eyes to the foe he aims at, else the nearest.
constexpr openrac::gaddr kZapperOn = 0x0018B6F4u;  // g_hero_state +0x18D4 (run: 1 after it was picked)
constexpr float kZapperReach = 16.0f, kClankHeight = 1.35f, kZapperColor[3] = {0.45f, 0.75f, 1.0f};
constexpr std::uint32_t kZapperEvery = 120;
constexpr int kZapperStrikes = 30;
void bolt(const float from[3], const float to[3], const float color[3]);
void zapper() {
    static std::uint32_t due = 0;
    static int left = 0;
    auto m = g.mod->memory();
    const openrac::gaddr on = g.mod->relocate(kZapperOn);
    openrac_pose hero{};
    if (!m.read<std::int32_t>(on) || !g.mod->hero_pose(hero)) return void(left = 0);
    if (!left) left = kZapperStrikes, due = g.tick + 20;
    if (static_cast<std::int32_t>(g.tick - due) < 0) return;
    const Foe* best = nullptr;
    float nearest = kZapperReach;
    for (const Foe& f : g.foes) {
        const float apart = std::hypot(f.at[0] - hero.position[0], f.at[1] - hero.position[1]);
        if (apart >= kZapperReach || std::fabs(f.at[2] - hero.position[2]) > kZapperReach * 0.5f) continue;
        if (f.id == g.aimed) { best = &f; break; }
        if (apart < nearest) nearest = apart, best = &f;
    }
    if (!best) return;
    due = g.tick + kZapperEvery;
    const float from[3] = {hero.position[0], hero.position[1], hero.position[2] + kClankHeight};
    const float to[3] = {best->at[0], best->at[1], best->at[2] + kHeight * 0.6f};
    bolt(from, to, kZapperColor);
    report(best->id, round_hp(kWrench) - kDamageReduction, to[0] - from[0], to[1] - from[1], "Clank's zapper");
    thud(0.7f, 1.7f);
    if (--left <= 0) m.write<std::int32_t>(on, 0);
}

void bolt(const float from[3], const float to[3], const float color[3]) {
    if (!effects_ready()) return;
    for (int i = 0; i < 3; ++i)
        if (Effect* e = free_effect(fx.arcs, kArcs)) {
            std::memcpy(e->from, from, sizeof e->from);
            std::memcpy(e->to, to, sizeof e->to);
            std::memcpy(e->color, color, sizeof e->color);
            e->born = g.tick + i, e->until = g.tick + 2 * kArcLife - i * 2, e->roll = random_between(0.0f, 6.2831853f);
        }
    spark(from, color, 0.5f);
    spark(to, color, 1.2f);
}



// RYNO II rockets can fly straight past a moving lock. Keep the target from
// launch and redirect the distance RC2 actually travelled. RC2 still handles
// collision, detonation, lifetime and damage.
void guide_ryno(openrac_moby shot) {
    auto& rocket = g.rockets[shot.slot];
    const auto& p = rocket.at;
    const float speed = std::hypot(shot.position[0] - p[0], shot.position[1] - p[1], shot.position[2] - p[2]);
    if (rocket.tick + 1 != g.tick || speed > 3.0f) {
        rocket.target = g.aimed;
    } else if (rocket.target && speed > 0.01f) {
        for (const Foe& f : g.foes) {
            if (f.id != rocket.target) continue;
            const float dx = f.at[0] - p[0], dy = f.at[1] - p[1], dz = f.at[2] + 1.2f - p[2];
            const float distance = std::hypot(dx, dy, dz);
            if (distance > 0.01f && distance < 30.0f) {
                const float step = std::min(speed / distance, 1.0f);
                shot.position[0] = p[0] + dx * step;
                shot.position[1] = p[1] + dy * step;
                shot.position[2] = p[2] + dz * step;
                g.mod->moby_pose(shot.slot, shot);
            }
            break;
        }
    }
    rocket.tick = g.tick;
    std::copy_n(shot.position, 3, rocket.at.begin());
}

void shield_and_rockets() {
    bool up = false;
    for (const auto& m : g.mod->moby_list()) {
        if (m.state >= 0x80) continue;
        if (m.oclass == kShieldClasses[0] || m.oclass == kShieldClasses[1]) up = true;
        if (m.oclass == 3799) guide_ryno(m);
    }
    for (auto it = g.rockets.begin(); it != g.rockets.end();)
        it = it->second.tick == g.tick ? std::next(it) : g.rockets.erase(it);
    if (up != g.shield) g.mod->info(up ? "the shield is up: KH2's hits take no HP" : "the shield is down");
    g.shield = up;
    __atomic_store_n(&g.head->shield, up ? 1u : 0u, __ATOMIC_SEQ_CST);
}

// Each hit KH2 gave Sora is posted to him as RC2's own (moby_hit): without the shield of no damage, he is thrown back
// as by RC2's enemies (attack mask 1, state 22: hero_check_surface_contact, hero_set_move_state; run) and his health keeps following Sora's (health()); with it, the shield takes the
// damage at the same share of its most as Sora's (a fresh shield took 39 hits of 1 and broke at the 40th, run). A hit
// is never so strong that RC2 could kill him: what is left of a hit that breaks the shield goes to his health (run).
// Mask 8 made him flinch before, which is RC2's crushed flat (state 140): he looked squished (user, 2026-12-23).
constexpr unsigned kHitMask = 0x1;
void strike(float damage, float dx, float dy) {  // dx, dy: the way it throws him, 0, 0 for backwards
    openrac_hit h{};
    h.size = sizeof h, h.victim = 0, h.attacker = -1, h.mask = kHitMask, h.damage = damage;
    std::memcpy(h.position, g.hero.data(), sizeof h.position);
    float length = std::hypot(dx, dy);
    if (length < 1e-3f) {
        openrac_pose hero{};
        g.mod->hero_pose(hero);
        dx = -std::cos(hero.rotation[2]), dy = -std::sin(hero.rotation[2]), length = 1;
    }
    h.velocity[0] = dx / length, h.velocity[1] = dy / length;
    g.mod->moby_hit(h);
}
void hurt() {
    const std::uint32_t made = __atomic_load_n(&g.head->hurts_made, __ATOMIC_SEQ_CST);
    if (!g.hurts_known) g.hurts_known = true, g.hurts_seen = made;  // none from before he came
    if (made - g.hurts_seen > RP_HURTS) g.hurts_seen = made - RP_HURTS;
    auto m = g.mod->memory();
    for (; g.hurts_seen != made; ++g.hurts_seen) {
        const PictureHurt taken = g.head->hurt[g.hurts_seen % RP_HURTS];
        const std::int32_t health = m.read<std::int32_t>(g.mod->relocate(kHealth));
        const std::int32_t own_most = m.read<std::int32_t>(g.mod->relocate(kMostHealth)), most = g.head->sora_max_hp;
        float damage = 0;
        if (g.shield && most > 0 && own_most > 0) {
            damage = std::max(1.0f, std::ceil(static_cast<float>(taken.damage) * own_most / most));
            damage = std::min(damage, static_cast<float>(health - 1));
            if (damage < 1) damage = 0;
        }
        strike(damage, taken.from[0], taken.from[1]);
        g.hurt_tick = g.tick, g.fell_tick = 0;
        if (g.logged++ < 30)
            g.mod->info("KH2 hit Sora for " + std::to_string(taken.damage) + (g.shield ? ": the shield takes " + std::to_string(damage) : ": he flinches"));
    }
}

// His Nanotech shows Sora's HP, at the same share of its most. RC2 never kills him: at 0 KH2 has its game over.
constexpr std::uint32_t kUntoldWait = 6;  // ticks a fall of Sora's HP waits for its hit in the ring
void health() {
    const std::int32_t hp = g.head->sora_hp, most = g.head->sora_max_hp;
    if (most <= 0 || hp < 0 || hp > most) return;
    if (g.hp_seen >= 0 && hp < g.hp_seen && g.tick - g.hurt_tick > kUntoldWait && !g.fell_tick) g.fell_tick = g.tick;
    g.hp_seen = hp;
    if (g.fell_tick && g.tick - g.fell_tick >= kUntoldWait) {  // no hit came: he flinches all the same (no damage)
        g.fell_tick = 0, g.hurt_tick = g.tick;
        if (!g.shield) strike(0, 0, 0);
        if (g.untold++ < 10) g.mod->info("Sora's HP fell with no hit told: he flinches all the same");
    }
    auto m = g.mod->memory();
    const std::int32_t own_most = m.read<std::int32_t>(g.mod->relocate(kMostHealth));
    if (own_most <= 0 || own_most > 100000) return;
    const std::int32_t want = std::max<std::int32_t>(1, static_cast<std::int32_t>(std::ceil(static_cast<double>(hp) * own_most / most)));
    if (m.read<std::int32_t>(g.mod->relocate(kHealth)) != want) m.write<std::int32_t>(g.mod->relocate(kHealth), want);
}


// For tests: KH2_TEST_CHANNEL=<dir>. A file "dump" there makes the guest write RC2's 32 MiB of memory to "ram.bin"; a
// file "poke" of lines "<address hex> <bytes hex>" writes them; "hit" posts hits, "spawn" makes shots (below). Each file is
// removed once done.
void channel() {
    static const char* dir = std::getenv("KH2_TEST_CHANNEL");
    if (!dir) return;
    const std::string dump = std::string(dir) + "/dump", poke = std::string(dir) + "/poke";
    auto m = g.mod->memory();
    if (std::FILE* f = std::fopen(dump.c_str(), "r")) {
        std::fclose(f);
        if (std::FILE* out = std::fopen((std::string(dir) + "/ram.tmp").c_str(), "wb")) {
            std::fwrite(m.pointer(0), 1, 32u << 20, out);
            std::fclose(out);
            std::rename((std::string(dir) + "/ram.tmp").c_str(), (std::string(dir) + "/ram.bin").c_str());
        }
        std::remove(dump.c_str());
    }
    if (std::FILE* f = std::fopen(poke.c_str(), "r")) {
        unsigned address;
        char bytes[512];
        while (std::fscanf(f, "%x %511s", &address, bytes) == 2)
            for (std::size_t i = 0; bytes[2 * i] && bytes[2 * i + 1]; ++i) {
                const char pair[3] = {bytes[2 * i], bytes[2 * i + 1], 0};
                m.write<std::uint8_t>(address + i, static_cast<std::uint8_t>(std::strtoul(pair, nullptr, 16)));
            }
        std::fclose(f);
        std::remove(poke.c_str());
    }
    const std::string hit = std::string(dir) + "/hit";  // lines "<victim> <damage> <mask hex> <dx> <dy> <vx> <vy>": moby_hit
    if (std::FILE* f = std::fopen(hit.c_str(), "r")) {
        int victim;
        float damage, dx, dy, vx, vy;
        unsigned mask;
        while (std::fscanf(f, "%d %f %x %f %f %f %f", &victim, &damage, &mask, &dx, &dy, &vx, &vy) == 7) {
            openrac_hit h{};
            h.size = sizeof h, h.victim = victim, h.attacker = -1, h.mask = mask, h.damage = damage;
            const auto at = g.mod->memory().read<std::array<float, 3>>(g.mod->relocate(kHeroPosition));
            std::memcpy(h.position, at.data(), sizeof h.position);
            h.position[0] += dx, h.position[1] += dy, h.velocity[0] = vx, h.velocity[1] = vy;
            g.mod->info("test: hit " + std::to_string(victim) + " for " + std::to_string(damage) + " mask " + std::to_string(mask)
                        + (g.mod->moby_hit(h) ? " posted" : " refused"));
        }
        std::fclose(f);
        std::remove(hit.c_str());
    }
    const std::string spawn = std::string(dir) + "/spawn";  // lines "<class> <item> <dx> <dy> <dz> <vx> <vy> <vz> <target slot> <flags>": moby_spawn_live
    if (std::FILE* f = std::fopen(spawn.c_str(), "r")) {
        int oclass, item, target;
        unsigned flags;
        float d[3], v[3];
        while (std::fscanf(f, "%d %d %f %f %f %f %f %f %d %u", &oclass, &item, &d[0], &d[1], &d[2], &v[0], &v[1], &v[2], &target, &flags) == 10) {
            auto at = g.mod->memory().read<std::array<float, 3>>(g.mod->relocate(kHeroPosition));
            for (int i = 0; i < 3; ++i) at[i] += d[i];
            const int slot = g.mod->moby_spawn_live(oclass, at.data(), v, -1, target, item, flags);
            g.mod->info("test: spawned class " + std::to_string(oclass) + " in slot " + std::to_string(slot));
        }
        std::fclose(f);
        std::remove(spawn.c_str());
    }
}

// What struck the bodies this tick. RC2's blasts and beams strike each tick they last, so what a foe took is gathered and
// told no more often than kTellEvery.
constexpr std::uint32_t kTellEvery = 6, kBlowOver = 4;  // ticks
constexpr std::int32_t kBossHp = 1000;                  // a foe of so much HP is no sheep, nor gone with one Zodiac
constexpr float kZodiacColor[3] = {1.0f, 0.6f, 0.95f};
void tell(const Foe& f, Struck& s) {
    if (s.hp <= 0 || g.tick - s.told < kTellEvery) return;
    if (std::hypot(s.way[0], s.way[1]) < 1e-3f) s.way[0] = f.at[0] - g.hero[0], s.way[1] = f.at[1] - g.hero[1];
    // A turret burst or a blast can span many reports. Charge each part only its
    // share of the reduction, at most once per report. Finishers use zero rounds.
    const float reduction = kDamageReduction * std::min(1.0f, s.rounds);
    report(f.id, std::max(1.0f, s.hp - reduction), s.way[0], s.way[1], s.what, s.heavy ? RP_HIT_HEAVY : RP_HIT_LIGHT);
    s.told = g.tick, s.hp = s.rounds = 0, s.heavy = false, s.way[0] = s.way[1] = 0;
}

const Weapon* weapon_of(const BodyHit& h) {
    for (const Weapon& w : kWeapons)
        if (std::find(w.classes.begin(), w.classes.end(), h.oclass) != w.classes.end()) return &w;
    if (h.kind == kLavaHit) return &kLava;
    if (h.kind == kBlastHit) return h.damage >= 200 ? &kNuke : h.damage >= 80 ? &kSpider : &kSheepBlast;
    return nullptr;
}

// The wrench or the Walloper on a foe: one hit a swing, however many ticks it passes through the foe.
constexpr std::uint32_t kSwing = 20;  // ticks: a combo's swings are 36 apart (run)
void blow(const Foe& f, int oclass) {
    Struck& s = g.struck[f.id];
    const bool same = s.blow == oclass && g.tick - s.blow_tick < kSwing;
    if (same) return;
    s.blow = oclass, s.blow_tick = g.tick;
    const bool wrench = oclass == kWrenchClass;
    s.rounds = 1;
    s.hp += round_hp(kWrench) * (wrench ? 1.0f : 2.0f), s.what = wrench ? "the wrench" : "the Walloper", s.heavy = true;
    s.way[0] = s.way[1] = 0, s.told = g.tick - kTellEvery;  // away from him, at once
    wrench_impact(f, g.hero.data());
}

void took(const BodyHit& h) {
    const auto f = std::find_if(g.foes.begin(), g.foes.end(), [&](const Foe& x) { return x.id == h.foe; });
    if (f == g.foes.end()) return;
    Struck& s = g.struck[h.foe];
    if (h.sheep) {  // RC2 made a sheep of its body: it is no foe any more
        s.rounds = 0;
        s.hp = std::max(static_cast<float>(f->max_hp), s.hp), s.what = "the Sheepinator", s.told = g.tick - kTellEvery;
        return;
    }
    if (h.zodiac) {  // as RC2's: whoever it reaches is gone, and one too great for that takes a round's worth
        const bool same = s.blow == kZodiac && g.tick - s.blow_tick < kBlowOver;
        s.blow = kZodiac, s.blow_tick = g.tick;
        if (same) return;
        s.rounds = f->max_hp < kBossHp ? 0 : 1;
        s.hp += f->max_hp < kBossHp ? static_cast<float>(f->max_hp) : round_hp(kZodiac);
        s.what = "the Zodiac", s.told = g.tick - kTellEvery;
        const float from[3] = {g.hero[0], g.hero[1], g.hero[2] + 1.5f}, to[3] = {f->at[0], f->at[1], f->at[2] + kHeight * 0.5f};
        bolt(from, to, kZodiacColor);
        return;
    }
    if (h.damage <= 0) return;
    if (h.oclass == kWrenchClass || h.oclass == kWalloperClass) {
        blow(*f, h.oclass);
        return;
    }
    const Weapon* w = weapon_of(h);
    if (!w) {
        static std::set<int> unknown;
        if (unknown.insert(h.oclass).second) g.mod->warn("a hit by class " + std::to_string(h.oclass) + " of no weapon known");
        return;
    }
    const float share = h.damage / w->round;
    s.rounds += share;
    s.hp += round_hp(w->item) * share, s.what = w->what;
    s.way[0] = h.way[0], s.way[1] = h.way[1];
    if (w->sparks) {
        float to[2] = {g.hero[0] - f->at[0], g.hero[1] - f->at[1]};
        const float apart = std::max(1e-3f, std::hypot(to[0], to[1]));
        const float at[3] = {f->at[0] + to[0] / apart * kRadius, f->at[1] + to[1] / apart * kRadius, f->at[2] + kHeight * 0.6f};
        impact(at);
    }
}

// A swing reaches a little farther than RC2's wrench itself: it lands on every foe in front of him within kReach.
constexpr float kReach = 1.9f, kFront = 0.2f;  // from his middle to a body's edge; the cosine of the widest angle off his facing
constexpr std::uint32_t kSwingAt = 5;          // ticks into a swing when it lands
void swing() {
    static bool swinging = false;
    static std::uint32_t seq = ~0u, since = 0;
    openrac_pose hero{};
    if (!g.mod->hero_pose(hero)) return;
    const bool melee = hero.state == 19 || hero.state == 20;  // on the ground, in the air
    if (melee && (!swinging || hero.seq != seq)) seq = hero.seq, since = g.tick;
    swinging = melee;
    if (!melee || hero.item == kWalloper || g.tick - since != kSwingAt) return;
    const float facing[2] = {std::cos(hero.rotation[2]), std::sin(hero.rotation[2])}, middle = hero.position[2] + 0.5f;
    for (const Foe& f : g.foes) {
        const float d[2] = {f.at[0] - hero.position[0], f.at[1] - hero.position[1]}, apart = std::hypot(d[0], d[1]);
        const bool level = middle >= f.at[2] - 1.0f && middle <= f.at[2] + kHeight + 1.0f;
        const bool ahead = apart < kRadius || (d[0] * facing[0] + d[1] * facing[1]) / apart >= kFront;
        if (level && ahead && apart - kRadius <= kReach) blow(f, kWrenchClass);
    }
}

constexpr openrac::gaddr kHeroLock = 0x0018B270u;  // g_hero_state +0x1450: the moby he has locked on
void bodies() {
    bodies_hits(*g.mod, took);
    swing();
    for (const Foe& f : g.foes)
        if (const auto s = g.struck.find(f.id); s != g.struck.end()) tell(f, s->second);
    for (auto s = g.struck.begin(); s != g.struck.end();)
        s = std::any_of(g.foes.begin(), g.foes.end(), [&](const Foe& f) { return f.id == s->first; }) ? std::next(s) : g.struck.erase(s);
    openrac_pose hero{};
    const bool sheep = g.mod->hero_pose(hero) && hero.item == kSheepinator;
    bodies_place(*g.mod, g.foes, g.hero.data(), g.aimed, sheep ? kBossHp : 0);
    // The foe he aims at is his lock: rockets, turrets and drones go to it first (moby_get_or_find_target, L00_00324D18).
    static openrac::gaddr locked = 0;
    auto m = g.mod->memory();
    const openrac::gaddr lock = g.mod->relocate(kHeroLock), body = body_of(g.aimed);
    if (body) m.write<std::uint32_t>(lock, body);
    else if (locked && m.read<std::uint32_t>(lock) == locked) m.write<std::uint32_t>(lock, 0);
    locked = body;
}

void frame() {
    channel();
    ++g.tick;
    if (!placed(*g.mod) || g.head->scale <= 0) {
        if (g.head) __atomic_store_n(&g.head->shield, 0u, __ATOMIC_SEQ_CST);
        g.shield = false;
        g.hp_seen = -1, g.fell_tick = 0;  // what fell while he was away was no hit of his
        bodies_rest(*g.mod);
        hide_effects();
        hide_cursor();
        return g.foes.clear(), g.struck.clear();
    }
    // The plugin rewrites the list each KH2 frame; a list it wrote while we read is skipped.
    const std::uint32_t before = __atomic_load_n(&g.head->foes_frame, __ATOMIC_SEQ_CST);
    const std::uint32_t count = std::min(g.head->foes, RP_FOES);
    PictureFoe listed[RP_FOES];
    std::memcpy(listed, g.head->foe, sizeof listed);
    if (before == __atomic_load_n(&g.head->foes_frame, __ATOMIC_SEQ_CST)) {
        g.quiet = before == g.frame_seen ? g.quiet + 1 : 0, g.frame_seen = before;
        g.foes.clear();
        for (std::uint32_t i = 0; i < count && g.quiet < 30; ++i)  // a plugin that stopped lists no one
            if (listed[i].id && listed[i].hp > 0) {
                Foe f{listed[i].id, {}, listed[i].max_hp};
                to_rc2(listed[i].at, f.at);
                g.foes.push_back(f);
            }
    }
    count_rounds();
    mp_ammo();
    kept();
    g.hero = g.mod->memory().read<std::array<float, 3>>(g.mod->relocate(kHeroPosition));
    aim();
    cursor();
    shield_and_rockets();
    bodies();
    zapper();
    effects();
    hurt();
    health();
}

}  // namespace

void leave_room() {
    g.foes.clear();
    g.struck.clear();
    g.rockets.clear();
    if (g.mod) bodies_rest(*g.mod);
    g.aimed = 0;
    g.hurts_known = false;
    g.hp_seen = -1, g.fell_tick = 0;
}

void foes(openrac::Mod& mod, PictureHead* head, volatile Bridge* link) {
    g.mod = &mod, g.head = head, g.link = link;
    mod.on_frame([] { frame(); });
}
