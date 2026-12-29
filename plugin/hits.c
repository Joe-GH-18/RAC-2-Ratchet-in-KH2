// SPDX-License-Identifier: GPL-3.0-or-later
// KH2's hits on figures. Every hit a figure takes goes through one function, HIT_RVA (actor, damage record): reaction,
// sound, then the damage (0x1403d3ba0), then what follows from it. A detour on it lets us watch real records, and the
// plugin hands Ratchet's hits to KH2 through the same door.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "addresses/steam_global_1_0_0_10.h"
#include "hits.h"

typedef uintptr_t (*Hit)(void *actor, void *record);
static Hit original;  // the trampoline: the moved first bytes, then on in KH2
typedef void (*Damage)(void *actor, void *record);
static Damage original_damage;  // the same for DAMAGE_RVA
static unsigned char *image;
static FILE *logfile;
static int logged;

// Our own memory, reachable from KH2 by handle: it gets a free slot of the handle page table. The copies of an attack
// live here, so KH2 never follows a handle into something freed.
#define OURS_SLOT 63u
#define RECORD_BYTES 0x60u
#define INSTANCE_BYTES 0x100u
#define ATKP_BYTES 0x40u
static unsigned char *ours;
// The pattern of Ratchet's hits: a real hit's record, its attack instance and its atkp row (+0x20), copied while they
// live. Best a hit of Sora's party on a foe (PARTY); it is kept in TEMPLATE_FILE for later sessions, which may have no
// party (Roxas, alone in 12:15: every hit of Ratchet's was refused, live). Else a foe's hit on Sora (FOE).
enum { NONE, FOE, SAVED, PARTY };
static struct {
    int have;
    unsigned char record[RECORD_BYTES], instance[INSTANCE_BYTES], row[ATKP_BYTES];
} template;
#define TEMPLATE_FILE "ratchet-hit.bin"
#define TEMPLATE_MAGIC 0x31484b52u  // RKH1
static uint32_t hits_given, dropped, taken;
// What a wrench hit is worth: the median of the last hits of Sora's, else of his party's (Goofy's and the others' specials
// take ten times a normal hit, so the last one alone is no measure).
#define MEASURED 15
typedef struct { int hp[MEASURED], count, next; } Measure;
static Measure sora_hits, party_hits;
static void measure(Measure *m, int hp) { m->hp[m->next] = hp, m->next = (m->next + 1) % MEASURED, m->count += m->count < MEASURED; }
static int median(const Measure *m) {
    int sorted[MEASURED];
    memcpy(sorted, m->hp, sizeof sorted);
    for (int i = 1; i < m->count; ++i)
        for (int j = i; j > 0 && sorted[j - 1] > sorted[j]; --j) { const int t = sorted[j]; sorted[j] = sorted[j - 1], sorted[j - 1] = t; }
    return m->count ? sorted[m->count / 2] : 0;
}
// A few hits first: one special alone (Beast's took 124 of 193) would make every wrench hit one.
#define TRUSTED 5
int hits_unit(void) {
    return sora_hits.count >= TRUSTED ? median(&sora_hits) : party_hits.count >= TRUSTED ? median(&party_hits) : 0;
}

static uint32_t handle_of(const void *p) { return 0x80000000u | OURS_SLOT << 25 | (uint32_t)((const unsigned char *)p - ours); }
static uint32_t u32_at(uintptr_t at) { uint32_t v = 0; SIZE_T n; ReadProcessMemory(GetCurrentProcess(), (void *)at, &v, 4, &n); return v; }

