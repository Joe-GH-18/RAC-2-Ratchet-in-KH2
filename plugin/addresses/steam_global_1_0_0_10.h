// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// KH2-Lua-Library SteamShared 1.0.0.10, nmc-recomp object layout.
// Only offsets, relative to the main image unless noted otherwise.
#define IMAGE_BYTES 0x02c2b000u
#define IMAGE_TIMESTAMP 0x669e384au
#define IMAGE_CHECKSUM 0x00844ad3u
#define VERSION_RVA 0x660ef4u
#define SIGNATURE_RVA 0x2fb8a2u
#define SIGNATURE 0x43b70f0d74d68541ULL
#define ROOM_RVA 0x717008u
#define CONTROL_RVA 0x2a171e8u
// A mask of reasons to pause: KH2 sets and clears bits with 0x157250 and 0x157260 (ecx: the bit), and reports a pause while
// any is set (0x1572a0). KH2's code uses bits 0, 1, 2 and 12; ours is 30 (read).
#define PAUSE_RVA 0xabb878u
#define PAUSE_OURS (1u << 30)
// Only the active task loop at 0x1503b9, never the teardown at 0x1503f6. The wrapper at
// 0x14fc20 calls 0x14fd60(list, 0, 0). That loop runs tasks with (task[+0x60] & mask) == value.
#define TASK_CALL_RVA 0x1503b9u
#define TASK_GAP_RVA 0x1504c2u
#define TASK_ALL_RVA 0x14fc20u
#define TASK_FILTER_RVA 0x14fd60u
#define FIELD_LIST_RVA 0x716868u  // field object +8 (0x15078f)
#define FIELD_DRAW 2u             // field rendering tasks have flags 3, world updates have 1
// Task 6001 resets the scene queue. Field update normally submits actors at 0x3cc703.
#define RESET_CALL_RVA 0x16fe7du
#define RESET_GAP_RVA 0x170882u
#define RESET_SCENE_RVA 0x187f70u
#define NEXT_ACTOR_RVA 0x3bf4f0u
#define CHILD_ACTOR_RVA 0x3da520u
#define SUBMIT_MODEL_RVA 0x171010u
#define ACTOR_MODEL_OFFSET 0x7b0u
// Pad 0 before KH2 filters it: u64 buttons, then right and left stick as unit x, y, 0 and amount.
#define PAD_RVA 0xbf3270u
#define PAD_RIGHT 0x20u
#define PAD_LEFT 0x30u
#define PAD_BYTES 0x58u
// The pad the game plays with is made each frame from the raw pad this pointer names (read: 0x39bf00, 0x39c720).
#define PAD_SOURCE_RVA 0xbf31e8u
// Bit 1: the next frame's held buttons do not count as pressed. The game clears it.
#define PAD_FLAGS_RVA 0xbf31f0u
// Select, Start, both sticks (16-23) and the pad's type (26 up). Not: confirm, cancel.
// KH2 opens a room's exit only to a Sora who is being steered, so he keeps the left stick (live).
#define PAD_KEPT 0xfffffffffcff0008ull  // Start only: Select opens Ratchet's menu (bridge/guest.py)
// What the right stick is: the camera, or with L2 held the command menu (the user's log: 04... turns to 08... with L2; the
// raw pad's table at 0x5c3420 gives the camera's or the menu's directions by these two).
#define PAD_STICK_CAMERA 0x4000000ull
#define PAD_STICK_MENU 0x8000000ull
#define PAD_TRIANGLE 0x1000u  // KH2's reaction command, RC2's Quick Select
// The reaction command KH2 offers on Triangle: its command id (u16, 0: none), then a byte that is 1 while it is offered,
// and at +6 the handle of the figure offering it (KH2-Lua-Library "React"; live, 04:1a: 0x2af, 1, 0x84a11148).
#define REACTION_RVA 0x2a11162u
#define REACTION_OFFERED_RVA 0x2a11164u
// Active camera index, then eye and target of each 0x80-byte entry (read: 0x19cc80).
#define CAMERA_INDEX_RVA 0xac1838u
#define CAMERA_EYE_RVA 0xac1068u
#define CAMERA_STRIDE 0x80u
// Scene camera of the same index; +0x84 is its projection, x and y zoom at [0] and [5] (read: 0x19c820).
#define SCENE_CAMERA_RVA 0xac1840u
#define SCENE_CAMERA_STRIDE 0x184u
#define SCENE_PROJECTION 0x84u
// Its near plane: depth is 1 - near / distance. Not the same in every room: 4 (recorded: constants of the scene's shaders)
// but 16 in bb00 (live), where 4 put Ratchet four times too far and behind the floor. 4 if what is there is no near plane.
#define SCENE_NEAR 0x74u
#define NEAR_PLANE 4.f
// The graphics singleton (nmc-recomp, GX-BOUNDARY.md and D3D12-SHIM.md).
#define GX_RVA 0x8a0970u
#define GX_DEVICE 0x2e0u
#define GX_QUEUE 0x470u  // the swapchain is made with this one (read: 0x1183b6, live), not with the other at +0x488
#define GX_ROOT 0x478u
#define GX_SIZE 0x548u     // width and height
// KH2 selects a target record at 0x1278bb. Its sample count is at +0xa0 (0x12540d).
#define GX_ACTIVE_TARGET 0x6cu
#define GX_SCENE_TARGET 0x540u
#define GX_SWAP_TARGET 0x660u
#define GX_EXTRA_TARGET 0x7a8u
#define GX_TARGET_STRIDE 0x120u
#define GX_TARGET_SAMPLES 0xa0u
#define GX_LIST_RVA 0x11bb30u  // the open command list: list *(gx *)
// The scene of a camera ends with this call (E8) to SCENE_AFTER. The HUD comes after it (recorded: tests/frame_trace.h).
#define SCENE_END_RVA 0x1a0487u
#define SCENE_AFTER_RVA 0x1aeee0u
#define SCENE_GAP_RVA 0x1a04e1u  // 15 unused bytes (CC) within its reach
#define PLAYER_RVA 0x2a105d0u
#define POSITION_OFFSET 0x670u
// As the game's own setter 0x3b6560 leaves them: sin, 0, cos, angle; the angle to turn to; bit 3 off.
#define ROTATION_OFFSET 0x680u
// Opacity of a figure, the last of its four colour factors at +0x30. 0 takes Sora, keyblade and shadow away (live).
#define OPACITY_OFFSET 0x3cu
#define TURN_TO_OFFSET 0x7a8u
#define OBJECT_FLAGS_OFFSET 0x9b8u
#define EULER_FLAG 8u
#define FIELD_PLAYER_RVA 0x2a11100u
// Handles: 32-bit pointers as on the PS2. Bit 31 set, bits 25-30 index this table of 64 page bases, the rest is added.
// 0x1404ad270 turns one into a pointer (read).
#define HANDLE_PAGES_RVA 0x2b0d720u
// A figure takes a hit: (actor, damage record), for every kind of figure; its first instructions (read, live).
#define HIT_RVA 0x410d60u
// Each figure's first word is the handle of its controller; slot 0xc0 of the controller's table takes a hit:
// (controller, actor, record) (read: thunk 0x14041aa90).
#define RECEIVE_SLOT 0xc0u
// Sora, then the two others of his party: actors (read, live).
#define PARTY_RVA 0x2a111a0u
#define HIT_MOVED 14u
#define HIT_FIRST_BYTES {0x40, 0x53, 0x57, 0x48, 0x83, 0xec, 0x38, 0x44, 0x8b, 0x81, 0x14, 0x0d, 0x00, 0x00}
// Where every hit's HP is taken: (actor, record). Besides HIT_RVA (foes) the player's own way of taking a hit (0x1403d5370,
// a method: no direct caller) and 0x1403d60c0 call it, so KH2's hits on Sora reach it but never HIT_RVA (read; live: the
// HIT_RVA detour saw none while Sora went from 60 to 0 HP in 12:15).
#define DAMAGE_RVA 0x3d3ba0u
// 00battle.bin, a BAR (KH2-Lua-Library SteamShared-1_0_0_10 Btl0Pointer); its entry "atkp" (offset a handle) is the
// attack table: u32 version, u32 count, rows of 0x30 (sub u16, id u16, ...). Read live: version 6, 2713 rows.
#define BTL0_RVA 0x2ae5e58u
#define DAMAGE_MOVED 16u
#define DAMAGE_FIRST_BYTES {0x48, 0x89, 0x74, 0x24, 0x18, 0x57, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b, 0xf1, 0x48, 0x8b, 0xfa}
#define SHEET_OFFSET 0x5c0u
#define SHEET_FIRST 0x2a17290u
#define SHEET_END 0x2a23810u
#define SHEET_STRIDE 0x278u
#define SHEET_MP 0x180u      // MP, then the most MP at +0x184 (read in the test copy: 120, 120)
#define SHEET_MAX_MP 0x184u
// A sheet's figure: its handle (read, live: KH2 gives sheets out from the last; HP at +0, MaxHP at +4).
#define SHEET_OWNER 0x268u
// The room's collision (the map's COCT of BAR type 6, "ID_"), an object made at each room's load (read: 0x1401700c1 on).
// Meshes at +0x10, 0x14 bytes each: +0x10 on (KH2 tests it in every query, 0x140174054), +0x11 group. Their count +0x44.
// KH2 switches groups with 0x1401745e0 (on) and 0x140174440 (off), on this object and its four siblings after it.
#define COLLISION_RVA 0xabd448u
#define COLLISION_MESHES 0x10u
#define COLLISION_COUNT 0x44u
#define MESH_STRIDE 0x14u
#define MESH_ON 0x10u
#define MESH_GROUP 0x11u
// 1 while KH2's own menu (Start: items, abilities, party ...) is open, else 0 (live: Start in bb00). Set through 0x140101f60
// (ecx: on), with 1 by the menu at 0x1402b3775. KH2's pause mask stays 0 meanwhile.
#define MENU_RVA 0x79cee0u
// Its submenus (party, items ...) clear that word. The menu's task object at 0x716a30 (got through 0x140151560) stays
// alive through them: +0xC is 1 from opening to closing (live, bb00: menu and its party page 1, field 0).
#define MENU_TASK_ALIVE_RVA 0x716a3cu

