// SPDX-License-Identifier: GPL-3.0-or-later
// Runs plugin/probe.c against a made-up KH2 image. tests/plugin_test.sh builds and starts it under Wine.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
static unsigned char *fake;
static HMODULE fake_module(void) { return (HMODULE)fake; }
#define GetModuleHandleW(name) fake_module()
#include "../plugin/probe.c"
#undef GetModuleHandleW

static int failed;
static void check(const char *name, int ok) {
    printf("%s  %s\n", ok ? "ok  " : "FAIL", name);
    failed |= !ok;
}
static void put(uint32_t rva, const void *v, size_t n) { memcpy(fake + rva, v, n); }
#define PUT(rva, type, ...) do { const type v_[] = {__VA_ARGS__}; put(rva, v_, sizeof v_); } while (0)
#define PUT_AT(at, type, ...) do { const type v_[] = {__VA_ARGS__}; memcpy((at), v_, sizeof v_); } while (0)

static unsigned char actor[0x1000];
static float *at = (float *)(actor + POSITION_OFFSET), *turn = (float *)(actor + ROTATION_OFFSET);
static uint32_t *object_flags = (uint32_t *)(actor + OBJECT_FLAGS_OFFSET);

static void sora(float x) {
    at[0] = x, at[1] = -5, at[2] = 7, at[3] = 1;
    turn[0] = .1f, turn[1] = .2f, turn[2] = .3f, turn[3] = .5f;
    *object_flags = 0x18;
}
static void answer(float x, float yaw, uint32_t flags, int world, int room) {
    link->tick = link->tick + 1;
    link->position[0] = x, link->position[1] = -50, link->position[2] = 60, link->yaw = yaw;
    link->flags = flags, link->for_world = (uint8_t)world, link->for_room = (uint8_t)room;
    link->reply = link->request;
}
static int untouched(float x) { return at[0] == x && at[1] == -5 && at[2] == 7 && turn[3] == .5f; }
// What KH2's pad update (0x39c720) would read.
static const unsigned char *source(void) { const unsigned char *p; memcpy(&p, fake + PAD_SOURCE_RVA, 8); return p; }
static int hears_all(void) { return source() == fake + PAD_RVA; }
static int hears(uint64_t buttons, float left, float right) {
    uint64_t b; float l[4], r[4];
    memcpy(&b, source(), 8), memcpy(l, source() + PAD_LEFT, 16), memcpy(r, source() + PAD_RIGHT, 16);
    return b == buttons && l[3] == left && r[3] == right && source()[0x4c] == 1;
}