// KH2 fills its page table after start, so our page is claimed on the first hit and checked again on each.
static int claim_page(void) {
    uint64_t slot;
    memcpy(&slot, image + HANDLE_PAGES_RVA + OURS_SLOT * 8, 8);
    if (ours && slot == (uintptr_t)ours) return 1;
    if (slot != ~0ull) {  // KH2's own (or not filled yet): leave it alone
        static int told;
        if (logfile && !told++) fprintf(logfile, "Hits: handle page %u is not free (%llx)\n", OURS_SLOT, (unsigned long long)slot);
        return 0;
    }
    for (int tries = 0; !ours && tries < 8; ++tries) {
        unsigned char *wide = VirtualAlloc(NULL, 0x4000000, MEM_RESERVE, PAGE_NOACCESS);
        if (!wide) return 0;
        const uintptr_t aligned = ((uintptr_t)wide + 0x1ffffff) & ~(uintptr_t)0x1ffffff;
        VirtualFree(wide, 0, MEM_RELEASE);
        unsigned char *at = VirtualAlloc((void *)aligned, 0x10000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (at == (unsigned char *)aligned) ours = at;
        else if (at) VirtualFree(at, 0, MEM_RELEASE);
    }
    if (!ours) return 0;
    const uint64_t page = (uintptr_t)ours;
    memcpy(image + HANDLE_PAGES_RVA + OURS_SLOT * 8, &page, 8);
    return 1;
}
static const unsigned char expected[HIT_MOVED] = HIT_FIRST_BYTES;

// A handle (32 bits, as on the PS2) as a pointer: page table entry or'd with the low 25 bits. 0 for none.
uintptr_t kh2_pointer(uint32_t handle) {
    if (!(handle >> 31)) return 0;
    uint64_t page;
    memcpy(&page, image + HANDLE_PAGES_RVA + ((handle >> 25) & 0x3f) * 8, 8);
    return page == ~0ull ? 0 : (uintptr_t)(page | (handle & 0x1ffffff));
}

static void dump(const char *what, uintptr_t at, size_t bytes) {
    unsigned char b[0x80];
    SIZE_T n = 0;
    if (bytes > sizeof b) bytes = sizeof b;
    if (!at || !ReadProcessMemory(GetCurrentProcess(), (void *)at, b, bytes, &n)) {
        fprintf(logfile, "  %s: none\n", what);
        return;
    }
    fprintf(logfile, "  %s %llx:", what, (unsigned long long)at);
    for (size_t i = 0; i < bytes; ++i) fprintf(logfile, "%s%02x", i % 16 ? " " : "\n   ", b[i]);
    fputc('\n', logfile);
}

// A real hit as the pattern: 1 when its instance and its row could be read.
static int take_pattern(const unsigned char *record, int kind) {
    uint32_t attack, row;
    memcpy(&attack, record + 0x1c, 4), memcpy(&row, record + 0x20, 4);
    const uintptr_t instance = kh2_pointer(attack), at = kh2_pointer(row);
    unsigned char copy[INSTANCE_BYTES], its_row[ATKP_BYTES];
    SIZE_T n;
    if (!instance || !at || !ReadProcessMemory(GetCurrentProcess(), (void *)instance, copy, INSTANCE_BYTES, &n)
        || !ReadProcessMemory(GetCurrentProcess(), (void *)at, its_row, ATKP_BYTES, &n)) return 0;
    const int was = template.have;
    memcpy(template.instance, copy, sizeof copy), memcpy(template.row, its_row, sizeof its_row);
    memcpy(template.record, record, RECORD_BYTES);
    template.have = kind;
    if (kind == PARTY && was != PARTY) {
        FILE *out = fopen(TEMPLATE_FILE ".part", "wb");
        const uint32_t magic = TEMPLATE_MAGIC;
        if (out) {
            const int ok = fwrite(&magic, 4, 1, out) && fwrite(template.record, RECORD_BYTES, 1, out)
                && fwrite(template.instance, INSTANCE_BYTES, 1, out) && fwrite(template.row, ATKP_BYTES, 1, out);
            if (!fclose(out) && ok) MoveFileExA(TEMPLATE_FILE ".part", TEMPLATE_FILE, MOVEFILE_REPLACE_EXISTING);
        }
    }
    if (logfile && kind != was)
        fprintf(logfile, "Hits: Ratchet's hits follow %s\n", kind == PARTY ? "a hit of Sora's party" : "a foe's hit on Sora"), fflush(logfile);
    return 1;
}

static void load_pattern(void) {
    FILE *in = fopen(TEMPLATE_FILE, "rb");
    uint32_t magic = 0;
    if (!in) return;
    if (fread(&magic, 4, 1, in) && magic == TEMPLATE_MAGIC && fread(template.record, RECORD_BYTES, 1, in)
        && fread(template.instance, INSTANCE_BYTES, 1, in) && fread(template.row, ATKP_BYTES, 1, in))
        template.have = SAVED;
    fclose(in);
    if (logfile && template.have) fprintf(logfile, "Hits: Ratchet's hits follow a hit of Sora's party from before\n");
}

// A hit by one of Sora's party on someone else becomes the pattern for Ratchet's. Its attack instance (+0x1c) is
// freed after the swing, so a copy of it is kept. Returns where the HP it takes is to be counted, or NULL.
static Measure *learn(const unsigned char *record) {
    uint32_t by, on, attack;
    memcpy(&by, record + 0x10, 4), memcpy(&on, record + 0x14, 4), memcpy(&attack, record + 0x1c, 4);
    int ours_hit = 0;
    for (int i = 0; i < 3; ++i) {
        uintptr_t member;
        memcpy(&member, image + PARTY_RVA + i * 8, 8);
        if (member && u32_at(member + 4) == by) ours_hit = 1;
        if (member && u32_at(member + 4) == on) return NULL;  // a hit on the party
    }
    uintptr_t sora;
    memcpy(&sora, image + PARTY_RVA, 8);
    // Not +0x28: KH2 works the HP out from it later (a hit of Beast's said 263 and left a Heartless of 193 alive).
    Measure *count = !ours_hit || record[0x25] ? NULL : sora && u32_at(sora + 4) == by ? &sora_hits : &party_hits;
    (void)attack;
    if (ours_hit) take_pattern(record, PARTY);
    return count;
}

static uintptr_t sheet_of(void *actor) {
    uintptr_t sheet = 0;
    SIZE_T n;
    if (!actor || !ReadProcessMemory(GetCurrentProcess(), (char *)actor + SHEET_OFFSET, &sheet, 8, &n)) return 0;
    return sheet;
}

static int hp_of(void *actor) {
    const uintptr_t sheet = sheet_of(actor);
    return sheet ? (int)u32_at(sheet) : -1;
}

static void set_hp(uintptr_t sheet, int hp) {
    const uint32_t value = (uint32_t)hp;
    SIZE_T n;
    WriteProcessMemory(GetCurrentProcess(), (void *)sheet, &value, 4, &n);
}

// Hits Sora took since the last frame, for the guest: Ratchet flinches in RC2. Filled on KH2's thread, read by hits_frame.
static struct { float from[2]; int damage; } hurts[RP_HURTS];
static uint32_t hurts_seen;
static volatile int ratchet_active;
static int reduced_damage(int hp) {
    if (hp <= 0) return hp;
    return hp > 8 ? hp - 8 : 1;
}

static volatile int shielded;  // RC2's shield is up (the guest says so) while Ratchet plays: Sora keeps his HP

static uintptr_t hit(void *actor, void *record) {
    Measure *count = record && (!ours || (unsigned char *)record - ours >= 0x10000) ? learn(record) : NULL;  // not ours
    const int before = count ? hp_of(actor) : -1;
    if (logfile && logged < HITS_LOGGED) {
        ++logged;
        uint32_t r[16];
        memcpy(r, record, sizeof r);
        fprintf(logfile, "Hit on actor %llx (handle %08x):\n", (unsigned long long)(uintptr_t)actor, *(uint32_t *)((char *)actor + 4));
        dump("record", (uintptr_t)record, 0x60);
        dump("+0x1c", kh2_pointer(r[0x1c / 4]), 0x40);
        uintptr_t by = kh2_pointer(r[0x1c / 4]);
        if (by) dump("+0x1c then +0xc", kh2_pointer(*(uint32_t *)(by + 0xc)), 0x10);
        dump("+0x20", kh2_pointer(r[0x20 / 4]), 0x40);
        fflush(logfile);
    }
    const uintptr_t result = original(actor, record);
    const int after = before > 0 ? hp_of(actor) : -1;  // KH2 takes the HP inside this call (write watch, live)
    if (after >= 0 && after < before && before - after < 100000) measure(count, before - after);
    return result;
}

// Every hit's HP. On Sora: told to the guest (Ratchet flinches), and while RC2's shield is up Sora goes in with his most
// HP, so it can neither kill him nor start KH2's death, and comes out with the HP he had. The damage still counts, for the
// guest to wear RC2's shield with.
static void damage(void *actor, void *record) {
    uintptr_t sora;
    memcpy(&sora, image + PARTY_RVA, 8);
    const int on_sora = sora && (uintptr_t)actor == sora, sora_before = on_sora ? hp_of(actor) : -1;
    if (on_sora && template.have == NONE && record) take_pattern(record, FOE);
    const uintptr_t sheet = on_sora && sora_before > 0 && shielded ? sheet_of(actor) : 0;
    const int most = sheet ? (int)u32_at(sheet + 4) : 0, sora_in = most > 0 ? most : sora_before;
    if (sheet && most > 0) set_hp(sheet, most);
    // Reduce before KH2 checks for death. The caller may reuse this record.
    unsigned char *amount = on_sora && ratchet_active && record ? (unsigned char *)record + 0x28 : NULL;
    int32_t raw = 0;
    if (amount) {
        memcpy(&raw, amount, 4);
        const int32_t reduced = reduced_damage(raw);
        memcpy(amount, &reduced, 4);
    }
    original_damage(actor, record);
    if (amount) memcpy(amount, &raw, 4);
    if (on_sora && sora_before > 0) {
        const int sora_out = hp_of(actor), taken = sora_in - sora_out, sora_after = sora_before - taken;
        if (sheet && most > 0) set_hp(sheet, sora_before);
        if (taken > 0 && taken < 100000) {
            float toward[4];
            memcpy(toward, record, sizeof toward);  // +0: the way the hit pushes, x, 0, z
            const int i = hurts_seen++ % RP_HURTS;
            hurts[i].from[0] = isfinite(toward[0]) ? toward[0] : 0, hurts[i].from[1] = isfinite(toward[2]) ? toward[2] : 0;
            hurts[i].damage = taken;
            if (logfile && hurts_seen <= HITS_LOGGED)
                fprintf(logfile, "Hurt: Sora %d -> %d%s, pushed %.2f,%.2f\n", sora_before, sora_after, sheet ? " (shielded, kept)" : "",
                        toward[0], toward[2]), fflush(logfile);
        }
    }
}

typedef uintptr_t (*Receive)(void *controller, void *actor, void *record);

// The record's +0x20 is the handle of the attack's row of 00battle's atkp; its flags at +0x12 (OpenKH: 0x20 Kill Boss).
// A figure KH2 keeps alive (bosses: its status bits at +0xd10, read 0x1403d2a20 and 0x1403d35f0) dies only to an attack
// with Kill Boss (0x1403cede0), which KH2 gives its finishers. Ratchet's hits use a copy of the row with it set, so his
// weapons finish a boss without a combo finisher. The row is the pattern's, as it was read with it.
#define ATKP_FLAGS 0x12u
#define ATKP_KILL_BOSS 0x20u
#define ATKP_AT 0x2000u  // in our page, after the instance (0) and the record (0x1000)
// How a foe takes a hit (its reaction +0x0a, effect +0x0b, knockback +0x0c/+0x0e, and +0x2a, 10 or 20 in each of
// Sora's Keyblade hits) is in the row. The pattern's is a party member's or a foe's: Donald's row 0/146 has knockback
// 0,0 and +0x2a 0, and KH2's foes took Ratchet's hits without reacting (live, user). So his hits use the row of a hit
// of Sora's combo, 0/9 (power 65, reaction 3, knockback 32767,0, +0x2a 10), found once in the attack table.
#define ATKP_ROW 0x30u
#define SORA_SUB 0u
#define SORA_ID 9u
// Its knockback (+0x0c, i16) is 32767: foes reacted, but were thrown far by every shot (live, user). Sora's lightest
// combo hit (0/22) has 25; Ratchet's guns hit many times a second, so less.
#define ATKP_KNOCKBACK 0x0cu
#define KNOCKBACK 12
// The wrench is one hit at a time, so its foe is pushed a little more than by a shot: as by Sora's lightest hit. 150 was
// far too much (live, user, 2026-12-23). Measured on bb00's Heartless (test copy): the foe
// slides about as many of KH2's units as this in half a second: 12 moved it 2, 60 36, 200 200, 600 560, 2000 1900.
int16_t hits_heavy[2] = {25, 0};
static int sora_row(unsigned char row[ATKP_ROW]) {
    static int found = -1;  // -1 not yet looked for in this table, 0 none, 1 in `kept`
    static unsigned char kept[ATKP_ROW];
    static uintptr_t looked_in;
    uintptr_t bar = 0;
    unsigned char head[16 + 16 * 32];
    SIZE_T n;
    memcpy(&bar, image + BTL0_RVA, 8);
    if (!bar) return 0;
    if (bar != looked_in) found = -1, looked_in = bar;
    if (found >= 0) return found && (memcpy(row, kept, ATKP_ROW), 1);
    found = 0;
    if (!ReadProcessMemory(GetCurrentProcess(), (void *)bar, head, sizeof head, &n) || memcmp(head, "BAR\1", 4)) return 0;
    uint32_t entries;
    memcpy(&entries, head + 4, 4);
    for (uint32_t i = 0; i < entries && i < 32; ++i) {
        if (memcmp(head + 16 + 16 * i + 4, "atkp", 4)) continue;
        uint32_t at, count = 0;
        memcpy(&at, head + 16 + 16 * i + 8, 4);
        const uintptr_t table = kh2_pointer(at);
        if (!table || !ReadProcessMemory(GetCurrentProcess(), (void *)(table + 4), &count, 4, &n)) return 0;
        for (uint32_t r = 0; r < count && r < 8192; ++r) {
            uint16_t key[2];
            if (!ReadProcessMemory(GetCurrentProcess(), (void *)(table + 8 + ATKP_ROW * r), key, 4, &n)) return 0;
            if (key[0] != SORA_SUB || key[1] != SORA_ID) continue;
            if (!ReadProcessMemory(GetCurrentProcess(), (void *)(table + 8 + ATKP_ROW * r), kept, ATKP_ROW, &n)) return 0;
            found = 1;
            if (logfile) fprintf(logfile, "Hits: Ratchet's hits land as Sora's combo hit (atkp %u/%u, row %u)\n", SORA_SUB, SORA_ID, r), fflush(logfile);
            memcpy(row, kept, ATKP_ROW);
            return 1;
        }
    }
    if (logfile) fprintf(logfile, "Hits: no atkp %u/%u: Ratchet's hits land as the pattern's\n", SORA_SUB, SORA_ID), fflush(logfile);
    return 0;
}

static uint32_t killing_row(uint32_t kind) {
    unsigned char *copy = ours + ATKP_AT;
    memcpy(copy, template.row, ATKP_BYTES);
    if (sora_row(copy)) {  // the whole row: its team is the player's too, where the pattern may be a foe's
        const int16_t light[2] = {KNOCKBACK, 0};
        memcpy(copy + ATKP_KNOCKBACK, kind == RP_HIT_HEAVY ? hits_heavy : light, sizeof light);
    }
    copy[ATKP_FLAGS] |= ATKP_KILL_BOSS;
    return handle_of(copy);
}

int hits_give(uint32_t victim, int damage, float dx, float dz, uint32_t kind) {
    const uintptr_t actor = kh2_pointer(victim);
    uintptr_t sora, sheet;
    memcpy(&sora, image + PARTY_RVA, 8);
    if (!template.have || !claim_page() || !actor || !sora || damage <= 0 || u32_at(actor + 4) != victim) return 0;
    SIZE_T n;
    if (!ReadProcessMemory(GetCurrentProcess(), (void *)(actor + SHEET_OFFSET), &sheet, 8, &n) || !sheet || (int)u32_at(sheet) <= 0) return 0;
    const uintptr_t controller = kh2_pointer(u32_at(actor));
    uintptr_t table = 0;
    Receive receive = NULL;
    if (!controller || !ReadProcessMemory(GetCurrentProcess(), (void *)controller, &table, 8, &n)
        || !ReadProcessMemory(GetCurrentProcess(), (void *)(table + RECEIVE_SLOT), &receive, 8, &n) || !receive) return 0;
    const uint32_t me = u32_at(sora + 4);
    unsigned char *instance = ours, *record = ours + 0x1000;  // KH2 is done with both when the call returns
    memcpy(instance, template.instance, INSTANCE_BYTES);
    memcpy(instance + 0xc, &me, 4), memcpy(instance + 0x10, &me, 4);  // whose attack it is
    memcpy(record, template.record, RECORD_BYTES);
    const float length = sqrtf(dx * dx + dz * dz), toward[4] = {length > 0 ? dx / length : 0, 0, length > 0 ? dz / length : 1, 1};
    const uint32_t clear = 0, attack = handle_of(instance);
    const uint64_t nowhere = 0;  // +0x30: where it struck, freed after the swing; without it KH2 asks the figure
    memcpy(record, toward, 16);
    memcpy(record + 0x10, &me, 4), memcpy(record + 0x14, &victim, 4), memcpy(record + 0x18, &clear, 4);
    memcpy(record + 0x1c, &attack, 4), memcpy(record + 0x28, &damage, 4), memcpy(record + 0x30, &nowhere, 8);
    record[0x25] = 0;  // HP
    const uint32_t row = killing_row(kind);  // the pattern's own may be gone, or from another session
    memcpy(record + 0x20, &row, 4);
    const int before = (int)u32_at(sheet);
    receive((void *)controller, (void *)actor, record);
    if (logfile && hits_given < 4096) fprintf(logfile, "Hits: %08x took %d, HP %d -> %d\n", victim, damage, before, (int)u32_at(sheet));
    ++hits_given;
    return 1;
}

uint32_t hits_count(void) { return hits_given; }
uint32_t hits_dropped(void) { return dropped; }

static int foe_of(uint32_t sheet_at, PictureFoe *out, const uint32_t party[3]) {
    const uintptr_t sheet = (uintptr_t)image + sheet_at;
    int32_t hp[2];
    memcpy(hp, (void *)sheet, 8);
    const uint32_t id = u32_at(sheet + SHEET_OWNER);
    if (hp[0] <= 0 || hp[1] <= 0 || !id || id == party[0] || id == party[1] || id == party[2]) return 0;
    const uintptr_t actor = kh2_pointer(id);
    uintptr_t its_sheet = 0;
    float at[3];
    SIZE_T n;
    if (!actor || u32_at(actor + 4) != id || !ReadProcessMemory(GetCurrentProcess(), (void *)(actor + SHEET_OFFSET), &its_sheet, 8, &n)
        || its_sheet != sheet || !ReadProcessMemory(GetCurrentProcess(), (void *)(actor + POSITION_OFFSET), at, 12, &n)) return 0;
    for (int i = 0; i < 3; ++i)
        if (!isfinite(at[i]) || fabsf(at[i]) > 1e6f) return 0;
    memset(out, 0, sizeof *out);
    out->id = id, out->hp = hp[0], out->max_hp = hp[1];
    memcpy(out->at, at, 12);
    return 1;
}

// KH2's MP orbs as Ratchet's ammo. While he plays Sora casts nothing (his pad is muted), so what raises Sora's MP (+0x180
// of his sheet, the most at +0x184: read in the test copy, 120 of 120) is an orb or an Ether. Each frame the rise over half of his most is
// counted into head->mp_gained and his MP put back to that half: it never fills, so no orb is lost to a full bar, and
// it never empties, so KH2's MP Charge never starts. The first frame of each stretch of play only sets the half.
static void mp_orbs(volatile PictureHead *head, uintptr_t sheet, int playing) {
    static int primed;
    const int most = sheet ? (int)u32_at(sheet + SHEET_MAX_MP) : 0, mp = sheet ? (int)u32_at(sheet + SHEET_MP) : -1;
    head->sora_max_mp = most > 0 && most <= 10000 ? most : 0;
    if (!playing || !head->sora_max_mp || mp < 0 || mp > most) {
        primed = 0;
        return;
    }
    const int half = most / 2 > 0 ? most / 2 : 1;
    if (primed && mp > half) head->mp_gained += (uint32_t)(mp - half);
    if (mp != half) {
        const uint32_t value = (uint32_t)half;
        SIZE_T n;
        WriteProcessMemory(GetCurrentProcess(), (void *)(sheet + SHEET_MP), &value, 4, &n);
    }
    primed = 1;
}

void hits_frame(volatile PictureHead *head, int playing) {
    ratchet_active = head && image && playing;
    if (!head || !image) return;
    uint32_t party[3] = {0};
    for (int i = 0; i < 3; ++i) {
        uintptr_t member;
        memcpy(&member, image + PARTY_RVA + i * 8, 8);
        if (member) party[i] = u32_at(member + 4);
    }
    PictureFoe foes[RP_FOES];
    uint32_t count = 0;
    for (uint32_t at = SHEET_FIRST; at < SHEET_END && count < RP_FOES; at += SHEET_STRIDE)
        count += (uint32_t)foe_of(at, &foes[count], party);
    for (uint32_t i = 0; i < count; ++i) head->foe[i] = foes[i];
    head->foes = count;
    MemoryBarrier();
    ++head->foes_frame;

    uintptr_t sora, sheet = 0;
    SIZE_T n;
    memcpy(&sora, image + PARTY_RVA, 8);
    const int known = sora && ReadProcessMemory(GetCurrentProcess(), (void *)(sora + SHEET_OFFSET), &sheet, 8, &n) && sheet
        && sheet >= (uintptr_t)image + SHEET_FIRST && sheet < (uintptr_t)image + SHEET_END;
    shielded = playing && head->shield == 1;
    head->sora_hp = known ? (int32_t)u32_at(sheet) : 0;
    head->sora_max_hp = known ? (int32_t)u32_at(sheet + 4) : 0;
    mp_orbs(head, known ? sheet : 0, playing);
    for (uint32_t i = head->hurts_made; i != hurts_seen; ++i) {
        volatile PictureHurt *h = &head->hurt[i % RP_HURTS];
        h->from[0] = hurts[i % RP_HURTS].from[0], h->from[1] = hurts[i % RP_HURTS].from[1], h->damage = hurts[i % RP_HURTS].damage;
    }
    MemoryBarrier();
    head->hurts_made = hurts_seen;

    const uint32_t made = head->hits_made;
    MemoryBarrier();
    if (made - taken > RP_HITS) dropped += made - taken - RP_HITS, taken = made - RP_HITS;  // the ring went round
    for (; taken != made; ++taken) {
        const volatile PictureHit *h = &head->hit[taken % RP_HITS];
        const uint32_t id = h->id;
        const uint32_t kind = head->hit_kind[taken % RP_HITS];
        const float strength = h->strength, from[2] = {h->from[0], h->from[1]};
        int max_hp = 0;
        for (uint32_t i = 0; i < count; ++i)
            if (foes[i].id == id) max_hp = foes[i].max_hp;
        const float amount = strength;  // KH2's HP, as the guest weighed the weapon (guest/src/foes.cpp round_hp)
        const int damage = !isfinite(amount) || amount <= 0 ? 0 : amount < 1 ? 1 : amount > 99999 ? 99999 : (int)(amount + .5f);
        if (!playing || !max_hp || !damage || !hits_give(id, damage, from[0], from[1], kind)) ++dropped;
    }
}
int hits_ready(void) { return template.have; }

// Leads KH2's function at `rva` to `detour`, if its first `moved` bytes (at least 14, whole instructions that do not
// depend on where they are) are `first`. Returns the trampoline: those bytes, then on in KH2. NULL: nothing changed.
void *detour_at(uint32_t rva, const unsigned char *first, size_t moved, const void *detour) {
    unsigned char *at = image + rva;
    if (moved < 14 || memcmp(at, first, moved)) return NULL;
    unsigned char *jump = VirtualAlloc(NULL, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!jump) return NULL;
    // Trampoline: the moved bytes, then jmp [rip] to the rest.
    static const unsigned char far_jump[6] = {0xff, 0x25};
    const void *rest = at + moved;
    memcpy(jump, at, moved), memcpy(jump + moved, far_jump, 6), memcpy(jump + moved + 6, &rest, 8);
    DWORD old;
    if (!VirtualProtect(at, moved, PAGE_EXECUTE_READWRITE, &old)) return VirtualFree(jump, 0, MEM_RELEASE), NULL;
    memcpy(at, far_jump, 6), memcpy(at + 6, &detour, 8);
    memset(at + 14, 0xcc, moved - 14);  // never run: the jump leaves first
    VirtualProtect(at, moved, old, &old);
    FlushInstructionCache(GetCurrentProcess(), at, moved);
    return jump;
}

int hits_start(unsigned char *base, FILE *log) {
    image = base, logfile = log;
    load_pattern();
    static const unsigned char damage_first[DAMAGE_MOVED] = DAMAGE_FIRST_BYTES;
    original_damage = (Damage)detour_at(DAMAGE_RVA, damage_first, DAMAGE_MOVED, (const void *)damage);
    if (logfile) fprintf(logfile, "Hits on Sora: %s\n", original_damage ? "watched" : "not found: no shield, no flinch");
    original = (Hit)detour_at(HIT_RVA, expected, HIT_MOVED, (const void *)hit);
    return original != NULL;
}