// KH2's 2D widgets (read; ids and places live, 04:1a). A manager holds them in a list: the first at +8, the next one's
// handle at a widget's +8. A widget: +0 class, +0x10 flags, +0x14 id, +0x1c0 and +0x1c4 its place on the 640x448 screen.
// The field's manager is at 0xabcd70. Its ids: 1 and 2 the command menu, 3 Sora's portrait with HP, MP and drive,
// 4 and 5 his two companions. The draw pass 0x140166640 (a task: +0x18 the manager) skips a widget with flag 2 or 0x40.
#define HUD_MANAGER_RVA 0xabcd70u
#define HUD_FIRST 8u
#define HUD_NEXT 8u
#define HUD_FLAGS 0x10u
#define HUD_ID 0x14u
#define HUD_Y 0x1c4u
#define HUD_HIDDEN 2u
// This class draws nothing, it binds the texture sheet the widgets after it use (0x14016adf0): never skipped.
#define HUD_SHEET_CLASS_RVA 0x5b1a40u
// The command menu's rows are 22 apart. The reaction command's own is at 377 - 22 * rows (0x14015d670), the others and
// the title at 388 - 22 * n (live: 300 to 388, the reaction's 289).
#define HUD_ROW 22
#define HUD_REACTION_Y 377
#define HUD_DRAW_RVA 0x166640u
#define HUD_DRAW_MOVED 16u
#define HUD_DRAW_FIRST_BYTES {0x48, 0x8b, 0xc4, 0x48, 0x89, 0x58, 0x08, 0x48, 0x89, 0x70, 0x10, 0x57, 0x48, 0x83, 0xec, 0x40}

