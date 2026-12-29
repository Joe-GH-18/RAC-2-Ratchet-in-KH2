// SPDX-License-Identifier: GPL-3.0-or-later
// The guest side of Ratchet in KH2: puts a KH2 room (tools/collision/kh2_to_rc2.py) in the place of the level's
// collision. Every ground, wall and shot test of RC2 starts at one root pointer, the first word of g_collision_hit.
//   KH2_TRACE=<file.csv>  record poses, optionally with the original level intact (omit KH2_ROOM)
//   KH2_SPAWN=x,y,z       where Ratchet is put down in it, in RC2 units
//   KH2_BRIDGE=<file>     take places from and tell our camera to bridge/guest.py (bridge/protocol.h)
//   KH2_PICTURE=<file>    draw Ratchet from KH2's camera into it (picture.cpp). Needs KH2_BRIDGE. Hides the room
//   KH2_ROOM=<room>.bin   the converted room; room.glb in the mod's folder is drawn, when it is there
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <iomanip>
#include <map>
#include <string>
#include <vector>

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include "guest.hpp"

namespace {

constexpr openrac::gaddr kCollisionRoot = 0x001BAF80u;  // RC2 USA v1.01
constexpr openrac::gaddr kHeroPos = 0x00189EA0u;        // g_heroPos, as OpenRAC's own teleport writes it
constexpr openrac::gaddr kCameraYaw = 0x001B5358u;      // g_active_camera + 0x158, radians
// The end of the level's collision space no room takes: game memory of the guest's own for bodies.cpp, which the
// game's code reads through a moby pointer (guest_text's memory lies past the console's 32 MB, at 0xE0100000: run).
constexpr std::size_t kSpare = 0x1000;

// Bytes of the collision tree at `root`: the end of its last leaf (tools/collision/kh2_to_rc2.py has the layout).
// The room is written over the level's own collision, as OpenRAC 1.2.0 copies cells to the scratchpad only from the
// console's 32 MB. Newer sources also read GUEST_PORT_WORLDS (0x58000000, 16 MB), which would hold every KH2 room.
std::size_t tree_size(const openrac::Memory& m, openrac::gaddr root) {
    std::size_t end = 0;
    const auto u16 = [&](std::size_t o) { return m.read<std::uint16_t>(root + static_cast<openrac::gaddr>(o)); };
    const auto u32 = [&](std::size_t o) { return m.read<std::uint32_t>(root + static_cast<openrac::gaddr>(o)); };
    for (unsigned z = 0; z < u16(2); ++z) {
        const std::size_t slab = u16(4 + 2 * z) * 4u;
        for (unsigned y = 0; slab != 0 && y < u16(slab + 2); ++y) {
            const std::size_t row = u32(slab + 4 + 4 * y);
            for (unsigned x = 0; row != 0 && x < u16(row + 2); ++x) {
                const std::uint32_t w = u32(row + 4 + 4 * x);
                end = std::max<std::size_t>(end, (w >> 8) + (w & 0xFF) * 16u);
            }
        }
    }
    return end;
}

// What the level placed goes: crates, enemies, plants. Ratchet stays, and so does all he makes later.
void clear_level(const openrac::Mod& mod) {
    int gone = 0;
    std::map<int, int> kinds;
    for (const auto& m : mod.moby_list())
        if (m.flags & OPENRAC_MOBY_CREATURE && m.flags & OPENRAC_MOBY_PLACED) ++kinds[m.oclass];
    std::string seen;
    for (const auto& [k, n] : kinds) seen += " " + std::to_string(k) + "x" + std::to_string(n);
    mod.info("creatures of the level:" + seen);
    for (const auto& m : mod.moby_list())
        if (m.oclass != 0 && m.flags & OPENRAC_MOBY_PLACED && !(m.flags & OPENRAC_MOBY_DEAD)) gone += mod.moby_kill(m.slot);
    mod.info(std::to_string(gone) + " things of the level taken away");
}

struct State {
    std::vector<char> room;
    std::uint32_t loads = ~0u;
    std::uint32_t installed = ~0u;
    float spawn[3] = {};
    bool has_spawn = false;
    openrac::gaddr root = 0;   // of the level's collision, which the room took over
    std::size_t space = 0;     // its bytes
    std::uint32_t room_number = 0;
    int prop = -1;
    volatile Bridge* link = nullptr;
} g;

void show_room(const openrac::Mod& mod) {
    if (std::getenv("KH2_PICTURE")) return;  // KH2 draws the scenery
    if (g.prop >= 0) mod.prop_remove(g.prop);
    g.prop = mod.prop_create("room.glb");
    if (g.prop >= 0) {
        const float zero[3] = {0, 0, 0}, turn[4] = {0, 0, 0, 1};
        mod.prop_pose(g.prop, zero, turn);
        mod.prop_hide(g.prop, false);
    }
}

// A room entry includes a new spawn. A barrier change only replaces collision.
void swap_room(const openrac::Mod& mod, bool entering) {
    if (!g.link || g.installed != mod.play_status().loads || g.link->room_number == g.room_number) return;
    g.room_number = g.link->room_number;
    std::ifstream in(std::getenv("KH2_ROOM"), std::ios::binary);
    std::vector<char> room(std::istreambuf_iterator<char>(in), {});
    if (room.empty() || room.size() + kSpare > g.space) {
        mod.error("the room's new state cannot be used (" + std::to_string(room.size()) + " of " + std::to_string(g.space) + " bytes)");
        return;
    }
    g.room.swap(room);  // keep this room if RC2 reloads its level
    std::memcpy(mod.memory().pointer(g.root), g.room.data(), g.room.size());
    if (entering) {
        leave_room();
        show_room(mod);
        for (int i = 0; i < 3; ++i) g.spawn[i] = g.link->place_at[i];
        g.has_spawn = true;
    }
    g.link->room_applied = g.room_number;
    mod.info("KH2 room changed (" + std::to_string(g.room.size()) + " bytes, number " + std::to_string(g.room_number) + ")");
}

// The callback number agrees with the --control tick on OpenRAC 1.2.0. Count
// loading ticks too, but only write rows when the SDK can return a pose.
void record(openrac::Mod& mod, const char* path) {
    constexpr openrac::gaddr kGameFrame = 0x001A7390u;
    constexpr openrac::gaddr kAmmo = 0x00139688u;  // s32 indexed by item
    static std::ofstream out(path);
    if (!out) throw openrac::Error("cannot create KH2_TRACE");
    out << "tick,phase,x,y,z,yaw,vx,vy,vz,state,health,item,ammo,seq,frame,next_frame,"
           "anim_time,anim_speed,flags,game_frame,room_loaded\n";
    out << std::setprecision(9);
    mod.on_frame([&mod] {
        static unsigned tick = 0;
        ++tick;
        openrac_pose p{};
        if (!mod.hero_pose(p)) return;
        const auto read = [&](openrac::gaddr a) { return mod.memory().read<std::int32_t>(mod.relocate(a)); };
        const auto ammo = p.item > 0 && p.item < 64 ? read(kAmmo + 4u * p.item) : -1;
        const auto status = mod.play_status();
        out << tick << ',' << status.phase;
        for (float v : p.position) out << ',' << v;
        out << ',' << p.rotation[2];
        for (float v : p.velocity) out << ',' << v;
        out << ',' << p.state << ',' << p.health << ',' << p.item << ',' << ammo << ',' << p.seq
            << ',' << p.frame << ',' << p.next_frame << ',' << p.anim_time << ',' << p.anim_speed
            << ',' << p.flags << ',' << read(kGameFrame) << ',' << (status.loads == g.installed) << '\n';
    });
}

// bridge/guest.py steps this game only between a request and its answer, so the request does not change here.
volatile Bridge* share(openrac::Mod& mod, const char* path) {
    const int fd = open(path, O_RDWR | O_CLOEXEC);
    struct stat st{};
    const bool fits = fd >= 0 && fstat(fd, &st) == 0 && st.st_size == sizeof(Bridge);
    void* at = fits ? mmap(nullptr, sizeof(Bridge), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) : MAP_FAILED;
    if (fd >= 0) close(fd);
    if (at == MAP_FAILED) throw openrac::Error("cannot open KH2_BRIDGE");
    static volatile Bridge* link;
    link = g.link = static_cast<volatile Bridge*>(at);
    if (link->magic != RK_MAGIC || link->version != RK_VERSION) throw openrac::Error("KH2_BRIDGE has another version");
    mod.on_frame([&mod] {
        static std::uint32_t placed = link->place;
        swap_room(mod, link->place != placed);
        if (g.installed == mod.play_status().loads && link->place != placed) {
            placed = link->place;
            if (link->room_applied != link->room_number) return;
            const float at[3] = {link->place_at[0], link->place_at[1], link->place_at[2]};
            std::memcpy(mod.memory().pointer(mod.relocate(kHeroPos)), at, sizeof at);
        }
        // RC2's camera looks where KH2's does: his running is turned by its yaw, and while strafing he faces it
        // (run: a yaw written here steers both from the next tick). OpenRAC 1.2.0 has no camera_set in RC2.
        const float ahead[2] = {link->target[0] - link->eye[0], link->target[2] - link->eye[2]};  // RC2's x and y
        if (g.installed == mod.play_status().loads && link->camera_valid && std::hypot(ahead[0], ahead[1]) > 1.0f)
            mod.memory().write<float>(mod.relocate(kCameraYaw), std::atan2(ahead[1], ahead[0]));
        // The driver still turns the stick by the angle between the two cameras, which is now about 0.
        const float yaw = mod.memory().read<float>(mod.relocate(kCameraYaw));
        const bool known = g.installed == mod.play_status().loads && std::isfinite(yaw);
        link->view[0] = known ? std::cos(yaw) : 0.0f;
        link->view[1] = known ? std::sin(yaw) : 0.0f;
    });
    return link;
}



// Keep Oozla's large collision arena, but use Endako's colours in every
// lighting zone. Verify the whole original table before changing any bytes.
void light_rig(openrac::Mod& mod, const char* path) {
    constexpr openrac::gaddr kLights = 0x001c7240u;  // RC2 USA v1.01, level 1
    static char original[3 * 64], endako[64];
    std::ifstream in(path, std::ios::binary);
    if (!in.read(original, sizeof original).read(endako, sizeof endako)) return;
    mod.on_frame([&mod] {
        static std::uint32_t lit = ~0u;
        if (!placed(mod) || lit == g.installed) return;
        auto* table = static_cast<char*>(mod.memory().pointer(mod.relocate(kLights)));
        if (std::memcmp(table, original, sizeof original)) return;
        for (int i = 0; i < 3; ++i) std::memcpy(table + i * sizeof endako, endako, sizeof endako);
        lit = g.installed;
        mod.info("Endako lighting in place");
    });
}

void load(openrac::Mod& mod) {
    const char* trace = std::getenv("KH2_TRACE");
    if (trace) record(mod, trace);
    const char* drawn = std::getenv("KH2_PICTURE");
    if (const char* bridge = std::getenv("KH2_BRIDGE")) {
        auto* link = share(mod, bridge);
        if (drawn) picture(mod, link, drawn);
    }
    const char* path = std::getenv("KH2_ROOM");
    if (!path && trace) return;
    if (const char* rig = std::getenv("KH2_LIGHTS")) light_rig(mod, rig);
    strongest(mod);
    hud(mod);
    if (std::getenv("KH2_VOICES")) voices(mod);
    if (path == nullptr) throw openrac::Error("KH2_ROOM names no room");
    std::ifstream in(path, std::ios::binary);
    g.room.assign(std::istreambuf_iterator<char>(in), {});
    if (g.room.empty()) throw openrac::Error(std::string("cannot use the room ") + path);
    if (const char* at = std::getenv("KH2_SPAWN")) {
        g.has_spawn = std::sscanf(at, "%f,%f,%f", &g.spawn[0], &g.spawn[1], &g.spawn[2]) == 3;
        if (!g.has_spawn) throw openrac::Error("KH2_SPAWN is not x,y,z");
    }

    mod.on_frame([&mod] {
        const auto status = mod.play_status();
        const auto at = mod.relocate(kCollisionRoot);
        const auto root = mod.memory().read<openrac::gaddr>(at);
        if (root == 0 || status.loads == g.loads) return;  // no level yet, or ours already
        g.loads = status.loads;
        const std::size_t space = tree_size(mod.memory(), root);
        if (g.room.size() + kSpare > space) {
            mod.error("the room needs " + std::to_string(g.room.size() + kSpare) + " bytes, this level has " + std::to_string(space));
            return;
        }
        g.prop = -1;
        show_room(mod);
        std::memcpy(mod.memory().pointer(root), g.room.data(), g.room.size());
        g.root = root, g.space = space;
        if (g.link) {
            g.room_number = g.link->room_number;
            g.link->room_applied = g.room_number;
        }
        if (g.has_spawn) std::memcpy(mod.memory().pointer(mod.relocate(kHeroPos)), g.spawn, sizeof g.spawn);
        g.installed = status.loads;
        clear_level(mod);
        mod.info("KH2 room in place (" + std::to_string(g.room.size()) + " of " + std::to_string(space) + " bytes)");
    });
    mod.info("loaded");
}

}  // namespace

bool placed(const openrac::Mod& mod) { return g.installed == mod.play_status().loads; }

openrac::gaddr spare(const openrac::Mod& mod, std::size_t bytes) {
    if (!placed(mod) || g.space < kSpare || bytes + 16 > kSpare) return 0;
    return static_cast<openrac::gaddr>((g.root + g.space - kSpare + 15u) & ~15u);
}

OPENRAC_MOD_CPP("kh2-guest", "0.1.0", load)
