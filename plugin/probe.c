// SPDX-License-Identifier: GPL-3.0-or-later
// OpenKH Panacea plugin. Sends pad, camera and Sora's place to the guest. Moves Sora only
// while a live guest asks for it, in the room the guest loaded, and KH2 gives him control.
// Then KH2 itself sees only the right stick and Start (Select opens Ratchet's menu), and Triangle while it offers a
// reaction command: then Sora does it in his own body, and Ratchet goes on from where he ends up.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <math.h>
#include "addresses/steam_global_1_0_0_10.h"
#include "../bridge/protocol.h"
#include "overlay.h"
#include "hits.h"
#include "boss.h"
#include "saves.h"

static unsigned char *image;
static unsigned char quiet[PAD_BYTES];  // the raw pad KH2 sees while Ratchet plays
static volatile Bridge *link;
static FILE *logfile;
static LARGE_INTEGER clock_hz, sent_at;
static double last_ms;
static uint32_t last_tick, last_reply_frame, driven, muted, holds;
static uintptr_t player;  // checked this frame, else 0
static volatile PictureHead *picture_head;
static int log_groups;  // the room's collision groups changed
static uint32_t menu;    // KH2's menu is open
// A reaction command Ratchet started: Sora does it. Since the first Triangle press of it, the last one, and how long
// Sora has stood still since.
static struct { int on; uint16_t id; uint32_t since, press, still, count; float at[3]; } reaction;
#define REACTION_AFTER 30u  // frames after the last press before Ratchet comes back
#define REACTION_STILL 20u  // and Sora must have stood still that long
// Our copy of the last accepted answer. The guest may be writing the next one.
static struct { float p[3], yaw; uint32_t flags; uint8_t world, room; } held;
static int compatible(void) {
    image = (unsigned char *)GetModuleHandleW(NULL);
    const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)image;
    if (!image || dos->e_magic != IMAGE_DOS_SIGNATURE) return 0;
    const IMAGE_NT_HEADERS64 *nt = (const IMAGE_NT_HEADERS64 *)(image + dos->e_lfanew);
    uint64_t marker;
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 ||
        nt->FileHeader.TimeDateStamp != IMAGE_TIMESTAMP ||
        nt->OptionalHeader.SizeOfImage != IMAGE_BYTES || nt->OptionalHeader.CheckSum != IMAGE_CHECKSUM)
        return 0;
    memcpy(&marker, image + SIGNATURE_RVA, sizeof marker);
    return image[VERSION_RVA] == 106 && marker == SIGNATURE;
}

// Which groups of the room's collision KH2 has on: barriers in fights, doors, states of the room.
static void collision_groups(uint64_t *on, uint64_t *seen, uint32_t *meshes) {
    static unsigned char table[4096 * MESH_STRIDE];
    uintptr_t object, first = 0;
    int32_t count = 0;
    SIZE_T n;
    *on = *seen = 0, *meshes = 0;
    memcpy(&object, image + COLLISION_RVA, sizeof object);
    if (!object || !ReadProcessMemory(GetCurrentProcess(), (void *)(object + COLLISION_MESHES), &first, sizeof first, &n)
        || !ReadProcessMemory(GetCurrentProcess(), (void *)(object + COLLISION_COUNT), &count, sizeof count, &n)
        || !first || count <= 0 || count > 4096
        || !ReadProcessMemory(GetCurrentProcess(), (void *)first, table, (SIZE_T)count * MESH_STRIDE, &n)) return;
    for (int32_t i = 0; i < count; ++i) {
        const unsigned group = table[i * MESH_STRIDE + MESH_GROUP];
        if (group > 63) return;
        *seen |= 1ull << group;
        if (table[i * MESH_STRIDE + MESH_ON]) *on |= 1ull << group;
    }
    *meshes = (uint32_t)count;
}

static int position_ok(const float p[3]) {
    for (int i = 0; i < 3; ++i)
        if (!isfinite(p[i]) || fabsf(p[i]) > 1e7f) return 0;
    return 1;
}

// Do not dereference a player pointer during a load or object teardown.
static int player_position(float p[3], float *yaw) {
    player = 0;
    uintptr_t actor, field, sheet;
    memcpy(&actor, image + PLAYER_RVA, sizeof actor);
    memcpy(&field, image + FIELD_PLAYER_RVA, sizeof field);
    if (!actor || actor != field || actor > UINTPTR_MAX - POSITION_OFFSET - 12) return 0;
    SIZE_T n = 0;
    if (!ReadProcessMemory(GetCurrentProcess(), (void *)(actor + SHEET_OFFSET), &sheet, sizeof sheet, &n)
        || n != sizeof sheet || sheet < (uintptr_t)image + SHEET_FIRST
        || sheet >= (uintptr_t)image + SHEET_END
        || (sheet - (uintptr_t)image - SHEET_FIRST) % SHEET_STRIDE != 0) return 0;
    float data[8];  // position, w, rotation
    if (!ReadProcessMemory(GetCurrentProcess(), (void *)(actor + POSITION_OFFSET), data, sizeof data, &n)
        || n != sizeof data || !position_ok(data) || !isfinite(data[7])) return 0;
    memcpy(p, data, 12);
    *yaw = data[7];
    player = actor;
    return 1;
}

