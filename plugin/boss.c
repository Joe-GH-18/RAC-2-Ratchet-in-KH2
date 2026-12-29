// SPDX-License-Identifier: GPL-3.0-or-later
// A boss's HP is always shown. KH2 opens its foe gauge only on Sora's target, and only with an ability of his (bit 19 of
// his sheet's +0x1d0: 0x1403dd440, read); Ratchet's fights mostly have no target. The gauge is one object with three
// numbers: this opens it with KH2's own functions and keeps it at the boss's HP. A gauge KH2 has on a boss is left alone.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "addresses/steam_global_1_0_0_10.h"
#include "boss.h"
#include "hits.h"

static unsigned char *image;
static FILE *logfile;
static uint32_t shown;      // the boss's handle
static int32_t shown_most;  // what the gauge was opened with

typedef struct { uint32_t id; int32_t hp, most; int rank; } Boss;

static int bytes_at(uintptr_t at, void *out, size_t size) {
    SIZE_T n;
    return at && ReadProcessMemory(GetCurrentProcess(), (void *)at, out, size, &n) && n == size;
}

// 2 for the object types BOSS and L_BOSS, 1 for a foe that is only named as a boss (B_AL110, B_AL120 ...), else 0.
static int rank_of(uint32_t id) {
    uint32_t entry;
    unsigned char e[OBJECT_NAME + 2];
    if (!bytes_at(kh2_pointer(id) + FIGURE_OBJECT, &entry, 4) || !bytes_at(kh2_pointer(entry), e, sizeof e)) return 0;
    const int type = e[OBJECT_TYPE];
    if (type == OBJECT_BOSS || type == OBJECT_LARGE_BOSS) return 2;
    return type == OBJECT_FOE && !memcmp(e + OBJECT_NAME, "B_", 2);
}

static int signature(uint32_t rva, const unsigned char *first, size_t size) { return !memcmp(image + rva, first, size); }

int boss_start(unsigned char *module, FILE *log) {
    static const unsigned char open[] = GAUGE_OPEN_FIRST_BYTES, set[] = GAUGE_SET_FIRST_BYTES,
        damage[] = GAUGE_DAMAGE_FIRST_BYTES, close[] = GAUGE_CLOSE_FIRST_BYTES;
    image = module, logfile = log, shown = 0;
    const int found = signature(GAUGE_OPEN_RVA, open, sizeof open) && signature(GAUGE_SET_RVA, set, sizeof set)
        && signature(GAUGE_DAMAGE_RVA, damage, sizeof damage) && signature(GAUGE_CLOSE_RVA, close, sizeof close);
    if (!found) image = NULL;
    if (logfile) fprintf(logfile, "Boss gauge: %s\n", found ? "always shown" : "not as expected, left to KH2");
    return found;
}

uint32_t boss_shown(void) { return shown; }

void boss_frame(const volatile PictureHead *head, int free) {
    if (!image || !head || !free) return;
    uintptr_t gauge = 0, class = 0;
    int32_t value, most;
    unsigned char active;
    memcpy(&gauge, image + GAUGE_RVA, sizeof gauge);
    if (!bytes_at(gauge, &class, sizeof class) || class != (uintptr_t)image + GAUGE_CLASS_RVA
        || !bytes_at(gauge + GAUGE_VALUE, &value, 4) || !bytes_at(gauge + GAUGE_MOST, &most, 4)
        || !bytes_at(gauge + GAUGE_ACTIVE, &active, 1)) return;

    Boss best = {0}, now = {0};
    for (uint32_t i = 0; i < head->foes && i < RP_FOES; ++i) {
        Boss b = {head->foe[i].id, head->foe[i].hp, head->foe[i].max_hp, 0};
        uint32_t hidden;
        if (b.hp <= 0 || b.most <= 0 || !(b.rank = rank_of(b.id))) continue;
        if (!bytes_at(kh2_pointer(b.id) + FIGURE_STATE, &hidden, 4) || hidden & FIGURE_AWAY) continue;
        if (b.hp > b.most) b.hp = b.most;
        if (b.most > GAUGE_FULL) {  // the gauge has no room for more bars: the same share of the fullest it can show
            b.hp = (int32_t)((int64_t)b.hp * GAUGE_FULL / b.most), b.most = GAUGE_FULL;
            if (b.hp < 1) b.hp = 1;
        }
        if (active && value == b.hp && most == b.most) {  // right already, whoever opened it
            shown = b.id, shown_most = most;
            return;
        }
        if (b.id == shown) now = b;
        if (b.rank > best.rank || (b.rank == best.rank && b.most > best.most)) best = b;
    }
    if (!now.id) now = best;
    if (!now.id) {
        if (shown && active && most == shown_most) ((void (*)(uintptr_t))(void *)(image + GAUGE_CLOSE_RVA))(gauge);
        shown = 0;
        return;
    }
    if (now.id != shown && logfile)
        fprintf(logfile, "Boss gauge: %08x, HP %d of %d\n", now.id, now.hp, now.most);
    if (!active || now.id != shown || most != now.most)
        ((uintptr_t (*)(int32_t, int32_t))(void *)(image + GAUGE_OPEN_RVA))(now.hp, now.most);
    else
        ((void (*)(uintptr_t, int32_t))(void *)(image + (now.hp < value ? GAUGE_DAMAGE_RVA : GAUGE_SET_RVA)))(gauge, now.hp);
    shown = now.id, shown_most = now.most;
}
