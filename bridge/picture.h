// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stddef.h>
#include <stdint.h>

// Ratchet's picture, from the guest mod to the plugin: a second mapped file beside protocol.h's.
// Each slot has two layers, both RGBA with the first row at the bottom and colour times alpha:
//   world  what RC2 draws through KH2's camera without its level, with each pixel's depth.
//          Alpha 255 is a figure. Alpha 0 with colour is light to be added (shots, sparks)
//   flat   RC2's own 2D, 4:3: quick select, ammo, health
// Only the box of a layer that holds anything is copied. The rest of its memory is old.
// The plugin makes the file in /dev/shm when there is one, so it is never written to disk, else beside ratchet.bridge.
#define RP_MAGIC 0x50324b52u  // RK2P
#define RP_VERSION 6u
#define RP_WIDTH 1920u
#define RP_HEIGHT 1080u
#define RP_FLAT_WIDTH 1024u
#define RP_FLAT_HEIGHT 768u
#define RP_SLOTS 3u
#define RP_HEAD 4096u
typedef struct { uint16_t left, bottom, right, top; } PictureBox;  // right and top are outside. Empty: right is 0
typedef struct {
    uint32_t number;          // of the picture in this slot, 0 while it is being written
    uint32_t tick, request;   // protocol.h: the request whose camera was used
    // The layer world on a plane through Ratchet that faces that camera, KH2's coordinates: corners at centre +- right +- up.
    float centre[3], right[3], up[3];
    float eye[3], distance;   // the camera, and how far ahead of it the plane is
    float depth[2];           // a pixel of depth z > 0 is depth[0] / (z + depth[1]) ahead of the camera
    PictureBox world, flat;
    uint32_t spare[10];
} PictureSlot;
// The fight. KH2's foes, plugin to guest, rewritten by the plugin each frame from KH2's figures: the guest gives each an
// RC2 stand-in that its wrench and weapons hit (guest/src/foes.cpp).
#define RP_FOES 32u
typedef struct {
    uint32_t id;             // KH2's handle of the figure; 0: none
    float at[3];             // where it stands, KH2's coordinates
    int32_t hp, max_hp;
    uint32_t spare[2];
} PictureFoe;
// Ratchet's hits on them, guest to plugin: a ring of RP_HITS. hits_made counts the hits written, the plugin its own.
#define RP_HITS 32u
typedef struct {
    uint32_t id;             // the foe's
    float strength;          // KH2's HP the hit takes (guest/src/foes.cpp round_hp); the plugin gives it as it is
    float from[2];           // the way it pushes, KH2's x and z; 0, 0 is unknown
} PictureHit;
#define RP_HIT_LIGHT 0u
#define RP_HIT_HEAVY 1u
#define RP_HURTS 8u
typedef struct {
    float from[2];           // the way the hit pushes him, KH2's x and z; 0, 0 is unknown
    int32_t damage;          // HP KH2 took
    uint32_t spare;
} PictureHurt;
#define RP_KEPT_MAGIC 0x5450454bu  // "KEPT"
#define RP_KEPT_ITEMS 56u
#define RP_KEPT_RING 8u
typedef struct {
    uint32_t magic, bytes;            // RP_KEPT_MAGIC, sizeof(PictureKept): anything else is not his
    int32_t ammo[RP_KEPT_ITEMS];      // rounds per item (RC2 0x139688)
    int32_t ring[RP_KEPT_RING];       // Quick Select's slots, the item in each (RC2 0x1A73B8)
} PictureKept;
typedef struct {
    uint32_t magic, version, bytes, size;  // size: RP_WIDTH << 16 | RP_HEIGHT
    uint32_t latest;          // newest finished picture; it is in slot latest % RP_SLOTS
    // Driver to guest, RC2 to KH2: x = (x - offset) * scale, y = -(z - offset) * scale, z = (y - offset) * scale.
    float scale, offset[3];   // scale 0 is unknown
    uint32_t pid;             // the KH2 process, as in protocol.h
    // Driver to KH2: the floor under Ratchet for his shadow, KH2's coordinates, and how far above it his feet are.
    // ground_for is the request (protocol.h) it belongs to, 0 when there is no floor under him.
    float ground[3], above;
    uint32_t ground_for;
    uint32_t spare[1];
    PictureSlot slot[RP_SLOTS];
    uint32_t foes_frame, foes;  // KH2's frame and how many of foe[] are in use; foes_frame is written last
    uint32_t hits_made, fight_spare;
    PictureFoe foe[RP_FOES];
    PictureHit hit[RP_HITS];
    // KH2's foes hit Sora, who stands invisible where Ratchet is: KH2 takes his HP, and game over is KH2's. Plugin to guest:
    // his HP each frame (max 0: unknown), and a ring of RP_HURTS hits he took; hurts_made counts them. Guest to plugin:
    // shield, 1 while RC2's Shield Charger shield is up; KH2's hits on Sora then take no HP (the guest wears the shield).
    int32_t sora_hp, sora_max_hp;
    uint32_t hurts_made, shield;
    PictureHurt hurt[RP_HURTS];
    // KH2's MP orbs are Ratchet's ammo. Plugin to guest, while Ratchet plays: the MP Sora took in all (orbs, Ethers),
    // counted as the plugin holds his MP at half of his most (he casts nothing then), and that most (0: unknown).
    uint32_t mp_gained;
    int32_t sora_max_mp;
    uint32_t mp_spare[2];
    // Ratchet's own save beside each KH2 slot (plugin/saves.c): KH2's format stays untouched. Guest to plugin, about
    // twice a second while he plays: his state now, then kept_made counts it. When KH2 writes slot N, the plugin keeps
    // that state in ratchet-saves/slot-NN.bin. Plugin to guest: when play begins from slot N and it has his file, the
    // state is in restore and restore_made counts up; the guest sets restore_done to it once applied. save_slot: the
    // slot in play, -1 none (a new game), for the logs.
    uint32_t kept_made, restore_made, restore_done;
    int32_t save_slot;
    PictureKept kept, restore;
    // How each hit of hit[] lands, at the same place in its ring: RP_HIT_LIGHT a shot, RP_HIT_HEAVY the wrench.
    uint32_t hit_kind[RP_HITS];
} PictureHead;
// In a slot's memory: the world's colour, its depth (float), the flat layer's colour.
#define RP_DEPTH_AT (RP_WIDTH * RP_HEIGHT * 4u)
#define RP_FLAT_AT (RP_DEPTH_AT * 2u)
#define RP_SLOT_BYTES (RP_FLAT_AT + RP_FLAT_WIDTH * RP_FLAT_HEIGHT * 4u)
#define RP_BYTES (RP_HEAD + RP_SLOTS * RP_SLOT_BYTES)
_Static_assert(sizeof(PictureSlot) == 128, "slot size");
_Static_assert(offsetof(PictureHead, slot) == 64, "slot offset");
_Static_assert(offsetof(PictureHead, foe) == 464 && sizeof(PictureFoe) == 32, "foe offset");
_Static_assert(offsetof(PictureHead, hit) == 1488 && sizeof(PictureHit) == 16, "hit offset");
_Static_assert(offsetof(PictureHead, sora_hp) == 2000 && offsetof(PictureHead, hurt) == 2016, "hurt offset");
_Static_assert(offsetof(PictureHead, mp_gained) == 2144, "mp offset");
_Static_assert(offsetof(PictureHead, kept) == 2176 && sizeof(PictureKept) == 264, "kept offset");
_Static_assert(offsetof(PictureHead, hit_kind) == 2704, "hit kind offset");
_Static_assert(sizeof(PictureHead) <= RP_HEAD, "head size");