static void stick(uint32_t offset, float out[2]) {
    float v[4];
    memcpy(v, image + PAD_RVA + offset, sizeof v);
    for (int i = 0; i < 2; ++i) {
        const float a = v[i] * v[3];
        out[i] = isfinite(a) ? fmaxf(-1, fminf(1, a)) : 0;
    }
}

static int camera(float eye[3], float target[3], float zoom[2]) {
    uint32_t index;
    memcpy(&index, image + CAMERA_INDEX_RVA, sizeof index);
    if (index > 3) return 0;
    const unsigned char *at = image + CAMERA_EYE_RVA + index * CAMERA_STRIDE;
    memcpy(eye, at, 12);
    memcpy(target, at + 16, 12);
    float d = 0;
    for (int i = 0; i < 3; ++i) d += (target[i]-eye[i]) * (target[i]-eye[i]);
    const unsigned char *projection = image + SCENE_CAMERA_RVA + (index & 1) * SCENE_CAMERA_STRIDE + SCENE_PROJECTION;
    memcpy(&zoom[0], projection, 4);
    memcpy(&zoom[1], projection + 20, 4);
    return position_ok(eye) && position_ok(target) && d > 1 && zoom[0] > .01f && zoom[0] < 100 && zoom[1] > .01f && zoom[1] < 100;
}

// The scene camera's near plane, for KH2's depth.
static float near_plane(void) {
    uint32_t index;
    float near_at;
    memcpy(&index, image + CAMERA_INDEX_RVA, sizeof index);
    memcpy(&near_at, image + SCENE_CAMERA_RVA + (index & 1) * SCENE_CAMERA_STRIDE + SCENE_NEAR, sizeof near_at);
    return near_at >= .1f && near_at <= 1000 ? near_at : NEAR_PLANE;
}

// The last answer stays in force for a few frames, so a late guest does not let go of Sora.
static int drive(uint32_t frame) {
    if (!(held.flags & RK_DRIVE) || !player || !last_reply_frame || frame - last_reply_frame > 15
        || link->live_control || link->live_pause || reaction.on
        || held.world != link->live_world || held.room != link->live_room) return 0;
    SIZE_T n;
    if (!WriteProcessMemory(GetCurrentProcess(), (void *)(player + POSITION_OFFSET), held.p, 12, &n)) return 0;
    ++driven;
    uint32_t flags;
    if (held.flags & RK_TURN && ReadProcessMemory(GetCurrentProcess(), (void *)(player + OBJECT_FLAGS_OFFSET),
                                                  &flags, sizeof flags, &n)) {
        const float turn[4] = {sinf(held.yaw), 0, cosf(held.yaw), held.yaw};
        WriteProcessMemory(GetCurrentProcess(), (void *)(player + ROTATION_OFFSET), turn, sizeof turn, &n);
        WriteProcessMemory(GetCurrentProcess(), (void *)(player + TURN_TO_OFFSET), &held.yaw, 4, &n);
        flags &= ~EULER_FLAG;
        WriteProcessMemory(GetCurrentProcess(), (void *)(player + OBJECT_FLAGS_OFFSET), &flags, sizeof flags, &n);
    }
    return 1;
}

static uint32_t pause_mask(void) {
    uint32_t mask;
    memcpy(&mask, image + PAUSE_RVA, sizeof mask);
    return mask;
}

// KH2 pauses for a reason of ours as for its own, while Ratchet's Quick Select is open. Runs on KH2's thread, as its own
// setters do.
static void hold(int on) {
    const uint32_t mask = pause_mask(), want = on ? mask | PAUSE_OURS : mask & ~PAUSE_OURS;
    if (want == mask) return;
    memcpy(image + PAUSE_RVA, &want, sizeof want);
    holds += on;
}

// Point KH2 at a copy of the pad without Ratchet's buttons, or back at the real one. Kept: what KH2 hears besides
// PAD_KEPT; still: the left stick at rest.
static void mute(int on, uint64_t kept, int still) {
    uintptr_t source;
    const uintptr_t real = (uintptr_t)image + PAD_RVA, ours = (uintptr_t)quiet;
    memcpy(&source, image + PAD_SOURCE_RVA, sizeof source);
    if (source != real && source != ours) return;  // not the pad we know
    if (on) {
        uint64_t buttons;
        memcpy(quiet, image + PAD_RVA, sizeof quiet);
        memcpy(&buttons, quiet, sizeof buttons);
        buttons &= PAD_KEPT | kept;
        // L2 is Ratchet's strafe: the right stick stays the camera with it held. In a reaction the pad is all KH2's.
        if (kept != ~0ull && buttons & PAD_STICK_MENU) buttons = (buttons & ~PAD_STICK_MENU) | PAD_STICK_CAMERA;
        memcpy(quiet, &buttons, sizeof buttons);
        if (still) memset(quiet + PAD_LEFT, 0, 16);
        ++muted;
        if (source == real) memcpy(image + PAD_SOURCE_RVA, &ours, sizeof ours);
    } else if (source == ours) {
        uint32_t flags;
        memcpy(&flags, image + PAD_FLAGS_RVA, sizeof flags);
        flags |= 2;
        memcpy(image + PAD_FLAGS_RVA, &flags, sizeof flags);
        memcpy(image + PAD_SOURCE_RVA, &real, sizeof real);
    }
}