// Figures behind KH2 handles: a page on a 32 MB boundary, as the handle's page base is or'd in.
static unsigned char *figures(void) {
    unsigned char *wide = VirtualAlloc(NULL, 0x4000000, MEM_RESERVE, PAGE_NOACCESS);
    const uintptr_t aligned = ((uintptr_t)wide + 0x1ffffff) & ~(uintptr_t)0x1ffffff;
    VirtualFree(wide, 0, MEM_RELEASE);
    return VirtualAlloc((void *)aligned, 0x100000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
}
static uint32_t handle(uint32_t offset) { return 0x80000000u | 5u << 25 | offset; }
// A figure's own way of taking a hit (its controller's method RECEIVE_SLOT).
static int receives;
static unsigned char last_record[0x60], *last_actor, *last_controller;
static uintptr_t received(void *controller, void *figure, void *record) {
    ++receives, last_controller = controller, last_actor = figure;
    memcpy(last_record, record, sizeof last_record);
    return 0;
}

// What KH2's HUD pass would draw: the widgets of the manager's list with neither flag 2 nor 0x40.
static unsigned char *widgets;
static unsigned drawn_widgets;
static void hud_pass(void) {
    drawn_widgets = 0;
    for (int i = 0; i < 8; ++i) {
        uint32_t flags;
        memcpy(&flags, widgets + 0x200 * i + HUD_FLAGS, 4);
        if (!(flags & 0x42)) drawn_widgets |= 1u << i;
    }
}

// KH2's own ways behind the two quieted functions: the line that started, and a figure's HP at a quarter or less.
static int32_t line_started;
static void voice_starts(const unsigned char *voice) { memcpy(&line_started, voice + VOICE_ASKED, 4); }

// KH2's foe gauge: its four functions, as they change its numbers.
static unsigned char gauge[0x4b30];
static int gauge_opens, gauge_damages, gauge_sets, gauge_closes;
static int32_t gauge_at(unsigned at) { int32_t v; memcpy(&v, gauge + at, 4); return v; }
static uintptr_t gauge_open(int32_t hp, int32_t most) {
    ++gauge_opens, memcpy(gauge + GAUGE_VALUE, &hp, 4), memcpy(gauge + GAUGE_MOST, &most, 4), gauge[GAUGE_ACTIVE] = 1;
    return (uintptr_t)gauge;
}
static void gauge_set(uintptr_t g, int32_t hp) { ++gauge_sets, memcpy((unsigned char *)g + GAUGE_VALUE, &hp, 4); }
static void gauge_damage(uintptr_t g, int32_t hp) { ++gauge_damages, memcpy((unsigned char *)g + GAUGE_VALUE, &hp, 4); }
static void gauge_close(uintptr_t g) { ++gauge_closes, ((unsigned char *)g)[GAUGE_ACTIVE] = 0; }

int main(void) {
    fake = VirtualAlloc(NULL, IMAGE_BYTES, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    // The swap chain is 1x even when the current 3D scene is 8x. KH2 can change both
    // the selected target and the sample count in a target record between two frames.
    const unsigned char *gx = fake + GX_RVA;
    PUT(GX_RVA + 0x700, unsigned, 1);
    PUT(GX_RVA + 0x5e0, unsigned, 8);
    check("8x scene, single-sample swap chain", scene_samples(gx) == 8);
    PUT(GX_RVA + 0x5e0, unsigned, 2);
    check("scene switched to 2x", scene_samples(gx) == 2);
    PUT(GX_RVA + 0x6c, unsigned, 2);
    PUT(GX_RVA + 0x968, unsigned, 4);
    check("4x secondary target", scene_samples(gx) == 4);
    PUT(GX_RVA + 0x6c, unsigned, 5);
    check("swap chain selected", scene_samples(gx) == 1);
    PUT(GX_RVA + 0x6c, unsigned, 6);
    check("unknown render target", !scene_samples(gx));
    PUT(GX_RVA + 0x6c, unsigned, 0);
    IMAGE_DOS_HEADER *dos = (IMAGE_DOS_HEADER *)fake;
    dos->e_magic = IMAGE_DOS_SIGNATURE, dos->e_lfanew = 0x100;
    IMAGE_NT_HEADERS64 *nt = (IMAGE_NT_HEADERS64 *)(fake + 0x100);
    nt->Signature = IMAGE_NT_SIGNATURE, nt->FileHeader.Machine = IMAGE_FILE_MACHINE_AMD64;
    nt->FileHeader.TimeDateStamp = IMAGE_TIMESTAMP, nt->OptionalHeader.SizeOfImage = IMAGE_BYTES;
    nt->OptionalHeader.CheckSum = IMAGE_CHECKSUM;
    fake[VERSION_RVA] = 106;
    PUT(SIGNATURE_RVA, uint64_t, SIGNATURE);
    fake[ROOM_RVA] = 12, fake[ROOM_RVA + 1] = 5;
    uintptr_t a = (uintptr_t)actor, sheet = (uintptr_t)fake + SHEET_FIRST + SHEET_STRIDE;
    put(PLAYER_RVA, &a, 8), put(FIELD_PLAYER_RVA, &a, 8);
    memcpy(actor + SHEET_OFFSET, &sheet, 8);
    PUT(PAD_RVA, uint64_t, 0x4010);
    PUT(PAD_RVA + 0x4c, uint32_t, 1);
    PUT(PAD_SOURCE_RVA, uintptr_t, (uintptr_t)fake + PAD_RVA);
    PUT(PAD_RVA + PAD_LEFT, float, .6f, -.8f, 0, .5f);
    PUT(PAD_RVA + PAD_RIGHT, float, 1, 0, 0, 1);
    PUT(CAMERA_INDEX_RVA, uint32_t, 1);
    PUT(CAMERA_EYE_RVA + CAMERA_STRIDE, float, 10, 20, 30, 1, 400, 50, 60, 1);
    PUT(SCENE_CAMERA_RVA + SCENE_CAMERA_STRIDE + SCENE_PROJECTION, float, .8f, 0, 0, 0, 0, 1.4f);
    // The end of the scene, then a return. What it calls counts.
    PUT(SCENE_END_RVA - 4, uint8_t, 0x48, 0x83, 0xec, 0x28, 0xe8);
    PUT(SCENE_END_RVA + 1, int32_t, SCENE_AFTER_RVA - SCENE_END_RVA - 5);
    PUT(SCENE_END_RVA + 5, uint8_t, 0x48, 0x83, 0xc4, 0x28, 0xc3);
    memset(fake + SCENE_GAP_RVA, 0xcc, 15);
    PUT(SCENE_AFTER_RVA, uint8_t, 0xff, 0x05, 0xfa, 0x0f, 0, 0, 0xc3);  // ++ 0x1000 further
    const uint32_t *scenes = (uint32_t *)(fake + SCENE_AFTER_RVA + 0x1000);
    void (*const end)(void) = (void (*)(void))(void *)(fake + SCENE_END_RVA - 4);

    // A field and a different list. The fake scheduler records the mask and
    // value it was asked for, through the same call used by KH2's active loop.
    uint32_t field[2] = {0}, other[2] = {123, 123};
    PUT(FIELD_LIST_RVA, uintptr_t, (uintptr_t)field);
    PUT(TASK_CALL_RVA - 4, uint8_t, 0x48, 0x83, 0xec, 0x28, 0xe8);
    PUT(TASK_CALL_RVA + 1, int32_t, TASK_ALL_RVA - TASK_CALL_RVA - 5);
    PUT(TASK_CALL_RVA + 5, uint8_t, 0x48, 0x83, 0xc4, 0x28, 0xc3);
    memset(fake + TASK_GAP_RVA, 0xcc, 14);
    PUT(TASK_ALL_RVA, uint8_t, 0x45, 0x33, 0xc0, 0x33, 0xd2, 0xe9);
    PUT(TASK_ALL_RVA + 6, int32_t, TASK_FILTER_RVA - TASK_ALL_RVA - 10);
    PUT(TASK_FILTER_RVA, uint8_t, 0x89, 0x11, 0x44, 0x89, 0x41, 0x04, 0xc3);
    // Tail-call a mock of task 6001. One detached actor with a model.
    PUT(TASK_FILTER_RVA + 6, uint8_t, 0xe9);
    PUT(TASK_FILTER_RVA + 7, int32_t, RESET_CALL_RVA - 4 - TASK_FILTER_RVA - 11);
    PUT(RESET_CALL_RVA - 4, uint8_t, 0x48, 0x83, 0xec, 0x28, 0xe8);
    PUT(RESET_CALL_RVA + 1, int32_t, RESET_SCENE_RVA - RESET_CALL_RVA - 5);
    PUT(RESET_CALL_RVA + 5, uint8_t, 0x48, 0x83, 0xc4, 0x28, 0xc3);
    memset(fake + RESET_GAP_RVA, 0xcc, 14);
    PUT(RESET_SCENE_RVA, uint8_t, 0xc3);
    PUT(NEXT_ACTOR_RVA, uint8_t, 0x31, 0xc0, 0x48, 0x85, 0xc9, 0x75, 0x0a, 0x48, 0xb8);
    PUT(NEXT_ACTOR_RVA + 9, uintptr_t, (uintptr_t)actor);
    PUT(NEXT_ACTOR_RVA + 17, uint8_t, 0xc3);
    PUT_AT(actor + ACTOR_MODEL_OFFSET, uintptr_t, (uintptr_t)actor);
    PUT(CHILD_ACTOR_RVA, uint8_t, 0x31, 0xc0, 0xc3);
    PUT(SUBMIT_MODEL_RVA, uint8_t, 0xff, 0x05, 0xfa, 0x0f, 0, 0, 0xc3);
    const uint32_t *submits = (uint32_t *)(fake + SUBMIT_MODEL_RVA + 0x1000);
    void (*dispatch)(void *) = (void (*)(void *))(void *)(fake + TASK_CALL_RVA - 4);

    // KH2's HUD pass: its first bytes, then a call of hud_pass and its epilogue (what KH2 has after them differs).
    static const unsigned char hud_first[] = HUD_DRAW_FIRST_BYTES, hud_rest[] = {
        0xff, 0xd0, 0x48, 0x8b, 0x5c, 0x24, 0x50, 0x48, 0x8b, 0x74, 0x24, 0x58, 0x48, 0x83, 0xc4, 0x40, 0x5f, 0xc3};
    const uintptr_t pass = (uintptr_t)hud_pass;
    put(HUD_DRAW_RVA, hud_first, sizeof hud_first);
    PUT(HUD_DRAW_RVA + HUD_DRAW_MOVED, uint8_t, 0x48, 0xb8);
    put(HUD_DRAW_RVA + HUD_DRAW_MOVED + 2, &pass, 8), put(HUD_DRAW_RVA + HUD_DRAW_MOVED + 10, hud_rest, sizeof hud_rest);

    // KH2's voice function: its first bytes, then a call of voice_starts and its epilogue. The low HP test: whole.
    static const unsigned char voice_first[] = VOICE_FIRST_BYTES, low_first[] = LOW_HP_FIRST_BYTES;
    static const unsigned char voice_rest[] = {0xff, 0xd0, 0x48, 0x8b, 0x74, 0x24, 0x38, 0x48, 0x83, 0xc4, 0x20, 0x5f, 0xc3};
    static const unsigned char low_rest[] = {0x8b, 0x41, 0x04, 0xc1, 0xe8, 0x02, 0x39, 0x01, 0x0f, 0x9e, 0xc0, 0xc3};
    const uintptr_t starts = (uintptr_t)voice_starts;
    put(VOICE_RVA, voice_first, sizeof voice_first);
    PUT(VOICE_RVA + VOICE_MOVED, uint8_t, 0x48, 0xb8);
    put(VOICE_RVA + VOICE_MOVED + 2, &starts, 8), put(VOICE_RVA + VOICE_MOVED + 10, voice_rest, sizeof voice_rest);
    put(LOW_HP_RVA, low_first, sizeof low_first), put(LOW_HP_RVA + LOW_HP_MOVED, low_rest, sizeof low_rest);

    const uint32_t flags = RK_DRIVE | RK_TURN;
    OnInit(L".");
    if (!link) { puts("FAIL  OnInit made no bridge"); return 1; }
    sora(100);
    OnFrame();
    check("request: area, pad, player", link->request == 1 && link->world == 12 && link->room == 5
        && link->buttons == 0x4010 && link->player_valid && link->player[0] == 100 && link->player_yaw == .5f);
    check("request: sticks", fabsf(link->left[0]-.3f) < 1e-6f && fabsf(link->left[1]+.4f) < 1e-6f && link->right[0] == 1);
    check("request: active camera", link->camera_valid && link->eye[1] == 20 && link->target[0] == 400 && link->zoom[0] == .8f && link->zoom[1] == 1.4f);
    end();
    check("the scene's end goes through us and on", *scenes == 1 && fake[SCENE_GAP_RVA] == 0xff && fake[SCENE_GAP_RVA + 14] == 0xcc);
    check("no guest: Sora stays and hears the pad", untouched(100) && hears_all());

    answer(200, 1, 0, 12, 5), OnFrame();
    check("answer without drive: Sora stays", untouched(100) && hears_all() && link->accepted == 1);
    answer(200, 1, RK_DRIVE, 12, 5), OnFrame();
    check("drive moves, does not turn", at[0] == 200 && at[1] == -50 && at[2] == 60 && at[3] == 1 && turn[3] == .5f && *object_flags == 0x18);
    end();
    check("and while he plays, before KH2 has its graphics", *scenes == 2);
    answer(210, 1, RK_DRIVE | RK_TURN, 12, 5), OnFrame();
    check("turn writes direction, angle, goal and mode", at[0] == 210 && turn[0] == sinf(1) && turn[1] == 0
        && turn[2] == cosf(1) && turn[3] == 1 && *(float *)(actor + TURN_TO_OFFSET) == 1 && *object_flags == 0x10);
    PUT(PAD_RVA, uint64_t, 0x0595fff9); answer(210, 1, flags, 12, 5), OnFrame();
    check("KH2 hears Start, sticks and pad type only (Select is Ratchet's menu)", hears(0x04950008, .5f, 1));
    check("Ratchet hears everything", link->buttons == 0x0595fff9 && fabsf(link->left[0]-.3f) < 1e-6f);
    fake[PAUSE_RVA] = 1, OnFrame();
    check("pause: KH2 hears everything, held buttons are not new", hears_all() && fake[PAD_FLAGS_RVA] == 2);
    fake[PAUSE_RVA] = 0, fake[PAD_FLAGS_RVA] = 0, answer(210, 1, flags, 12, 5), OnFrame();
    uint64_t heard;
    PUT(PAD_RVA, uint64_t, 0x08010100); answer(210, 1, flags, 12, 5), OnFrame();
    memcpy(&heard, source(), 8);
    check("L2 and the right stick turn the camera, not KH2's command menu", heard == 0x04010000);
    PUT(PAD_RVA, uint64_t, 0x0595fff9); answer(210, 1, flags, 12, 5), OnFrame();
    check("after the pause it is muted again", hears(0x04950008, .5f, 1));
    answer(212, 1, flags | RK_HOLD, 12, 5), OnFrame();
    uint32_t mask;
    memcpy(&mask, fake + PAUSE_RVA, 4);
    check("Quick Select: KH2 pauses for our reason", mask == PAUSE_OURS && at[0] == 212);
    dispatch(field), dispatch(other);
    check("Quick Select: draw the field without ticking actors", field[0] == 2 && field[1] == 2);
    check("Quick Select: frozen model submitted exactly once", *submits == 1);
    PUT(CHILD_ACTOR_RVA, uint8_t, 0xb0, 1, 0xc3);
    dispatch(field);
    check("Quick Select: attached models are skipped", *submits == 1);
    PUT(CHILD_ACTOR_RVA, uint8_t, 0x31, 0xc0, 0xc3);
    check("Quick Select: other tasks still run", !other[0] && !other[1]);
    check("selecting a weapon does not steer Sora", hears(0x04950008, 0, 1) && fabsf(link->left[0]-.3f) < 1e-6f);
    check("which the guest is not told as a pause", link->live_pause == 0 && link->pause == 0);
    mask |= 4, memcpy(fake + PAUSE_RVA, &mask, 4), answer(212, 1, flags | RK_HOLD, 12, 5), OnFrame();
    memcpy(&mask, fake + PAUSE_RVA, 4);
    check("KH2's own pause on top: told, and ours let go", link->live_pause == 1 && mask == 4);
    fake[PAUSE_RVA] = 0, answer(212, 1, flags | RK_HOLD, 12, 5), OnFrame();
    answer(214, 1, flags, 12, 5), OnFrame();
    memcpy(&mask, fake + PAUSE_RVA, 4);
    dispatch(field);
    check("Quick Select closed: no extra submissions", *submits == 1);
    check("Quick Select closed: KH2 goes on", mask == 0 && at[0] == 214 && !field[0] && !field[1]);
    answer(214, 1, flags | RK_HOLD, 12, 5), OnFrame();
    for (int i = 0; i < 20; ++i) OnFrame();
    memcpy(&mask, fake + PAUSE_RVA, 4);
    dispatch(field);
    check("guest gone during Quick Select: KH2 goes on", mask == 0 && !field[0] && !field[1]);
    answer(210, 1, flags, 12, 5), OnFrame();  // back as before, for the checks below

    // A reaction command: while KH2 offers one, Triangle is KH2's. A press hands Sora over until he stands still.
    PUT(PAD_RVA, uint64_t, 0x04001000); answer(210, 1, flags, 12, 5), OnFrame();
    check("no reaction offered: Triangle is Ratchet's", link->buttons == 0x04001000 && hears(0x04000000, .5f, 1));
    PUT(PAD_RVA, uint64_t, 0x04000000); answer(210, 1, flags, 12, 5), OnFrame();
    PUT(REACTION_RVA, uint16_t, 0x2af); fake[REACTION_OFFERED_RVA] = 1;
    answer(210, 1, flags, 12, 5), OnFrame();
    check("reaction offered: Ratchet still plays", at[0] == 210 && !reaction.on && link->pause == 0);
    PUT(PAD_RVA, uint64_t, 0x04001000); answer(211, 1, flags, 12, 5), OnFrame();
    check("Triangle on it: KH2 hears it, not the left stick", hears(0x04001000, 0, 1) && reaction.on);
    check("and Ratchet neither: he waits, Sora is not moved", !(link->buttons & PAD_TRIANGLE) && link->pause == 1
        && at[0] == 210);
    PUT(PAD_RVA, uint64_t, 0x04000000);
    for (int i = 0; i < 40; ++i) at[0] = 150.f + i, answer(212, 1, flags, 12, 5), OnFrame();
    check("while Sora moves he stays KH2's", reaction.on && at[0] == 189 && link->pause == 1);
    PUT(PAD_RVA, uint64_t, 0x04008000); answer(212, 1, flags, 12, 5), OnFrame();
    check("all buttons are KH2's meanwhile", hears(0x04008000, 0, 1));
    PUT(PAD_RVA, uint64_t, 0x04001000);  // pressed again (a press extends it) and held through the end
    for (int i = 0; i < 40 && reaction.on; ++i) answer(212, 1, flags, 12, 5), OnFrame();
    check("Sora stood still: the reaction is over", !reaction.on);
    answer(213, 1, flags, 12, 5), OnFrame();
    check("Ratchet goes on: Sora is moved again", at[0] == 213 && link->pause == 0 && hears(0x04001000, .5f, 1));
    fake[REACTION_OFFERED_RVA] = 0, answer(213, 1, flags, 12, 5), OnFrame();
    check("a Triangle held from the reaction stays from Ratchet", !(link->buttons & PAD_TRIANGLE));
    PUT(PAD_RVA, uint64_t, 0x04000000); answer(213, 1, flags, 12, 5), OnFrame();
    PUT(PAD_RVA, uint64_t, 0x04001000); answer(213, 1, flags, 12, 5), OnFrame();
    check("let go and pressed again: Ratchet's Quick Select", link->buttons == 0x04001000 && !reaction.on
        && hears(0x04000000, .5f, 1));
    PUT(REACTION_RVA, uint16_t, 0); PUT(PAD_RVA, uint64_t, 0x04000000);
    answer(210, 1, flags, 12, 5), OnFrame();

    sora(300);
    link->position[0] = 999;  // the guest is in the middle of its next answer
    OnFrame();
    check("late guest: last answer holds", at[0] == 210 && link->missed > 0);
    for (int i = 0; i < 20; ++i) OnFrame();
    sora(300), OnFrame();
    check("guest gone: Sora is free and hears the pad", untouched(300) && hears_all());

    answer(220, 1, flags, 12, 4), OnFrame();
    check("answer for another room: Sora stays", untouched(300));
    fake[CONTROL_RVA] = 3, answer(220, 1, flags, 12, 5), OnFrame();
    check("KH2 has control: Sora stays and hears the pad", untouched(300) && hears_all());
    fake[CONTROL_RVA] = 0, fake[PAUSE_RVA] = 1, answer(220, 1, flags, 12, 5), OnFrame();
    check("pause: Sora stays", untouched(300));
    fake[PAUSE_RVA] = 0;
    for (int i = 0; i < 20; ++i) OnFrame();  // forget the good answers above
    sora(300);
    uint32_t bad = link->invalid;
    answer(NAN, 1, flags, 12, 5), OnFrame();
    check("NaN position is refused", link->invalid == bad + 1 && untouched(300));
    answer(220, INFINITY, flags, 12, 5), OnFrame();
    check("infinite yaw is refused", link->invalid == bad + 2 && untouched(300));

    uintptr_t wrong = sheet + 8;
    memcpy(actor + SHEET_OFFSET, &wrong, 8), answer(220, 1, flags, 12, 5), OnFrame();
    check("not a player actor: untouched", untouched(300) && !link->player_valid);
    memcpy(actor + SHEET_OFFSET, &sheet, 8);
    uintptr_t gone = 0x10000;  // unmapped
    put(PLAYER_RVA, &gone, 8), put(FIELD_PLAYER_RVA, &gone, 8), answer(220, 1, flags, 12, 5), OnFrame();
    check("stale player pointer does not crash", !link->player_valid && hears_all());
    put(PLAYER_RVA, &a, 8), put(FIELD_PLAYER_RVA, &a, 8);
    PUT(CAMERA_INDEX_RVA, uint32_t, 0xffffffff);
    PUT(PAD_RVA + PAD_LEFT, float, NAN, 5, 0, 1);
    answer(230, 1, flags, 12, 5), OnFrame();
    check("bad camera index and stick are harmless", !link->camera_valid && link->left[0] == 0 && link->left[1] == 1);
    check("and driving goes on", at[0] == 230 && !hears_all());
    PUT(CAMERA_INDEX_RVA, uint32_t, 1); PUT(SCENE_CAMERA_RVA + SCENE_CAMERA_STRIDE + SCENE_NEAR, float, 16);
    const float room_near = near_plane();
    PUT(SCENE_CAMERA_RVA + SCENE_CAMERA_STRIDE + SCENE_NEAR, float, NAN);
    check("the room's own near plane, 4 where none is", room_near == 16 && near_plane() == 4);
    PUT(PAD_SOURCE_RVA, uintptr_t, (uintptr_t)fake); answer(230, 1, flags, 12, 5), OnFrame();
    check("an unknown pad source is left alone", source() == fake);

    // The HUD: texture sheet, menu title, two rows, the reaction's row, Sora's gauge (one part KH2 itself hides), Donald.
    unsigned char *hud_page = figures();
    widgets = hud_page + 0x1000;
    for (int i = 0; i < 64; ++i) PUT(HANDLE_PAGES_RVA + 8 * i, uint64_t, i == 5 ? (uint64_t)(uintptr_t)hud_page : ~0ull);
    static const struct { uint32_t id, flags; int32_t y; uint32_t class; } made[8] = {
        {1, 0, 0, HUD_SHEET_CLASS_RVA}, {1, 0x800, 322, 0x5b1a70}, {2, 0x80c, 300, 0x5b1bf8}, {2, 0x80c, 388, 0x5b1bf8},
        {2, 0x80c, 289, 0x5b1bf8}, {3, 0x80c, 355, 0x5b2078}, {3, 0x80e, 355, 0x5b2078}, {4, 0x80c, 288, 0x5b2078}};
    for (int i = 0; i < 8; ++i) {
        unsigned char *w = widgets + 0x200 * i;
        PUT_AT(w, uintptr_t, (uintptr_t)fake + made[i].class);
        PUT_AT(w + HUD_NEXT, uint32_t, i < 7 ? handle(0x1000 + 0x200 * (i + 1)) : 0);
        PUT_AT(w + HUD_FLAGS, uint32_t, made[i].flags); PUT_AT(w + HUD_ID, uint32_t, made[i].id); PUT_AT(w + HUD_Y, int32_t, made[i].y);
    }
    PUT(HUD_MANAGER_RVA + HUD_FIRST, uintptr_t, (uintptr_t)widgets);
    uintptr_t task[8] = {0};
    task[3] = (uintptr_t)fake + HUD_MANAGER_RVA;
    void (*const hud)(void *) = (void (*)(void *))(void *)(fake + HUD_DRAW_RVA);
    sora(300), put(PLAYER_RVA, &a, 8), put(FIELD_PLAYER_RVA, &a, 8), memcpy(actor + SHEET_OFFSET, &sheet, 8);
    fake[ROOM_RVA] = 12, fake[ROOM_RVA + 1] = 5, fake[CONTROL_RVA] = 0;
    PUT(PAD_RVA, uint64_t, 0);
    answer(210, 1, flags, 12, 5), OnFrame();
    hud(task);
    check("Ratchet plays: Sora's gauge and command menu are not drawn, reaction row and Donald are", own_hud && drawn_widgets == 0x91);
    int kept_flags = 1;
    for (int i = 0; i < 8; ++i) kept_flags &= !memcmp(widgets + 0x200 * i + HUD_FLAGS, &made[i].flags, 4);
    check("and KH2 finds every flag as it left it", kept_flags);
    task[3] = (uintptr_t)fake + HUD_MANAGER_RVA + 0x80, hud(task);
    check("another manager's widgets (menus) are drawn", drawn_widgets == 0xbf);
    task[3] = (uintptr_t)fake + HUD_MANAGER_RVA;
    // Voices and the alarm: two figures at 10 of 100 HP, the first of them Sora.
    unsigned char *said = hud_page + 0x4000, *figure[2] = {hud_page + 0x5000, hud_page + 0x7000};
    int32_t weak[2] = {10, 100};
    void (*const speak)(void *) = (void (*)(void *))(void *)(fake + VOICE_RVA);
    uint8_t (*const low)(void *) = (uint8_t (*)(void *))(void *)(fake + LOW_HP_RVA);
    const uintptr_t weak_at = (uintptr_t)weak;
    uintptr_t party_was;
    memcpy(&party_was, fake + PARTY_RVA, 8); PUT(PARTY_RVA, uintptr_t, (uintptr_t)figure[0]);
    for (int i = 0; i < 2; ++i) memcpy(figure[i] + SHEET_OFFSET, &weak_at, 8);
#define SAYS(who, line) (PUT_BOTH(said, line, handle(who ? 0x7000 : 0x5000)), speak(said), line_started)
#define PUT_BOTH(v, line, by) (*(int32_t *)(void *)((v) + VOICE_ASKED) = (line), *(uint32_t *)(void *)((v) + VOICE_SPEAKER) = (by))
    answer(210, 1, flags, 12, 5), OnFrame();
    check("Ratchet plays: Sora says nothing, the others do", own_hud && SAYS(0, 7) == -1 && SAYS(1, 7) == 7);
    check("and Sora's low HP alarm is quiet, the others' gauges know theirs", !low(figure[0]) && low(figure[1]) == 1 && !low(NULL));
    for (int i = 0; i < 20; ++i) OnFrame();
    hud(task);
    check("guest gone: Sora has his HUD back", !own_hud && drawn_widgets == 0xbf);
    check("and his voice and alarm", SAYS(0, 7) == 7 && low(figure[0]) == 1);
    weak[0] = 90;
    check("no alarm for a healthy Sora", !low(figure[0]));
    put(PARTY_RVA, &party_was, 8);
    // Ratchet's hits (plugin/hits.c). KH2's hit function: its first bytes, then the rest of a function that returns.
    static const unsigned char first[] = HIT_FIRST_BYTES, rest[] = {
        0x8b, 0x42, 0x28, 0x4c, 0x8b, 0x89, SHEET_OFFSET & 0xff, SHEET_OFFSET >> 8, 0, 0,  // mov eax,[rdx+28h]; mov r9,[rcx+sheet]
        0x41, 0x29, 0x01,                                                                    // sub [r9],eax: takes the HP
        0x48, 0x83, 0xc4, 0x38, 0x5f, 0x5b, 0xc3};
    put(HIT_RVA, first, sizeof first), put(HIT_RVA + HIT_MOVED, rest, sizeof rest);
    // KH2's damage function, where the player's own hits end: the same HP taking, then its own epilogue.
    static const unsigned char damage_first[] = DAMAGE_FIRST_BYTES, damage_rest[] = {
        0x8b, 0x42, 0x28, 0x4c, 0x8b, 0x89, SHEET_OFFSET & 0xff, SHEET_OFFSET >> 8, 0, 0, 0x41, 0x29, 0x01,
        0x48, 0x8b, 0x74, 0x24, 0x40, 0x48, 0x83, 0xc4, 0x20, 0x5f, 0xc3};  // mov rsi,[rsp+40h]; add rsp,20h; pop rdi; ret
    put(DAMAGE_RVA, damage_first, sizeof damage_first), put(DAMAGE_RVA + DAMAGE_MOVED, damage_rest, sizeof damage_rest);
    check("the hit function is found", hits_start(fake, logfile));
    check("and the damage function", fake[DAMAGE_RVA] == 0xff && fake[DAMAGE_RVA + 14] == 0xcc);
    // KH2's handles: page 5 holds the figures, the rest is unused.
    unsigned char *page = figures();
    for (int i = 0; i < 64; ++i) PUT(HANDLE_PAGES_RVA + 8 * i, uint64_t, i == 5 ? (uint64_t)(uintptr_t)page : ~0ull);
    const uint32_t foe = handle(0x10000), me = handle(0x30000), swing = handle(0x40000);
    unsigned char *foe_actor = page + 0x10000;
    uintptr_t foe_sheet = (uintptr_t)fake + SHEET_FIRST + 70 * SHEET_STRIDE, table = (uintptr_t)(page + 0x21000), take = (uintptr_t)received;
    const uint32_t controller = handle(0x20000);
    memcpy(foe_actor, &controller, 4), memcpy(foe_actor + 4, &foe, 4), memcpy(foe_actor + SHEET_OFFSET, &foe_sheet, 8);
    memcpy(foe_actor + POSITION_OFFSET, (float[]){100, -20, 300}, 12);
    memcpy(page + 0x20000, &table, 8), memcpy(page + 0x21000 + RECEIVE_SLOT, &take, 8);
    memcpy(page + 0x30004, &me, 4);
    const uintptr_t party = (uintptr_t)(page + 0x30000);
    put(PARTY_RVA, &party, 8);
    PUT(SHEET_FIRST + 70 * SHEET_STRIDE, int32_t, 500, 600);
    put(SHEET_FIRST + 70 * SHEET_STRIDE + SHEET_OWNER, &foe, 4);
    check("no pattern before any hit of the party's", !hits_ready());
    // 00battle.bin: a BAR whose second entry is the attack table, with Sora's combo hit 0/9 as its third row.
    unsigned char *bar = page + 0x50000, *atkp = page + 0x51000;
    memcpy(bar, "BAR\1", 4); PUT_AT(bar + 4, uint32_t, 2);
    memcpy(bar + 16 + 4, "ptya", 4), memcpy(bar + 32 + 4, "atkp", 4); PUT_AT(bar + 32 + 8, uint32_t, handle(0x51000));
    PUT_AT(atkp, uint32_t, 6, 3);
    for (int r = 0; r < 3; ++r) PUT_AT(atkp + 8 + 0x30 * r, uint16_t, 0, (uint16_t)(r == 2 ? 9 : 146 + r));
    atkp[8 + 0x30 * 2 + 0x0c] = 0xff, atkp[8 + 0x30 * 2 + 0x0d] = 0x7f, atkp[8 + 0x30 * 2 + 0x2a] = 10, atkp[8 + 0x30 * 2 + 6] = 65;
    const uintptr_t bar_at = (uintptr_t)bar;
    put(BTL0_RVA, &bar_at, 8);
    // Sora hits it for 7: KH2 calls its hit function, the plugin learns from it.
    unsigned char record[0x60] = {0};
    memcpy(record + 0x10, &me, 4), memcpy(record + 0x14, &foe, 4), memcpy(record + 0x1c, &swing, 4);
    memcpy(record + 0x28, (int32_t[]){7}, 4);
    const uint32_t row = handle(0x40000);  // its atkp row: a normal swing, flag 0x10 only
    memcpy(record + 0x20, &row, 4), page[0x40000 + 0x12] = 0x10, page[0x40000 + 0x6] = 25;
    ((uintptr_t (*)(void *, void *))(void *)(fake + HIT_RVA))(foe_actor, record);
    check("a hit of Sora's is learnt", hits_ready() && hits_unit() == 0);
    FILE *kept = fopen("ratchet-hit.bin", "rb");
    check("and kept for later sessions", kept && fseek(kept, 0, SEEK_END) == 0 && ftell(kept) == 4 + 0x60 + 0x100 + 0x40);
    if (kept) fclose(kept);
    memcpy(record + 0x28, (int32_t[]){70}, 4);
    ((uintptr_t (*)(void *, void *))(void *)(fake + HIT_RVA))(foe_actor, record);
    memcpy(record + 0x28, (int32_t[]){7}, 4);
    for (int i = 0; i < 3; ++i) ((uintptr_t (*)(void *, void *))(void *)(fake + HIT_RVA))(foe_actor, record);
    check("five hits make a measure, and a special of ten times as much does not count", hits_unit() == 7);
    int32_t hp;
    memcpy(&hp, fake + SHEET_FIRST + 70 * SHEET_STRIDE, 4);
    check("what is counted is the HP KH2 took", hp == 500 - 98);
    PUT(SHEET_FIRST + 70 * SHEET_STRIDE, int32_t, 50, 60);
    answer(230, 1, flags, 12, 5), OnFrame();
    volatile PictureHead *head = picture_head;
    check("the foe is listed", head->foes == 1 && head->foe[0].id == foe && head->foe[0].hp == 50 && head->foe[0].max_hp == 60
                               && head->foe[0].at[0] == 100 && head->foe[0].at[2] == 300);
    // The guest's hit: a Lancer shot, two hits of the wrench.
    head->hit[0].id = foe, head->hit[0].strength = 14.4f, head->hit[0].from[0] = 1, head->hit[0].from[1] = 0, head->hits_made = 1;
    answer(230, 1, flags, 12, 5), OnFrame();
    int32_t damage;
    memcpy(&damage, last_record + 0x28, 4);
    check("it reaches the figure's own hit method", receives == 1 && last_actor == foe_actor && last_controller == page + 0x20000);
    check("from Sora with the guest reduction already applied", damage == 14 && !memcmp(last_record + 0x10, &me, 4) && !memcmp(last_record + 0x14, &foe, 4)
                                              && last_record[0x25] == 0);
    uint64_t struck_at;
    memcpy(&struck_at, last_record + 0x30, 8);
    check("with an attack of our own and no place struck", (*(uint32_t *)(last_record + 0x1c) >> 25 & 63) == 63 && struck_at == 0);
    const uint32_t used = *(uint32_t *)(last_record + 0x20);
    const unsigned char *killing = (unsigned char *)kh2_pointer(used);
    check("its attack row is Sora's combo hit, with Kill Boss (foes react; bosses die without a finisher)", (used >> 25 & 63) == 63
        && killing && killing[0x12] == 0x20 && killing[0x6] == 65 && killing[0x2] == 9 && killing[0x2a] == 10 && killing[0xc] == 12 && killing[0xd] == 0
        && page[0x40000 + 0x12] == 0x10);
    check("the plugin counts it", hits_count() == 1 && hits_dropped() == 0);
    fake[PAUSE_RVA] = 1, head->hit[1] = head->hit[0], head->hits_made = 2, answer(230, 1, flags, 12, 5), OnFrame();
    fake[PAUSE_RVA] = 0;
    check("a hit while KH2 pauses is dropped", receives == 1 && hits_dropped() == 1);
    PUT(SHEET_FIRST + 70 * SHEET_STRIDE, int32_t, 50, 600);
    head->hit[2] = head->hit[0], head->hit[2].strength = 3, head->hits_made = 3, answer(230, 1, flags, 12, 5), OnFrame();
    memcpy(&damage, last_record + 0x28, 4);
    check("a partial round is not reduced twice", receives == 2 && damage == 3);
    PUT(SHEET_FIRST + 70 * SHEET_STRIDE, int32_t, 50, 600);
    head->hit[3] = head->hit[0], head->hit_kind[3] = RP_HIT_HEAVY, head->hits_made = 4, answer(230, 1, flags, 12, 5), OnFrame();
    killing = (unsigned char *)kh2_pointer(*(uint32_t *)(last_record + 0x20));
    check("the wrench's hit pushes its foe harder than a shot", receives == 3 && !memcmp(killing + 0xc, hits_heavy, 4) && hits_heavy[0] > 12);
    PUT(SHEET_FIRST + 70 * SHEET_STRIDE, int32_t, 0, 600);
    head->hit[4] = head->hit[0], head->hits_made = 5, answer(230, 1, flags, 12, 5), OnFrame();
    check("a foe that is down is neither listed nor hit", head->foes == 0 && receives == 3 && hits_dropped() == 2);
    // KH2's foe hits Sora (party[0]), which takes his HP in the damage function: the hurt goes to the guest, and RC2's
    // shield keeps his HP.
    const uintptr_t sora_sheet = (uintptr_t)fake + SHEET_FIRST + 71 * SHEET_STRIDE;
    memcpy(page + 0x30000 + SHEET_OFFSET, &sora_sheet, 8);
    PUT(SHEET_FIRST + 71 * SHEET_STRIDE, int32_t, 100, 120);
    unsigned char blow[0x60] = {0};
    memcpy(blow, (float[]){1, 0, .5f, 0}, 16), memcpy(blow + 0x10, &foe, 4), memcpy(blow + 0x14, &me, 4);
    memcpy(blow + 0x28, (int32_t[]){30}, 4);
    ((uintptr_t (*)(void *, void *))(void *)(fake + DAMAGE_RVA))(page + 0x30000, blow);
    answer(230, 1, flags, 12, 5), OnFrame();
    int32_t sora_hp;
    memcpy(&sora_hp, fake + SHEET_FIRST + 71 * SHEET_STRIDE, 4);
    check("a hit on Sora takes his HP and is told to the guest", sora_hp == 78 && head->hurts_made == 1 && head->hurt[0].damage == 22
                                                                && head->hurt[0].from[0] == 1 && head->hurt[0].from[1] == .5f);
    check("with his HP", head->sora_hp == 78 && head->sora_max_hp == 120);
    head->shield = 1, answer(230, 1, flags, 12, 5), OnFrame();
    ((uintptr_t (*)(void *, void *))(void *)(fake + DAMAGE_RVA))(page + 0x30000, blow);
    memcpy(blow + 0x28, (int32_t[]){500}, 4);
    ((uintptr_t (*)(void *, void *))(void *)(fake + DAMAGE_RVA))(page + 0x30000, blow);
    answer(230, 1, flags, 12, 5), OnFrame();
    memcpy(&sora_hp, fake + SHEET_FIRST + 71 * SHEET_STRIDE, 4);
    check("shielded, he keeps his HP, even through a hit greater than it", sora_hp == 78);
    check("and the guest still hears of the hits, to wear the shield", head->hurts_made == 3 && head->hurt[1].damage == 22
                                                                     && head->hurt[2].damage == 492);
    head->shield = 0, answer(230, 1, flags, 12, 5), OnFrame();
    memcpy(blow + 0x28, (int32_t[]){30}, 4);
    ((uintptr_t (*)(void *, void *))(void *)(fake + DAMAGE_RVA))(page + 0x30000, blow);
    memcpy(&sora_hp, fake + SHEET_FIRST + 71 * SHEET_STRIDE, 4);
    check("the shield down, hits take his HP again", sora_hp == 56);
    answer(230, 1, flags, 12, 5), OnFrame();
    // KH2's MP orbs as ammo: Sora's MP (+0x180, his most +0x184) is held at half while Ratchet plays, and what rises over it
    // is counted for the guest.
    int32_t *sora_mp = (int32_t *)(fake + SHEET_FIRST + 71 * SHEET_STRIDE + SHEET_MP);
    sora_mp[0] = 200, sora_mp[1] = 200;
    const uint32_t mp_before = head->mp_gained;
    answer(230, 1, flags, 12, 5), OnFrame();
    check("playing, Sora's MP is put at half of his most; that first frame counts nothing",
          *sora_mp == 100 && head->mp_gained == mp_before && head->sora_max_mp == 200);
    *sora_mp = 130, answer(230, 1, flags, 12, 5), OnFrame();
    check("an orb's 30 MP is counted for ammo, and his MP is back at half", head->mp_gained == mp_before + 30 && *sora_mp == 100);
    fake[PAUSE_RVA] = 1, *sora_mp = 160, answer(230, 1, flags, 12, 5), OnFrame();
    check("in KH2's pause MP is neither counted nor held", head->mp_gained == mp_before + 30 && *sora_mp == 160);
    fake[PAUSE_RVA] = 0, answer(230, 1, flags, 12, 5), OnFrame();
    check("back in play it is held again without counting what came meanwhile", head->mp_gained == mp_before + 30 && *sora_mp == 100);
    *sora_mp = 100, answer(230, 1, flags, 12, 5), OnFrame();
    // Ratchet's own save beside each KH2 slot (plugin/saves.c). KH2's entry read and write: their first bytes, then they
    // return the size.
    static const unsigned char read_first[] = SAVE_READ_FIRST_BYTES, read_rest[] = {0x4c, 0x89, 0xc8, 0x5f, 0xc3};
    static const unsigned char write_first[] = SAVE_WRITE_FIRST_BYTES, write_rest[] = {0x4c, 0x89, 0xc8, 0xc3};
    put(SAVE_READ_RVA, read_first, sizeof read_first), put(SAVE_READ_RVA + SAVE_READ_MOVED, read_rest, sizeof read_rest);
    put(SAVE_WRITE_RVA, write_first, sizeof write_first), put(SAVE_WRITE_RVA + SAVE_WRITE_MOVED, write_rest, sizeof write_rest);
    check("KH2's save entry read and write are found", saves_start(fake, logfile));
    typedef uint64_t (*Entry)(void *, void *, const char *, uint64_t);
    const Entry read_entry = (Entry)(void *)(fake + SAVE_READ_RVA), write_entry = (Entry)(void *)(fake + SAVE_WRITE_RVA);
    check("slot names", saves_slot_of("BISLPM-66675FM-00") == 0 && saves_slot_of("BISLPM-66675FM-12") == 12
                        && saves_slot_of("BISLPM-66675FM-SYS") == -1 && saves_slot_of("MareLauncher") == -1
                        && saves_slot_of("/BISLPM-66675FM-03/BISLPM-66675FM-03") == 3 && saves_slot_of("BISLPM-66675FM-033") == -1
                        && saves_slot_of("/BISLPM-66675FM-SYS/BISLPM-66675FM-SYS") == -1 && saves_slot_of("/x/BISLPM-66675FM-04") == 4);
    char entry[16];
    PictureKept state = {RP_KEPT_MAGIC, sizeof state, {0}, {0}};
    state.ammo[27] = 33, state.ring[2] = 27;
    memcpy((void *)&head->kept, &state, sizeof state), head->kept_made = 1;
    check("KH2's write still writes", write_entry(NULL, entry, "BISLPM-66675FM-02", 16) == 16);
    FILE *kept_file = fopen("ratchet-saves\\slot-02.bin", "rb");
    PictureKept read_back = {0};
    check("a save into slot 3 keeps Ratchet's state beside it", kept_file && fread(&read_back, sizeof read_back, 1, kept_file) == 1
                                                               && read_back.ammo[27] == 33 && read_back.ring[2] == 27 && head->save_slot == 2);
    if (kept_file) fclose(kept_file);
    const uint32_t restores = head->restore_made;
    fake[ROOM_RVA] = 0xff, answer(230, 1, flags, 12, 5), OnFrame(), fake[ROOM_RVA] = 12;  // the title (area ff)
    check("KH2's read still reads", read_entry(NULL, entry, "BISLPM-66675FM-00", 16) == 16);
    read_entry(NULL, entry, "/BISLPM-66675FM-02/BISLPM-66675FM-02", 16), read_entry(NULL, entry, "/BISLPM-66675FM-02/BISLPM-66675FM-02", 16);  // the list, the load
    answer(230, 1, flags, 12, 5), OnFrame();
    check("loading slot 3 gives the guest his state from it",
          head->restore_made == restores + 1 && head->restore.ammo[27] == 33 && head->restore.ring[2] == 27 && head->save_slot == 2);
    read_entry(NULL, entry, "BISLPM-66675FM-00", 16), answer(230, 1, flags, 12, 5), OnFrame();
    check("a save menu reading slots in play loads nothing", head->restore_made == restores + 1 && head->save_slot == 2);
    fake[ROOM_RVA] = 0xff, OnFrame(), fake[ROOM_RVA] = 12, answer(230, 1, flags, 12, 5), OnFrame();
    check("a new game is played from no slot", head->restore_made == restores + 1 && head->save_slot == -1);
    fake[ROOM_RVA] = 0xff, OnFrame(), read_entry(NULL, entry, "BISLPM-66675FM-05", 16), fake[ROOM_RVA] = 12;
    answer(230, 1, flags, 12, 5), OnFrame();
    check("a slot he has no file for: he keeps his state", head->restore_made == restores + 1 && head->save_slot == 5);
    head->kept_made = 0, write_entry(NULL, entry, "BISLPM-66675FM-SYS", 16), write_entry(NULL, entry, "BISLPM-66675FM-07", 16);
    check("no file without a state from him, none for KH2's other entries",
          GetFileAttributesA("ratchet-saves\\slot-07.bin") == INVALID_FILE_ATTRIBUTES && head->save_slot == 7);
    fflush(stdout);
    // A boss's gauge (plugin/boss.c). Each of KH2's functions: its first bytes, then a call and its epilogue.
    static const unsigned char open_first[] = GAUGE_OPEN_FIRST_BYTES, set_first[] = GAUGE_SET_FIRST_BYTES,
        gauge_damage_first[] = GAUGE_DAMAGE_FIRST_BYTES, close_first[] = GAUGE_CLOSE_FIRST_BYTES;
    static const unsigned char room32[] = {0x48, 0x83, 0xec, 0x20}, end32[] = {0xff, 0xd0, 0x48, 0x83, 0xc4, 0x20, 0x5f, 0xc3},
        end40[] = {0xff, 0xd0, 0x48, 0x83, 0xc4, 0x28, 0xc3};
#define FAKE(rva, begin, extra, extra_size, to, end) do { \
        unsigned at = (rva); const uintptr_t target = (uintptr_t)(to); \
        put(at, begin, sizeof begin), at += sizeof begin, put(at, extra, extra_size), at += extra_size; \
        PUT(at, uint8_t, 0x48, 0xb8); put(at + 2, &target, 8), put(at + 10, end, sizeof end); } while (0)
    check("without KH2's gauge as expected nothing is done", !boss_start(fake, logfile));
    FAKE(GAUGE_OPEN_RVA, open_first, room32, 0, gauge_open, end32);
    FAKE(GAUGE_SET_RVA, set_first, room32, 0, gauge_set, end40);
    FAKE(GAUGE_DAMAGE_RVA, gauge_damage_first, room32, 4, gauge_damage, end32);
    FAKE(GAUGE_CLOSE_RVA, close_first, room32, 0, gauge_close, end40);
    check("KH2's foe gauge is found", boss_start(fake, logfile));
    const uintptr_t gauge_class = (uintptr_t)fake + GAUGE_CLASS_RVA, gauge_is = (uintptr_t)gauge;
    memcpy(gauge, &gauge_class, 8), put(GAUGE_RVA, &gauge_is, 8);
    const uint32_t object = handle(0x60000), away = FIGURE_AWAY, here = 0;
    unsigned char *entry_row = page + 0x60000;
    memcpy(foe_actor + FIGURE_OBJECT, &object, 4), memcpy(foe_actor + FIGURE_STATE, &here, 4);
    entry_row[OBJECT_TYPE] = OBJECT_FOE, memcpy(entry_row + OBJECT_NAME, "M_EX010", 8);
    volatile PictureHead boss_head = {0};
    boss_head.foes = 1, boss_head.foe[0].id = foe, boss_head.foe[0].hp = 500, boss_head.foe[0].max_hp = 600;
    boss_frame(&boss_head, 1);
    check("a Heartless opens no gauge", !gauge_opens && !boss_shown());
    entry_row[OBJECT_TYPE] = OBJECT_BOSS;
    boss_frame(&boss_head, 0);
    check("nor does a boss while KH2 has control (a scene)", !gauge_opens);
    memcpy(foe_actor + FIGURE_STATE, &away, 4), boss_frame(&boss_head, 1);
    check("nor one that is not there yet", !gauge_opens);
    memcpy(foe_actor + FIGURE_STATE, &here, 4), boss_frame(&boss_head, 1), boss_frame(&boss_head, 1);
    check("a boss's gauge opens, once", gauge_opens == 1 && gauge_at(GAUGE_VALUE) == 500 && gauge_at(GAUGE_MOST) == 600 && boss_shown() == foe);
    boss_head.foe[0].hp = 420, boss_frame(&boss_head, 1);
    check("a hit goes off it", gauge_damages == 1 && gauge_at(GAUGE_VALUE) == 420 && gauge_opens == 1);
    boss_head.foe[0].hp = 450, boss_frame(&boss_head, 1);
    check("a cure goes on it", gauge_sets == 1 && gauge_at(GAUGE_VALUE) == 450);
    gauge_close((uintptr_t)gauge), boss_frame(&boss_head, 1);
    check("closed by KH2 it opens again", gauge_opens == 2 && gauge[GAUGE_ACTIVE]);
    boss_head.foe[0].hp = 3000, boss_head.foe[0].max_hp = 6800, boss_frame(&boss_head, 1);
    check("more HP than the gauge has room for: its share", gauge_at(GAUGE_MOST) == GAUGE_FULL && gauge_at(GAUGE_VALUE) == 1500);
    boss_head.foes = 0, gauge_closes = 0, boss_frame(&boss_head, 1), boss_frame(&boss_head, 1);
    check("the boss down, its gauge closes once", gauge_closes == 1 && !gauge[GAUGE_ACTIVE] && !boss_shown());
    entry_row[OBJECT_TYPE] = OBJECT_FOE, memcpy(entry_row + OBJECT_NAME, "B_AL110", 8), boss_head.foes = 1, boss_frame(&boss_head, 1);
    check("a boss KH2 files under foes has one too", boss_shown() == foe && gauge[GAUGE_ACTIVE]);

    float *opacity = (float *)(actor + OPACITY_OFFSET);
    player = a, *opacity = .75f, hide(0);
    check("Sora's opacity is his own without Ratchet", *opacity == .75f);
    *opacity = 1, hide(1);
    check("Ratchet drawn: Sora invisible", *opacity == 0);
    hide(1), hide(0);
    check("and back", *opacity == 1);
    hide(1), player = 0, hide(0), player = a, *opacity = 0, hide(1), hide(0);
    check("a figure KH2 made invisible itself stays so", *opacity == 0);
    return failed;
}
