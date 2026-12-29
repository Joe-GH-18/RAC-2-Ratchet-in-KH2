// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stddef.h>
#include <stdint.h>

// Little endian, one writer for each cache line. Host publishes request last,
// guest publishes reply last. A request remains immutable until acknowledged.
// The host never waits for the guest and does not queue missed frames.
// All positions are KH2's live coordinates (right-handed, Y down).
typedef struct {
    uint32_t magic, version, bytes, pid;
    uint32_t frame, accepted, missed, invalid;
    uint32_t request, sent_frame;
    uint8_t world, room, control, pause;
    uint32_t buttons, player_valid;
    float player[3];
    // Guest. flags and area say whether and where the host may move Sora.
    uint32_t reply, tick;
    float position[3], yaw;
    int32_t state, health;
    uint32_t flags;
    uint8_t for_world, for_room, reserved[2];
    // Driver to guest mod, RC2 units: each new place number puts Ratchet at place_at.
    uint32_t place;
    float place_at[3];
    // Guest mod to driver: where RC2's own camera looks, flat, RC2 axes. 0, 0 is unknown.
    float view[2];
    // Rest of the request: sticks -1..1 (down and right positive) and the camera.
    float left[2], right[2], eye[3], target[3], player_yaw;
    uint32_t camera_valid;
    float zoom[2];  // of that camera: screen x and y (-1..1) of a point one unit aside and one ahead
    // Driver to guest mod: each new number has it read KH2_ROOM again and put it in place of the room it has.
    uint32_t room_number, room_applied;  // guest echoes the number after installing the collision
    // Independent preview, even while the guest starts or between requests.
    uint32_t generation, live_frame;
    uint8_t live_world, live_room, live_control, live_pause;
    uint32_t live_buttons, live_valid;
    float live_player[3];
    // The groups of the room's collision KH2 has on (bit n: group n) and those it has at all, and its meshes, 0: unknown
    uint64_t groups_on, groups_seen;
    uint32_t meshes;
    uint32_t live_spare[3];
} Bridge;
#define RK_MAGIC 0x42324b52u  // RK2B
#define RK_VERSION 4u
#define RK_DRIVE 1u  // put Sora at position
#define RK_TURN 2u   // and turn him to yaw
#define RK_HOLD 4u   // KH2's world stands still: RC2 shows a menu of its own (Quick Select)
_Static_assert(offsetof(Bridge, request) == 32, "request offset");
_Static_assert(offsetof(Bridge, reply) == 64, "reply offset");
_Static_assert(offsetof(Bridge, left) == 128, "pad offset");
_Static_assert(offsetof(Bridge, zoom) == 176, "zoom offset");
_Static_assert(offsetof(Bridge, room_number) == 184, "room number offset");
_Static_assert(offsetof(Bridge, room_applied) == 188, "room acknowledgement offset");
_Static_assert(offsetof(Bridge, generation) == 192, "preview offset");
_Static_assert(offsetof(Bridge, groups_on) == 224, "groups offset");
_Static_assert(sizeof(Bridge) == 256, "bridge size");