// KH2's reaction commands (talk, chests, save points, doors, a boss's moves). While one is offered, Triangle is KH2's,
// not RC2's Quick Select: KH2 hears it and the guest does not, until it is let go. A press while Ratchet plays hands
// Sora to KH2: he is shown and not moved, KH2 hears every button (its texts and menus need them) but no left stick, and
// the guest is told to wait (pause). Once Sora has stood still for a while after the last press, Ratchet goes on where Sora is. Returns what KH2 may hear.
static uint64_t react(uint32_t frame, uint32_t *pad, int playing, int valid, const float p[3]) {
    static uint32_t was;      // the pad last frame
    static int swallowed;     // Triangle is KH2's until it is let go
    uint16_t id;
    memcpy(&id, image + REACTION_RVA, sizeof id);
    const int offered = id && image[REACTION_OFFERED_RVA];
    const int press = *pad & PAD_TRIANGLE && !(was & PAD_TRIANGLE);
    was = *pad;
    if (press && offered && (playing || reaction.on)) {
        if (!reaction.on) {
            reaction.on = 1, reaction.id = id, reaction.since = frame, reaction.still = 0, ++reaction.count;
            memcpy(reaction.at, p, sizeof reaction.at);
            if (logfile) fprintf(logfile, "Reaction %03x on frame %u: Sora does it\n", id, frame);
        }
        reaction.press = frame;
    }
    if (reaction.on) {
        float d = 0;
        for (int i = 0; i < 3; ++i) d += (p[i] - reaction.at[i]) * (p[i] - reaction.at[i]);
        memcpy(reaction.at, p, sizeof reaction.at);
        if (!valid || link->live_control || link->live_pause || d > .25f) reaction.still = 0;
        else ++reaction.still;
        if (!valid || (frame - reaction.press >= REACTION_AFTER && reaction.still >= REACTION_STILL)) {
            reaction.on = 0;
            if (logfile) fprintf(logfile, "Reaction %03x over after %u frames: Ratchet again\n", reaction.id,
                                 frame - reaction.since);
        }
    }
    if (offered || reaction.on) swallowed = 1;
    else if (!(*pad & PAD_TRIANGLE)) swallowed = 0;
    if (swallowed) *pad &= ~PAD_TRIANGLE;
    return reaction.on ? ~0ull : offered ? PAD_TRIANGLE : 0;
}

// A file both sides map, filled with zeros.
static void *shared(const wchar_t *name, DWORD bytes) {
    void *at = NULL;
    HANDLE file = CreateFileW(name, GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) return NULL;
    HANDLE mapping = CreateFileMappingW(file, NULL, PAGE_READWRITE, 0, bytes, NULL);
    CloseHandle(file);
    if (mapping) {
        at = MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, bytes);
        CloseHandle(mapping);
    }
    return at;
}

// Sora is invisible while Ratchet is drawn in his place.
static void hide(int on) {
    static uintptr_t hidden;  // the figure we made invisible
    const float none = 0, full = 1;
    float now;
    SIZE_T n;
    if (hidden && hidden != player) hidden = 0;  // gone with its room
    if (!player || !ReadProcessMemory(GetCurrentProcess(), (void *)(player + OPACITY_OFFSET), &now, 4, &n)) return;
    if (on && now != 0) {
        if (WriteProcessMemory(GetCurrentProcess(), (void *)(player + OPACITY_OFFSET), &none, 4, &n)) hidden = player;
    } else if (!on && hidden) {
        if (now == 0) WriteProcessMemory(GetCurrentProcess(), (void *)(player + OPACITY_OFFSET), &full, 4, &n);
        hidden = 0;
    }
}

static int show;             // Ratchet belongs into the picture
static int visible;          // and was in the last one
static ULONGLONG alive_at;   // KH2 stops calling OnFrame in films
static void (*scene_after)(void);

// The scene can switch MSAA at runtime. The swap chain stays single-sampled.
static unsigned scene_samples(const unsigned char *gx) {
    unsigned index, samples;
    memcpy(&index, gx + GX_ACTIVE_TARGET, sizeof index);
    if (index > 5) return 0;
    const unsigned record = index == 0 ? GX_SCENE_TARGET : index == 5 ? GX_SWAP_TARGET
                          : GX_EXTRA_TARGET + (index - 1) * GX_TARGET_STRIDE;
    memcpy(&samples, gx + record + GX_TARGET_SAMPLES, sizeof samples);
    return samples;
}