// A figure's voice (its handle at figure +0xbb4, the drive's at 0x142a24cc0 +0x58): 0x1403ce580 asks for a line (number
// at +0xc, else -1; the speaking figure's handle at +0x1c), this function starts what was asked, the only one to do so.
#define VOICE_RVA 0x3ce260u
#define VOICE_MOVED 16u
#define VOICE_FIRST_BYTES {0x48, 0x89, 0x74, 0x24, 0x10, 0x57, 0x48, 0x83, 0xec, 0x20, 0x8b, 0x71, 0x0c, 0x48, 0x8b, 0xf9}
#define VOICE_ASKED 0x0cu
#define VOICE_SPEAKER 0x1cu
// Is this figure's HP at a quarter or less? Only the HUD's gauges ask. Sora's starts the alarm (sound 9 of KH2's own,
// 0x1401dcc60) on a yes and stops it (0x1401dcc30) on a no (read).
#define LOW_HP_RVA 0x18e920u
#define LOW_HP_MOVED 15u
#define LOW_HP_FIRST_BYTES {0x48, 0x85, 0xc9, 0x75, 0x03, 0x32, 0xc0, 0xc3, 0x48, 0x8b, 0x89, 0xc0, 0x05, 0x00, 0x00}

// KH2's gauge of a foe's HP (read), made with the HUD; its widgets have id 6. A bar is 200 HP and there are 16 behind the
// first; 0x1403dd440 opens it on Sora's target. Open: (hp, most) -> gauge. Set (no effect) and damage: (gauge, hp).
#define GAUGE_RVA 0xabd260u
#define GAUGE_CLASS_RVA 0x5b21e0u
#define GAUGE_VALUE 0x4b08u
#define GAUGE_MOST 0x4b0cu
#define GAUGE_ACTIVE 0x4b28u  // u8
#define GAUGE_FULL 3400
#define GAUGE_OPEN_RVA 0x183520u
#define GAUGE_OPEN_FIRST_BYTES {0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x57, 0x48, 0x83, 0xec, 0x20}
#define GAUGE_SET_RVA 0x183220u
#define GAUGE_SET_FIRST_BYTES {0x48, 0x83, 0xec, 0x28, 0x8b, 0x81, 0x0c, 0x4b, 0x00, 0x00}
#define GAUGE_DAMAGE_RVA 0x1832a0u
#define GAUGE_DAMAGE_FIRST_BYTES {0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x6c, 0x24, 0x18, 0x48, 0x89, 0x74, 0x24, 0x20, 0x57}
#define GAUGE_CLOSE_RVA 0x1833e0u
#define GAUGE_CLOSE_FIRST_BYTES {0x48, 0x83, 0xec, 0x28, 0xc6, 0x81, 0x28, 0x4b, 0x00, 0x00, 0x00}
// A figure's object entry, a handle at +8 (0x1403b5dc0, read): 00objentry.bin's row, type at +4, name at +8. The types are
// from that table: 3 and 12 are the bosses, 4 the foes.
#define FIGURE_OBJECT 8u
#define OBJECT_TYPE 4u
#define OBJECT_NAME 8u
#define OBJECT_BOSS 3
#define OBJECT_FOE 4
#define OBJECT_LARGE_BOSS 12
#define FIGURE_STATE 0x120u
#define FIGURE_AWAY 0x10080000u  // 0x1403ba720: with either bit KH2 shows no gauge for it

// KH2's save entries (read, plugin/saves.c): lookup by name at 0x140100e50 (index, name) -> entry or -1, from these two.
// Read: (index, dest, name, size) looks the entry up and copies it out. Write: (index, data, name, size) copies it in,
// stamps its times and marks the index dirty. First bytes of both: mov [rsp+8],rbx; mov [rsp+10h],rbp; mov [rsp+18h],rsi.
#define SAVE_READ_RVA 0x100ef0u
#define SAVE_READ_MOVED 16u  // and push rdi
#define SAVE_READ_FIRST_BYTES {0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57}
#define SAVE_WRITE_RVA 0x101590u
#define SAVE_WRITE_MOVED 15u
#define SAVE_WRITE_FIRST_BYTES {0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18}
