// SPDX-License-Identifier: GPL-3.0-or-later
// Ratchet alone, seen from KH2's camera, into the file KH2_PICTURE (bridge/picture.h).
// OpenRAC draws the views (SDK docs/views.md). RC2's level and sky are switched off, so the rest is on black.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include "guest.hpp"
#include "../../bridge/picture.h"
#include "openrac/games/rac2.hpp"

namespace {

constexpr openrac::gaddr kHeroPos = 0x00189EA0u;
constexpr openrac::gaddr kCameraEye = 0x001B5340u;   // g_cameraPos
constexpr openrac::gaddr kCameraRows = 0x001B5570u;  // g_cameraMatrix: forward, left, up
constexpr float kHeight = 0.9f;                      // Ratchet's middle over his feet
constexpr float kNear = 0.05f, kFar = 2000.0f;       // OpenRAC's planes for a view, depth 1 to 0

using Vec = float[3];
float dot(const Vec a, const Vec b) { return a[0]*b[0] + a[1]*b[1] + a[2]*b[2]; }
void cross(const Vec a, const Vec b, Vec out) {
    out[0] = a[1]*b[2] - a[2]*b[1], out[1] = a[2]*b[0] - a[0]*b[2], out[2] = a[0]*b[1] - a[1]*b[0];
}
float unit(Vec v) {
    const float n = std::sqrt(dot(v, v));
    for (int i = 0; i < 3; ++i) v[i] /= n;
    return n;
}

// Only what is used here, with the port's own loader.
struct Gl {
    unsigned char (*IsFramebuffer)(unsigned);
    void (*BindFramebuffer)(unsigned, unsigned);
    void (*GetAttachment)(unsigned, unsigned, unsigned, int*);
    void (*GetIntegerv)(unsigned, int*);
    void (*ReadPixels)(int, int, int, int, unsigned, unsigned, void*);
    void (*PixelStorei)(unsigned, int);
    void (*BindBuffer)(unsigned, unsigned);
    unsigned (*GetError)();
};

struct Picture {
    openrac::Mod* mod = nullptr;
    volatile Bridge* link = nullptr;
    PictureHead* head = nullptr;
    Gl gl{};
    unsigned framebuffer[2] = {}, texture[2] = {};  // world, flat
    bool menu = false;  // RC2's pause menu is open: the flat view is the whole picture
    PictureSlot next{};
    std::vector<std::uint32_t> colour = std::vector<std::uint32_t>(RP_WIDTH * RP_HEIGHT);
    std::vector<std::uint32_t> flat = std::vector<std::uint32_t>(RP_FLAT_WIDTH * RP_FLAT_HEIGHT);
    std::vector<float> depth = std::vector<float>(RP_WIDTH * RP_HEIGHT);
    double total = 0;
    int timed = 0;
} g;

bool functions() {
    if (g.gl.GetError) return true;
    const openrac_graphics graphics = g.mod->graphics();
    if (graphics.backend != OPENRAC_GRAPHICS_OPENGL || !graphics.gl_proc) return false;
    const auto get = [&](auto& f, const char* name) {
        f = reinterpret_cast<std::remove_reference_t<decltype(f)>>(graphics.gl_proc(name));
        return f != nullptr;
    };
    Gl gl{};
    if (!get(gl.IsFramebuffer, "glIsFramebuffer") || !get(gl.BindFramebuffer, "glBindFramebuffer")
        || !get(gl.GetAttachment, "glGetFramebufferAttachmentParameteriv") || !get(gl.GetIntegerv, "glGetIntegerv")
        || !get(gl.ReadPixels, "glReadPixels") || !get(gl.PixelStorei, "glPixelStorei")
        || !get(gl.BindBuffer, "glBindBuffer") || !get(gl.GetError, "glGetError")) return false;
    g.gl = gl;
    return true;
}

// The port gives the view's colour texture only. Its framebuffer also has the depth.
unsigned framebuffer_of(unsigned texture, bool with_depth) {
    for (unsigned i = 1; i < 4096; ++i) {
        if (!g.gl.IsFramebuffer(i)) continue;
        g.gl.BindFramebuffer(0x8CA8, i);  // GL_READ_FRAMEBUFFER
        int kind = 0, name = 0, depth = 0;
        g.gl.GetAttachment(0x8CA8, 0x8CE0, 0x8CD0, &kind);  // colour 0, object type
        if (kind != 0x1702) continue;                       // GL_TEXTURE
        g.gl.GetAttachment(0x8CA8, 0x8CE0, 0x8CD1, &name);  // object name
        g.gl.GetAttachment(0x8CA8, 0x8D00, 0x8CD0, &depth);
        if (static_cast<unsigned>(name) == texture && (depth != 0 || !with_depth)) return i;
    }
    return 0;
}

// The level's scenery, as OpenRAC reads it from the game each tick (scenery_capture.cpp): a word that points at the
// records and one that counts them. Each record can be left out by itself.
struct Scenery { openrac::gaddr records, count; unsigned bytes; };
constexpr Scenery kTerrain{0x001B2170u, 0x001B2174u, 0x40}, kTies{0x001B21B4u, 0x001B21C0u, 0x20}, kShrubs{0x001B2098u, 0x001B2094u, 0x20};
constexpr openrac::gaddr kSky = 0x001B20C0u;  // pointer to it, number of shells at +6 (u16)

void hide_level(const openrac::Mod& mod) {
    const auto m = mod.memory();
    const auto each = [&](const Scenery& s, auto hide) {
        auto* r = static_cast<std::uint8_t*>(m.pointer(m.read<openrac::gaddr>(mod.relocate(s.records))));
        const auto count = m.read<std::uint32_t>(mod.relocate(s.count));
        for (unsigned i = 0; r && count < 0x4000 && i < count; ++i) hide(r + i * s.bytes);
    };
    const float gone = -1e30f;  // as a radius: always further away than anything is drawn
    each(kTerrain, [&](std::uint8_t* r) { std::memcpy(r + 0xC, &gone, 4); });
    each(kTies, [](std::uint8_t* r) { r[0x1E] |= 4; });
    each(kShrubs, [](std::uint8_t* r) { r[0x16] |= 1; });
    if (const auto sky = m.read<openrac::gaddr>(mod.relocate(kSky))) m.write<std::uint16_t>(sky + 6, 0);
}

// KH2's eye in RC2's space, false while KH2 tells no camera.
bool kh2_eye(Vec eye) {
    if (g.head->scale <= 0 || !g.link->camera_valid) return false;
    const float s = g.head->scale;
    const float* o = g.head->offset;
    eye[0] = g.link->eye[0]/s + o[0], eye[1] = g.link->eye[2]/s + o[1], eye[2] = -g.link->eye[1]/s + o[2];
    return std::isfinite(eye[0] + eye[1] + eye[2]);
}

// RC2 draws only the mobys in its own camera's view, and the views (KH2's camera) come after it (SDK docs/views.md: "the
// game decides what it draws"). Its follow camera trailed Ratchet, so a turret a few steps behind him, in KH2's view
// but behind RC2's camera, was no longer drawn (live, user; tests/far_turret_test.py). The port has no camera_set in
// RC2, and the view is built inside the tick, so the follow camera is put on KH2's eye as it reads the stick: it then
// builds its eye at Ratchet + (+0x170, +0x174, height +0x190) (run), easing +0x170 to +0x160 and the distance +0x18C
// and height to their goals +0x1A0 and +0x1AC. Its turn and tilt by the stick are zeroed. His running still follows
// KH2's forward yaw (mod.cpp writes it after the tick). First person (state 29) keeps RC2's own camera.
constexpr std::uint32_t kFollowData = 0x70, kWantedEye = 0x160, kEye = 0x170, kDistance = 0x18C, kEyeHeight = 0x190;
constexpr std::uint32_t kDistanceGoal = 0x1A0, kHeightGoal = 0x1AC, kFirstPerson = 29;
void follow_kh2(const openrac::Mod& mod, std::uint32_t camera, std::uint32_t turn, std::uint32_t tilt) {
    constexpr std::uint32_t ram = 32u << 20;
    auto m = mod.memory();
    openrac_pose pose{};
    Vec eye;
    if (camera >= ram || !placed(mod) || !kh2_eye(eye) || !mod.hero_pose(pose) || pose.state == kFirstPerson) return;
    const std::uint32_t data = m.read<std::uint32_t>(camera + kFollowData);
    if (!data || data >= ram) return;
    Vec hero;  // where the camera measures from (run: the eye it built is this + its offsets)
    std::memcpy(hero, m.pointer(mod.relocate(kHeroPos)), sizeof hero);
    const float dx = eye[0] - hero[0], dy = eye[1] - hero[1], dz = eye[2] - hero[2];
    const float flat = std::hypot(dx, dy);
    if (!std::isfinite(flat + dz) || flat < 0.01f) return;
    if (turn && turn < ram) m.write<float>(turn, 0.0f);
    if (tilt && tilt < ram) m.write<float>(tilt, 0.0f);
    for (const std::uint32_t at : {kWantedEye, kEye}) m.write<float>(data + at, dx), m.write<float>(data + at + 4, dy);
    m.write<float>(data + kDistance, flat), m.write<float>(data + kDistanceGoal, flat);
    m.write<float>(data + kEyeHeight, dz), m.write<float>(data + kHeightGoal, dz);
}

int begin(void*, openrac_view* views, int max) {
    g.next = {};
    if (max < 2 || g.head->scale <= 0 || !g.link->camera_valid || !placed(*g.mod) || !functions()) return 0;
    const auto m = g.mod->memory();
    Vec hero, game_eye, rows[3], eye, forward;
    std::memcpy(hero, m.pointer(g.mod->relocate(kHeroPos)), sizeof hero);
    std::memcpy(game_eye, m.pointer(g.mod->relocate(kCameraEye)), sizeof game_eye);
    for (int i = 0; i < 3; ++i) std::memcpy(rows[i], m.pointer(g.mod->relocate(kCameraRows + 16u * i)), sizeof rows[i]);
    const float s = g.head->scale, zoom[2] = {g.link->zoom[0], g.link->zoom[1]};
    const float* o = g.head->offset;
    eye[0] = g.link->eye[0]/s + o[0], eye[1] = g.link->eye[2]/s + o[1], eye[2] = -g.link->eye[1]/s + o[2];
    const Vec target = {g.link->target[0]/s + o[0], g.link->target[2]/s + o[1], -g.link->target[1]/s + o[2]};
    for (int i = 0; i < 3; ++i) forward[i] = target[i] - eye[i], hero[i] -= eye[i];
    hero[2] += kHeight;
    if (!std::isfinite(dot(forward, forward)) || std::hypot(forward[0], forward[1]) < 0.01f || !(zoom[0] > .1f) || !(zoom[1] > .1f)) return 0;
    unit(forward);
    const float distance = std::max(dot(hero, forward), 0.5f);
    const Vec world_up = {0, 0, 1};
    Vec right, up;
    cross(forward, world_up, right), unit(right), cross(right, forward, up);

    // Our eye and axes in the game camera's view space: x right, y up, z back.
    const Vec axes[3] = {{-rows[1][0], -rows[1][1], -rows[1][2]}, {rows[2][0], rows[2][1], rows[2][2]},
                         {-rows[0][0], -rows[0][1], -rows[0][2]}};
    const Vec back = {-forward[0], -forward[1], -forward[2]}, off = {eye[0]-game_eye[0], eye[1]-game_eye[1], eye[2]-game_eye[2]};
    float r[3][3];  // r[row][column]
    for (int i = 0; i < 3; ++i) r[i][0] = dot(axes[i], right), r[i][1] = dot(axes[i], up), r[i][2] = dot(axes[i], back);
    openrac_view& v = views[0];
    v.kind = OPENRAC_VIEW_WORLD;
    v.width = RP_WIDTH, v.height = RP_HEIGHT;
    for (int i = 0; i < 3; ++i) v.position[i] = dot(axes[i], off);
    float* q = v.orientation;
    const float trace = r[0][0] + r[1][1] + r[2][2];
    if (trace > 0) {
        const float n = 2 * std::sqrt(1 + trace);
        q[0] = (r[2][1]-r[1][2]) / n, q[1] = (r[0][2]-r[2][0]) / n, q[2] = (r[1][0]-r[0][1]) / n, q[3] = n / 4;
    } else {
        const int i = r[0][0] > r[1][1] && r[0][0] > r[2][2] ? 0 : r[1][1] > r[2][2] ? 1 : 2, j = (i+1) % 3, k = (i+2) % 3;
        const float n = 2 * std::sqrt(std::max(1e-12f, 1 + r[i][i] - r[j][j] - r[k][k]));
        q[i] = n / 4, q[j] = (r[j][i]+r[i][j]) / n, q[k] = (r[k][i]+r[i][k]) / n, q[3] = (r[k][j]-r[j][k]) / n;
    }
    v.angle_right = std::atan(1 / zoom[0]), v.angle_left = -v.angle_right;
    v.angle_up = std::atan(1 / zoom[1]), v.angle_down = -v.angle_up;
    // RC2's pause menu is in the game's whole picture only: the 2D view stays empty under it (run, fp.py's picture).
    // While it is open the flat layer is the whole picture, the menu on RC2's black, KH2 paused behind it.
    g.menu = g.mod->play_status().phase == OPENRAC_PLAY_MENU;
    views[1].kind = g.menu ? OPENRAC_VIEW_FULL : OPENRAC_VIEW_2D;
    views[1].width = RP_FLAT_WIDTH, views[1].height = RP_FLAT_HEIGHT;

    const auto turn = [&](const Vec a, float scale, float* out) { out[0] = a[0]*scale, out[1] = -a[2]*scale, out[2] = a[1]*scale; };
    Vec at;
    for (int i = 0; i < 3; ++i) at[i] = eye[i] + forward[i]*distance - o[i];
    turn(at, s, g.next.centre), turn(right, s * distance / zoom[0], g.next.right), turn(up, s * distance / zoom[1], g.next.up);
    for (int i = 0; i < 3; ++i) g.next.eye[i] = g.link->eye[i];
    g.next.distance = s * distance;
    // Window depth of a distance d: (P14 / d - P10 + 1) / 2, see eye_view's projection in OpenRAC.
    g.next.depth[0] = s * kFar * kNear / (kFar - kNear), g.next.depth[1] = kNear / (kFar - kNear);
    g.next.request = g.link->request;
    return 2;
}

// The part of a layer with any colour in it and `edge` pixels more. Looks at every second row.
PictureBox box(const std::vector<std::uint32_t>& pixels, unsigned width, unsigned height, std::uint32_t mask, unsigned edge) {
    const auto used = [&](unsigned y, unsigned from, unsigned to) {
        const std::uint32_t* p = &pixels[y * std::size_t{width}];
        std::uint32_t any = 0;
        for (unsigned x = from; x < to; ++x) any |= p[x];
        return (any & mask) != 0;
    };
    unsigned left = width, right = 0, bottom = height, top = 0;
    for (unsigned y = 0; y < height; y += 2) {
        if (!used(y, 0, width)) continue;
        bottom = std::min(bottom, y), top = y + 1;
        // Only what could widen the box is looked at again, 32 pixels at a time.
        for (unsigned x = 0; x + 32 <= left; x += 32) if (used(y, x, x + 32)) { left = x; break; }
        for (unsigned x = width; x >= right + 32; x -= 32) if (used(y, x - 32, x)) { right = x; break; }
    }
    if (!top) return {};
    const auto u = [](unsigned v) { return static_cast<std::uint16_t>(v); };
    return {u(left - std::min(left, edge)), u(bottom - std::min(bottom, edge)), u(std::min(right + edge, width)), u(std::min(top + edge, height))};
}

// A pixel of the flat layer with its opacity. OpenRAC leaves the 2D view's alpha at 0 everywhere (read from a run: all
// of 126593 coloured pixels), which the plugin's blend lays over KH2 as light: the HUD was see-through (live, user).
// The colour is there as over black. The HUD's darkest panel, (0, 33, 50), is solid; below that it fades to nothing, so
// edges and panels sliding in stay smooth.
std::uint32_t solid(std::uint32_t pixel) {
    const std::uint32_t most = std::max({pixel & 0xFFu, pixel >> 8 & 0xFFu, pixel >> 16 & 0xFFu});
    return (pixel & 0x00FFFFFFu) | std::max(pixel >> 24, std::min(255u, most * 8u)) << 24;
}

void end(void*, const openrac_view* views, int count) {
    // In RC2's pause menu the port draws no world and shows its frames again (drawn 0): the whole picture is sent then.
    if (count < 2) return;
    const bool world = views[0].drawn && views[0].picture, menu_only = !world && g.menu && views[1].picture;
    if (!world && !menu_only) return;
    const auto start = std::chrono::steady_clock::now();
    int read = 0, pack = 0, alignment = 4;
    g.gl.GetIntegerv(0x8CAA, &read), g.gl.GetIntegerv(0x88ED, &pack), g.gl.GetIntegerv(0x0D05, &alignment);
    for (int i = 0; i < 2; ++i) {
        if (g.texture[i] == views[i].picture) continue;
        g.framebuffer[i] = views[i].picture ? framebuffer_of(views[i].picture, i == 0) : 0;
        g.texture[i] = views[i].picture;
        g.mod->info("picture: texture " + std::to_string(g.texture[i]) + ", framebuffer " + std::to_string(g.framebuffer[i]));
    }
    if (world ? g.framebuffer[0] != 0 : g.framebuffer[1] != 0) {
        g.gl.BindBuffer(0x88EB, 0);
        g.gl.PixelStorei(0x0D05, 4);
        PictureBox w{};
        if (world) {
            g.gl.BindFramebuffer(0x8CA8, g.framebuffer[0]);
            g.gl.ReadPixels(0, 0, RP_WIDTH, RP_HEIGHT, 0x1908, 0x1401, g.colour.data());  // RGBA, bytes
            w = box(g.colour, RP_WIDTH, RP_HEIGHT, 0x00FFFFFFu, 16);  // the view's own alpha says nothing
        }
        const unsigned wide = w.right - w.left;
        if (w.right) g.gl.ReadPixels(w.left, w.bottom, wide, w.top - w.bottom, 0x1902, 0x1406, g.depth.data());  // depth, float, 0 is far
        const bool flat = g.framebuffer[1] && (views[1].drawn || menu_only);
        if (flat) {
            g.gl.BindFramebuffer(0x8CA8, g.framebuffer[1]);
            g.gl.ReadPixels(0, 0, RP_FLAT_WIDTH, RP_FLAT_HEIGHT, 0x1908, 0x1401, g.flat.data());
        }
        const std::uint32_t number = g.head->latest + 1;
        PictureSlot& slot = g.head->slot[number % RP_SLOTS];
        auto* memory = reinterpret_cast<std::uint8_t*>(g.head) + RP_HEAD + static_cast<std::size_t>(number % RP_SLOTS) * RP_SLOT_BYTES;
        __atomic_store_n(&slot.number, 0u, __ATOMIC_SEQ_CST);
        g.next.world = w;
        g.next.flat = flat ? box(g.flat, RP_FLAT_WIDTH, RP_FLAT_HEIGHT, ~0u, 2) : PictureBox{};
        for (unsigned y = w.bottom; y < w.top; ++y) {
            const std::size_t at = y * std::size_t{RP_WIDTH} + w.left;
            const std::uint32_t* from = &g.colour[at];
            const float* depth = &g.depth[(y - w.bottom) * std::size_t{wide}];
            auto* to = reinterpret_cast<std::uint32_t*>(memory) + at;
            for (unsigned x = 0; x < wide; ++x) to[x] = (from[x] & 0x00FFFFFFu) | (depth[x] > 0 ? 0xFF000000u : 0u);
            std::memcpy(reinterpret_cast<float*>(memory + RP_DEPTH_AT) + at, depth, wide * sizeof *depth);
        }
        // The HUD never reaches the corners. Something of RC2's over the whole screen stays light, or it would hide KH2.
        const auto coloured = [&](std::size_t i) { return (g.flat[i] & 0x00FFFFFFu) != 0; };
        constexpr std::size_t kLast = std::size_t{RP_FLAT_WIDTH} * RP_FLAT_HEIGHT - 1;
        const bool covered = coloured(0) && coloured(RP_FLAT_WIDTH - 1) && coloured(kLast) && coloured(kLast + 1 - RP_FLAT_WIDTH);
        for (unsigned y = g.next.flat.bottom; y < g.next.flat.top; ++y) {
            const std::size_t at = y * std::size_t{RP_FLAT_WIDTH};
            auto* to = reinterpret_cast<std::uint32_t*>(memory + RP_FLAT_AT) + at;
            for (unsigned x = g.next.flat.left; x < g.next.flat.right; ++x) to[x] = covered ? g.flat[at + x] : solid(g.flat[at + x]);
        }
        g.next.number = 0, g.next.tick = g.link->tick;
        slot = g.next;
        __atomic_store_n(&slot.number, number, __ATOMIC_SEQ_CST);
        __atomic_store_n(&g.head->latest, number, __ATOMIC_SEQ_CST);
    }
    g.gl.BindFramebuffer(0x8CA8, read), g.gl.BindBuffer(0x88EB, pack), g.gl.PixelStorei(0x0D05, alignment);
    g.total += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    if (++g.timed == 300) {
        g.mod->info("picture: " + std::to_string(g.total / g.timed) + " ms to copy, error " + std::to_string(g.gl.GetError()));
        g.total = g.timed = 0;
    }
}

}  // namespace