// KH2 calls this when its 3D scene is recorded, before the HUD.
static uint32_t scene_ends;  // calls, for the log
static void scene_end(void) {
    ++scene_ends;
    if (show && GetTickCount64() - alive_at < 250) {
        unsigned char *gx = image + GX_RVA;
        Scene scene = {0};
        View view;
        memcpy(&scene.device, gx + GX_DEVICE, 8), memcpy(&scene.queue, gx + GX_QUEUE, 8), memcpy(&scene.root, gx + GX_ROOT, 8);
        memcpy(&scene.width, gx + GX_SIZE, 4), memcpy(&scene.height, gx + GX_SIZE + 4, 4);
        scene.samples = scene_samples(gx);
        if (scene.device && scene.width && scene.height && camera(view.eye, view.target, view.zoom)) {
            view.depth[0] = 1, view.depth[1] = -near_plane();
            scene.list = ((void *(*)(void *))(void *)(image + GX_LIST_RVA))(gx);
            visible = overlay_draw(&scene, &view, link->request);
        }
    }
    scene_after();
}

// While Ratchet plays, RC2's HUD is his: KH2's command menu and Sora's portrait, HP, MP and drive are not drawn. His
// companions stay, and so does the reaction command's row, which tells when Triangle is KH2's. Only the draw pass sees
// the widgets as hidden: their flags are put back after it, so KH2 finds its HUD as it left it.
static int own_hud;            // set by OnFrame: Ratchet plays
static uint32_t hud_skipped;   // widgets in the last pass, for the log
static void (*hud_draw)(void *task);
static int sora_widget(const unsigned char *widget) {
    uintptr_t class;
    uint32_t id;
    int32_t y;
    memcpy(&class, widget, sizeof class), memcpy(&id, widget + HUD_ID, sizeof id);
    if (id < 1 || id > 3 || class == (uintptr_t)image + HUD_SHEET_CLASS_RVA) return 0;
    if (id != 2) return 1;
    memcpy(&y, widget + HUD_Y, sizeof y);
    return (HUD_REACTION_Y - y) % HUD_ROW != 0;
}

static void draw_hud(void *task) {
    static unsigned char *hidden[256];
    unsigned count = 0;
    uintptr_t manager;
    memcpy(&manager, (unsigned char *)task + 0x18, sizeof manager);
    if (own_hud && manager == (uintptr_t)image + HUD_MANAGER_RVA && GetTickCount64() - alive_at < 250) {
        unsigned char *widget;
        memcpy(&widget, (unsigned char *)manager + HUD_FIRST, sizeof widget);
        for (unsigned seen = 0; widget && seen < 4096 && count < 256; ++seen) {
            uint32_t flags, next;
            memcpy(&flags, widget + HUD_FLAGS, sizeof flags), memcpy(&next, widget + HUD_NEXT, sizeof next);
            if (!(flags & HUD_HIDDEN) && sora_widget(widget)) {
                flags |= HUD_HIDDEN;
                memcpy(widget + HUD_FLAGS, &flags, sizeof flags);
                hidden[count++] = widget;
            }
            widget = (unsigned char *)kh2_pointer(next);
        }
    }
    hud_skipped = count;
    hud_draw(task);
    while (count) {
        uint32_t flags;
        unsigned char *widget = hidden[--count];
        memcpy(&flags, widget + HUD_FLAGS, sizeof flags);
        flags &= ~HUD_HIDDEN;
        memcpy(widget + HUD_FLAGS, &flags, sizeof flags);
    }
}

static void hud_start(void) {
    static const unsigned char first[HUD_DRAW_MOVED] = HUD_DRAW_FIRST_BYTES;
    hud_draw = (void (*)(void *))detour_at(HUD_DRAW_RVA, first, HUD_DRAW_MOVED, (const void *)draw_hud);
    fprintf(logfile, "KH2's HUD: %s\n", hud_draw ? "Sora's part is hidden while Ratchet plays" : "not as expected, it stays");
}

// While Ratchet plays Sora says nothing, and the low HP alarm is quiet: Ratchet has his own voice, and RC2 no alarm.
// Everyone else keeps their voice.
static uint32_t lines_dropped;  // Sora's, for the log
static void (*original_voice)(unsigned char *voice);
static uint8_t (*original_low_hp)(uintptr_t figure);
static int sora_quiet(uintptr_t figure) {
    uintptr_t sora;
    memcpy(&sora, image + PARTY_RVA, sizeof sora);
    return own_hud && sora && figure == sora && GetTickCount64() - alive_at < 250;
}
static void voice(unsigned char *voice) {
    int32_t asked;
    uint32_t speaker;
    memcpy(&asked, voice + VOICE_ASKED, sizeof asked), memcpy(&speaker, voice + VOICE_SPEAKER, sizeof speaker);
    if (asked >= 0 && sora_quiet(kh2_pointer(speaker))) {
        asked = -1, ++lines_dropped;
        memcpy(voice + VOICE_ASKED, &asked, sizeof asked);
    }
    original_voice(voice);
}
static uint8_t low_hp(uintptr_t figure) { return sora_quiet(figure) ? 0 : original_low_hp(figure); }
static void quiet_start(void) {
    static const unsigned char voice_first[VOICE_MOVED] = VOICE_FIRST_BYTES, low_first[LOW_HP_MOVED] = LOW_HP_FIRST_BYTES;
    original_voice = (void (*)(unsigned char *))detour_at(VOICE_RVA, voice_first, VOICE_MOVED, (const void *)voice);
    original_low_hp = (uint8_t (*)(uintptr_t))detour_at(LOW_HP_RVA, low_first, LOW_HP_MOVED, (const void *)low_hp);
    fprintf(logfile, "Sora's voice: %s, low HP alarm: %s\n", original_voice ? "quiet while Ratchet plays" : "not as expected, it stays",
            original_low_hp ? "quiet while Ratchet plays" : "not as expected, it stays");
}

// The reason mask alone does not stop the field. During a guest menu keep the
// drawing tasks running so the world and the interactive RC2 wheel remain visible.
// KH2's other lists (including input), its menus and teardown run normally.
static unsigned field_filter(void *list) {
    void *field;
    memcpy(&field, image + FIELD_LIST_RVA, sizeof field);
    return list && list == field && pause_mask() == PAUSE_OURS && !menu ? FIELD_DRAW : 0;
}

// Field updates normally submit the models too. Resubmit their existing poses
// after the queue reset, without ticking AI, combat, physics or animation.
// KH2 submits attached models recursively. Only submit each root once.
static int frozen_field;
static void reset_scene(void *scene) {
    typedef void (*SceneOp)(void *);
    ((SceneOp)(void *)(image + RESET_SCENE_RVA))(scene);
    if (!frozen_field) return;
    unsigned char *(*next)(void *) = (void *)(image + NEXT_ACTOR_RVA);
    uint8_t (*child)(void *) = (void *)(image + CHILD_ACTOR_RVA);
    SceneOp submit = (void *)(image + SUBMIT_MODEL_RVA);
    for (unsigned char *actor = next(NULL); actor; actor = next(actor)) {
        void *model;
        memcpy(&model, actor + ACTOR_MODEL_OFFSET, sizeof model);
        if (model && !child(actor)) submit(actor + ACTOR_MODEL_OFFSET);
    }
}

static void run_tasks(void *list) {
    const unsigned filter = field_filter(list);
    typedef void (*Dispatch)(void *, unsigned, unsigned);
    const int outer = frozen_field;
    frozen_field = filter != 0;
    ((Dispatch)(void *)(image + TASK_FILTER_RVA))(list, filter, filter);
    frozen_field = outer;
}

// Route one known call through a nearby unused gap. Leave both alone on any mismatch.
static int redirect_call(unsigned site, unsigned target, unsigned space, uintptr_t to) {
    unsigned char *call = image + site, *gap = image + space;
    const int32_t was = (int32_t)target - (int32_t)(site + 5), now = (int32_t)space - (int32_t)(site + 5);
    if (call[0] != 0xe8 || memcmp(call + 1, &was, 4)) return 0;
    for (int i = 0; i < 14; ++i) if (gap[i] != 0xcc) return 0;
    DWORD old;
    if (!VirtualProtect(call, space + 14 - site, PAGE_EXECUTE_READWRITE, &old)) return 0;
    const unsigned char jump[6] = {0xff, 0x25};  // jmp [next 8 bytes]
    memcpy(gap, jump, 6), memcpy(gap + 6, &to, 8);
    MemoryBarrier();
    memcpy(call + 1, &now, 4);
    VirtualProtect(call, space + 14 - site, old, &old);
    FlushInstructionCache(GetCurrentProcess(), call, space + 14 - site);
    return 1;
}

static void enter_scene(void) {
    static int done;
    if (done) return;
    done = 1;
    scene_after = (void (*)(void))(void *)(image + SCENE_AFTER_RVA);
    if (!redirect_call(SCENE_END_RVA, SCENE_AFTER_RVA, SCENE_GAP_RVA, (uintptr_t)scene_end))
        fputs("KH2's drawing is not as expected. Ratchet cannot be shown.\n", logfile);
    if (!redirect_call(RESET_CALL_RVA, RESET_SCENE_RVA, RESET_GAP_RVA, (uintptr_t)reset_scene))
        fputs("Unexpected scene reset. Frozen characters may be hidden.\n", logfile);
    const unsigned char wrapper[] = {0x45, 0x33, 0xc0, 0x33, 0xd2, 0xe9};
    const int32_t dispatch = TASK_FILTER_RVA - (TASK_ALL_RVA + 10);
    if (memcmp(image + TASK_ALL_RVA, wrapper, sizeof wrapper) || memcmp(image + TASK_ALL_RVA + 6, &dispatch, 4)
        || !redirect_call(TASK_CALL_RVA, TASK_ALL_RVA, TASK_GAP_RVA, (uintptr_t)run_tasks))
        fputs("Unexpected field scheduler. Quick Select cannot stop the world.\n", logfile);
}