void picture(openrac::Mod& mod, volatile Bridge* link, const char* path) {
    const int fd = open(path, O_RDWR | O_CLOEXEC);
    struct stat st{};
    const bool fits = fd >= 0 && fstat(fd, &st) == 0 && st.st_size == RP_BYTES;
    void* at = fits ? mmap(nullptr, RP_BYTES, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) : MAP_FAILED;
    if (fd >= 0) close(fd);
    if (at == MAP_FAILED) throw openrac::Error("cannot open KH2_PICTURE");
    g.mod = &mod, g.link = link, g.head = static_cast<PictureHead*>(at);
    if (g.head->magic != RP_MAGIC || g.head->version != RP_VERSION || g.head->size != (RP_WIDTH << 16 | RP_HEIGHT))
        throw openrac::Error("KH2_PICTURE has another version");
    static openrac_view_source source{};
    source.size = sizeof source, source.begin = begin, source.end = end;
    mod.on_views(source);
    mod.hook<openrac::rac2::FollowCamera_ReadStick>([&mod](auto original, std::uint32_t camera, std::uint32_t turn, std::uint32_t tilt) {
        original(camera, turn, tilt);
        follow_kh2(mod, camera, turn, tilt);
    });
    foes(mod, g.head, link);
    mod.on_frame([&mod] {
        openrac_air air{};
        air.size = sizeof air, air.flags = OPENRAC_AIR_FOG | OPENRAC_AIR_BACKGROUND, air.weight = 1;
        air.fog_near = 1000, air.fog_far = 2000;
        if (!placed(mod)) return;
        mod.scene_air(&air);
        hide_level(mod);
        // The level's baked camera visibility belongs to its own rooms, not the KH2 room it now stands for: with it a
        // turret a few steps behind Ratchet was no longer drawn (live, user). Frustum culling alone from here on; the
        // port clears it when the level goes, so it is set again now and then.
        static int bypass_in = 0;
        static bool told = false;
        if (--bypass_in <= 0) {
            const bool ok = mod.camera_visibility_bypass(true);
            bypass_in = ok ? 30 : 1;
            if (!told) mod.info(ok ? "level visibility off: frustum culling only" : "this OpenRAC cannot skip the level's visibility");
            told = true;
        }
    });
}