// For finding things in KH2 from outside (tools/kh2/peek.py): `ratchet.peek` beside the game asks for memory, one
// "r|a ADDRESS LENGTH" (hex; r: from the image's start, a: absolute) a line. Each part goes into `ratchet.peek.out` as
// address and length (u64 each), a u64 that is 1 when it could be read, then its bytes. The request is then deleted.
static void peek(uint32_t frame) {
    if (frame % 30 || GetFileAttributesA("ratchet.peek") == INVALID_FILE_ATTRIBUTES) return;
    FILE *in = fopen("ratchet.peek", "r"), *out = in ? fopen("ratchet.peek.part", "wb") : NULL;
    char kind;
    unsigned long long at, bytes;
    static unsigned char data[1 << 20];
    while (out && fscanf(in, " %c %llx %llx", &kind, &at, &bytes) == 3) {
        if (kind == 'r') at += (uintptr_t)image;
        if (bytes > sizeof data) bytes = sizeof data;
        SIZE_T n = 0;
        const unsigned long long ok = ReadProcessMemory(GetCurrentProcess(), (void *)(uintptr_t)at, data, bytes, &n) && n == bytes;
        if (!ok) memset(data, 0, bytes);
        fwrite(&at, 8, 1, out), fwrite(&bytes, 8, 1, out), fwrite(&ok, 8, 1, out), fwrite(data, 1, bytes, out);
    }
    if (in) fclose(in);
    if (out) fclose(out), MoveFileExA("ratchet.peek.part", "ratchet.peek.out", MOVEFILE_REPLACE_EXISTING);
    DeleteFileA("ratchet.peek");
}

// For tests: `ratchet.press` with "BUTTONS FRAMES" (hex, decimal) adds those pad buttons (as in `buttons`, Square 8000)
// to what the guest is sent for that many frames: for a button the keyboard has none for.
static uint32_t pressed, press_left;
static void press_request(uint32_t frame) {
    if (frame % 10 || GetFileAttributesA("ratchet.press") == INVALID_FILE_ATTRIBUTES) return;
    FILE *in = fopen("ratchet.press", "r");
    unsigned buttons = 0, frames = 0;
    if (in && fscanf(in, "%x %u", &buttons, &frames) == 2) pressed = buttons, press_left = frames;
    if (in) fclose(in);
    DeleteFileA("ratchet.press");
}

// For trying hits by hand: `ratchet.hit` with "HANDLE DAMAGE" (hex, decimal) gives that figure Ratchet's hit;
// "HANDLE DAMAGE PUSH LIFT" the wrench's, with that knockback from then on.
static void hit_request(uint32_t frame) {
    if (frame % 30 || GetFileAttributesA("ratchet.hit") == INVALID_FILE_ATTRIBUTES) return;
    FILE *in = fopen("ratchet.hit", "r");
    unsigned victim = 0;
    int damage = 0, push = 0, lift = 0;
    const int read = in ? fscanf(in, "%x %d %d %d", &victim, &damage, &push, &lift) : 0;
    if (read == 4) hits_heavy[0] = (int16_t)push, hits_heavy[1] = (int16_t)lift;
    if (read >= 2 && logfile)
        fprintf(logfile, "Hit by hand on %08x for %d: %s\n", victim, damage, hits_give(victim, damage, 0, 1, read == 4 ? RP_HIT_HEAVY : RP_HIT_LIGHT) ? "given" : "not given"), fflush(logfile);
    if (in) fclose(in);
    DeleteFileA("ratchet.hit");
}

// Also for finding things: `ratchet.watch` with an absolute address (hex) puts a hardware write watch on its 4 bytes, on
// KH2's main thread. Each write is logged with the code that made it and the return addresses on the stack. "0" ends it.
static LONG CALLBACK watched_write(EXCEPTION_POINTERS *e) {
    static int told;
    if (e->ExceptionRecord->ExceptionCode != EXCEPTION_SINGLE_STEP || !(e->ContextRecord->Dr6 & 1)) return EXCEPTION_CONTINUE_SEARCH;
    e->ContextRecord->Dr6 = 0;
    if (told++ < 40 && logfile) {
        const uintptr_t base = (uintptr_t)image, *stack = (const uintptr_t *)e->ContextRecord->Rsp;
        uint32_t value = 0;
        SIZE_T n;
        ReadProcessMemory(GetCurrentProcess(), (void *)e->ContextRecord->Dr0, &value, 4, &n);
        fprintf(logfile, "Watch: now %d after rip=%llx, called from", (int)value, (unsigned long long)(e->ContextRecord->Rip - base + 0x140000000));
        for (int i = 0, found = 0; i < 256 && found < 8; ++i) {
            uintptr_t v;
            if (!ReadProcessMemory(GetCurrentProcess(), stack + i, &v, sizeof v, &n)) break;
            if (v > base + 0x1000 && v < base + 0x700000) fprintf(logfile, " %llx", (unsigned long long)(v - base + 0x140000000)), ++found;
        }
        fputc('\n', logfile), fflush(logfile);
    }
    return EXCEPTION_CONTINUE_EXECUTION;
}

static void watch_request(uint32_t frame) {
    static void *handler;
    if (frame % 30 || GetFileAttributesA("ratchet.watch") == INVALID_FILE_ATTRIBUTES) return;
    FILE *in = fopen("ratchet.watch", "r");
    unsigned long long at = 0;
    if (in) fscanf(in, "%llx", &at), fclose(in);
    DeleteFileA("ratchet.watch");
    if (!handler) handler = AddVectoredExceptionHandler(1, watched_write);
    CONTEXT c = {.ContextFlags = CONTEXT_DEBUG_REGISTERS};
    GetThreadContext(GetCurrentThread(), &c);
    c.Dr0 = at, c.Dr6 = 0, c.Dr7 = at ? (1 | 1u << 16 | 3u << 18) : 0;  // local 0, on writes, 4 bytes
    const BOOL ok = SetThreadContext(GetCurrentThread(), &c);
    fprintf(logfile, "Watch: %llx %s\n", at, ok ? "set" : "refused"), fflush(logfile);
}

__declspec(dllexport) void OnInit(const wchar_t *folder) {
    (void)folder;
    logfile = fopen("ratchet-host.log", "w");
    if (!logfile) return;
    if (!compatible()) {
        fputs("Unsupported KH2 build. Disabled.\n", logfile);
        fclose(logfile);
        return;
    }
    link = shared(L"ratchet.bridge", sizeof(Bridge));
    if (!link) {
        fprintf(logfile, "Mapping failed: %lu\n", GetLastError());
        fclose(logfile);
        return;
    }
    QueryPerformanceFrequency(&clock_hz);
    memset((void *)link, 0, sizeof *link);
    link->version = RK_VERSION;
    link->bytes = sizeof *link;
    link->pid = GetCurrentProcessId();
    // In memory under Linux, so a picture a frame is never written to disk.
    wchar_t name[MAX_PATH];
    const DWORD named = GetEnvironmentVariableW(L"RATCHET_PICTURE", name, MAX_PATH);  // the tests' own file
    volatile PictureHead *head = picture_head = shared(named && named < MAX_PATH ? name : L"Z:\\dev\\shm\\ratchet.picture", RP_BYTES);
    if (!head) head = picture_head = shared(L"ratchet.picture", RP_BYTES);
    if (head) {
        head->version = RP_VERSION, head->bytes = RP_BYTES, head->size = RP_WIDTH << 16 | RP_HEIGHT, head->pid = link->pid;
        MemoryBarrier();
        head->magic = RP_MAGIC;
        overlay_start(head, logfile);
    } else {
        fprintf(logfile, "No picture file: %lu\n", GetLastError());
    }
    MemoryBarrier();
    link->magic = RK_MAGIC;
    fprintf(logfile, "KH2 Steam Global 1.0.0.10 OnInit pid=%u protocol=%u\n", link->pid, RK_VERSION);
    fprintf(logfile, "Hits: %s\n", hits_start(image, logfile) ? "watched" : "not found, Ratchet cannot hurt anyone");
    saves_start(image, logfile);
    hud_start();
    quiet_start();
    boss_start(image, logfile);
    fflush(logfile);
}

__declspec(dllexport) void OnFrame(void) {
    if (!link) return;
    enter_scene();
    const uint32_t frame = ++link->frame;
    peek(frame);
    watch_request(frame);
    hit_request(frame);
    press_request(frame);
    float p[3] = {0}, yaw = 0;
    uint32_t pad;
    memcpy(&pad, image + PAD_RVA, sizeof pad);
    if (press_left) pad |= pressed, --press_left;
    int valid = player_position(p, &yaw);
    if (image[ROOM_RVA] >= 19) player = 0, valid = 0;
    static int was_playing, stayed;
    const uint64_t kh2_hears = react(frame, &pad, was_playing, valid, p);
    const int changed = link->live_world != image[ROOM_RVA] || link->live_room != image[ROOM_RVA+1]
        || link->live_valid != (unsigned)valid || link->live_control != image[CONTROL_RVA];
    ++link->generation;
    MemoryBarrier();
    link->live_frame = frame;
    link->live_world = image[ROOM_RVA];
    link->live_room = image[ROOM_RVA+1];
    link->live_control = image[CONTROL_RVA];
    // KH2's own pauses and its menu: Ratchet stands still and KH2 gets the whole pad. While our pause RC2 must go on.
    uint32_t menu_task;
    memcpy(&menu, image + MENU_RVA, sizeof menu);
    memcpy(&menu_task, image + MENU_TASK_ALIVE_RVA, sizeof menu_task);
    menu = menu || menu_task;
    link->live_pause = (pause_mask() & ~PAUSE_OURS) != 0 || menu != 0;
    link->live_buttons = pad;
    link->live_valid = valid;
    for (int i = 0; i < 3; ++i) link->live_player[i] = valid ? p[i] : 0;
    static uint64_t groups_on, groups_seen;
    static uint32_t meshes;
    if (frame % 6 == 0 || changed) {
        const uint64_t was = groups_on;
        collision_groups(&groups_on, &groups_seen, &meshes);
        if (was != groups_on) log_groups = 1;
    }
    link->groups_on = valid ? groups_on : 0;
    link->groups_seen = valid ? groups_seen : 0;
    link->meshes = valid ? meshes : 0;
    MemoryBarrier();
    ++link->generation;
    const uint32_t seq = link->request;
    const uint32_t reply = link->reply;
    int log_now = changed || frame == 1 || frame % 120 == 0 || log_groups;
    if (log_groups && logfile)
        fprintf(logfile, "Collision groups on %016llx of %016llx, %u meshes\n", (unsigned long long)link->groups_on,
                (unsigned long long)link->groups_seen, link->meshes);
    log_groups = 0;
    if (seq != reply) {
        ++link->missed;
    } else {
        MemoryBarrier();
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        if (seq) {
            const float p[] = {link->position[0], link->position[1], link->position[2]};
            if (link->tick > last_tick && position_ok(p) && isfinite(link->yaw)) {
                last_tick = link->tick;
                last_reply_frame = frame;
                memcpy(held.p, p, sizeof held.p);
                held.yaw = link->yaw;
                held.flags = link->flags;
                held.world = link->for_world;
                held.room = link->for_room;
                last_ms = 1000.0 * (now.QuadPart - sent_at.QuadPart) / clock_hz.QuadPart;
                if (++link->accepted == 1) log_now = 1;
            } else {
                ++link->invalid;
            }
        }
        link->sent_frame = frame;
        link->world = link->live_world;
        link->room = link->live_room;
        link->control = link->live_control;
        link->pause = link->live_pause || reaction.on;  // Ratchet waits while Sora does a reaction command
        link->buttons = pad;
        float left[2], right[2], eye[3] = {0}, target[3] = {0}, zoom[2] = {0};
        stick(PAD_LEFT, left);
        stick(PAD_RIGHT, right);
        link->camera_valid = camera(eye, target, zoom);
        for (int i = 0; i < 2; ++i) link->left[i] = left[i], link->right[i] = right[i], link->zoom[i] = zoom[i];
        for (int i = 0; i < 3; ++i) link->eye[i] = eye[i], link->target[i] = target[i];
        link->player_yaw = yaw;
        link->player_valid = valid;
        for (int i = 0; i < 3; ++i) link->player[i] = link->live_player[i];
        sent_at = now;
        MemoryBarrier();
        link->request = seq + 1;
    }
    const int playing = drive(frame);
    // Ratchet stays in the picture, standing, while KH2's menu is open over the room he was playing in.
    stayed = menu && (stayed || was_playing);
    was_playing = playing;
    const int selecting = playing && (held.flags & RK_HOLD);
    hold(selecting);
    hits_frame(picture_head, playing && !link->live_pause);
    boss_frame(picture_head, valid && !link->live_control && !link->live_pause && !menu);
    if (picture_head) saves_frame(picture_head, link->live_world != 0xff);
    mute(playing || reaction.on, kh2_hears, reaction.on || selecting);
    hide((playing || stayed) && visible);
    own_hud = playing || stayed;
    show = playing || stayed, visible = 0, alive_at = GetTickCount64();
    if (log_now) {
        uint32_t drawn, uploaded, failed, shadows;
        overlay_numbers(&drawn, &uploaded, &failed, &shadows);
        fprintf(logfile, "OnFrame=%u area=%02x:%02x control=%u pause=%u actor=%u xyz=%.2f,%.2f,%.2f ack=%u missed=%u invalid=%u tick=%u observed_ms=%.2f "
            "driven=%u muted=%u yaw=%.3f buttons=%08x pictures=%u/%u/%u shadows=%u holds=%u foes=%u hits=%u/%u unit=%d scenes=%u reactions=%u hud=%u lines=%u%s\n",
            frame, link->live_world, link->live_room, link->live_control, link->live_pause, link->live_valid,
            link->live_player[0], link->live_player[1], link->live_player[2],
            link->accepted, link->missed, link->invalid, last_tick, last_ms, driven, muted, yaw, pad,
            drawn, uploaded, failed, shadows, holds, picture_head ? picture_head->foes : 0, hits_count(), hits_dropped(), hits_unit(), scene_ends,
            reaction.count, hud_skipped, lines_dropped, reaction.on ? " (Sora reacts)" : "");
        fflush(logfile);
    }
}
