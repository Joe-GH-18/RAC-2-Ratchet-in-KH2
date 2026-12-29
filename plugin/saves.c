// SPDX-License-Identifier: GPL-3.0-or-later
// Ratchet's own save beside each KH2 slot: his ammo and Quick Select ring, in ratchet-saves/slot-NN.bin beside the game.
// KH2's save format stays untouched.
//
// KH2's save entries have names ("BISLPM-66675FM-00" is slot 1, read as "/BISLPM-66675FM-00/BISLPM-66675FM-00"; -SYS
// and MareLauncher are not slots). Read in the test
// copy: an entry is read through 0x140100ef0 (index, dest, name, size), which looks it up and copies it out, and written
// through 0x140101590 (index, data, name, size), which copies it in and marks the index dirty. The load screen reads
// every slot's entry for its list, and the chosen one again as the game loads (seen: slot 1 read twice, nothing between
// that and play). So the slot in play is the last one read between the title (area ff) and play; a save menu in play
// reads all slots too, so reads in play count for nothing. A write of slot N is a save into N.
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <windows.h>

#include "addresses/steam_global_1_0_0_10.h"
#include "hits.h"
#include "saves.h"

typedef uint64_t (*Entry)(void *index, void *data, const char *name, uint64_t size);
static Entry original_read, original_write;
static FILE *logfile;
static volatile PictureHead *head;
static int last_read = -1, in_play = -1, at_title = 1;
static unsigned logged;

// The slot of a save entry's name, -1 when it names none.
int saves_slot_of(const char *name) {
    static const char prefix[] = "BISLPM-66675FM-";
    if (!name || IsBadReadPtr(name, 1)) return -1;
    const char *at = strrchr(name, '/');  // read: entries are read as "/NAME/NAME"
    at = at ? at + 1 : name;
    if (strncmp(at, prefix, sizeof prefix - 1)) return -1;
    at += sizeof prefix - 1;
    if (at[0] < '0' || at[0] > '9' || at[1] < '0' || at[1] > '9' || at[2]) return -1;
    return (at[0] - '0') * 10 + at[1] - '0';
}

static void file_of(int slot, char *path, size_t n) { snprintf(path, n, "ratchet-saves\\slot-%02d.bin", slot); }

static void keep(int slot) {
    if (!head || !head->kept_made) {
        if (logfile) fprintf(logfile, "Saves: slot %d written; Ratchet has told no state yet, none kept\n", slot + 1), fflush(logfile);
        return;
    }
    PictureKept state;
    memcpy(&state, (const void *)&head->kept, sizeof state);
    if (state.magic != RP_KEPT_MAGIC || state.bytes != sizeof state) return;
    char path[64], part[72];
    file_of(slot, path, sizeof path), snprintf(part, sizeof part, "%s.part", path);
    CreateDirectoryA("ratchet-saves", NULL);
    FILE *out = fopen(part, "wb");
    const int ok = out && fwrite(&state, sizeof state, 1, out) == 1;
    if (out) fclose(out);
    const int moved = ok && MoveFileExA(part, path, MOVEFILE_REPLACE_EXISTING);
    if (logfile) fprintf(logfile, "Saves: slot %d written; Ratchet's state %s %s\n", slot + 1, moved ? "kept in" : "NOT kept in", path), fflush(logfile);
}

static void restore(int slot) {
    char path[64];
    file_of(slot, path, sizeof path);
    PictureKept state;
    FILE *in = fopen(path, "rb");
    const int ok = in && fread(&state, sizeof state, 1, in) == 1 && state.magic == RP_KEPT_MAGIC && state.bytes == sizeof state;
    if (in) fclose(in);
    if (head) head->save_slot = slot;
    if (ok && head) {
        memcpy((void *)&head->restore, &state, sizeof state);
        MemoryBarrier();
        ++head->restore_made;
    }
    if (logfile) fprintf(logfile, "Saves: playing slot %d; %s\n", slot + 1, ok ? "Ratchet's state from it" : in ? "his file there is not his, he keeps his state" : "no file of his for it yet, he keeps his state"), fflush(logfile);
}

static uint64_t read_entry(void *index, void *data, const char *name, uint64_t size) {
    const int slot = saves_slot_of(name);
    if (slot >= 0 && at_title) last_read = slot;
    if (logfile && slot >= 0 && logged < 100) ++logged, fprintf(logfile, "Saves: slot %d read%s\n", slot + 1, at_title ? "" : " (in play: not a load)"), fflush(logfile);
    return original_read(index, data, name, size);
}

static uint64_t write_entry(void *index, void *data, const char *name, uint64_t size) {
    const uint64_t done = original_write(index, data, name, size);
    const int slot = saves_slot_of(name);
    if (slot >= 0) {
        in_play = slot;
        if (head) head->save_slot = slot;
        keep(slot);
    }
    return done;
}

void saves_frame(volatile PictureHead *picture, int in_game) {
    head = picture;
    if (!in_game) {
        if (!at_title) last_read = -1;
        at_title = 1;
        return;
    }
    if (!at_title) return;
    at_title = 0;
    if (last_read >= 0) {
        in_play = last_read;
        restore(last_read);
    } else if (head) {
        head->save_slot = in_play = -1;
        if (logfile) fprintf(logfile, "Saves: play began from no slot (a new game, or after a game over)\n"), fflush(logfile);
    }
    last_read = -1;
}

int saves_start(unsigned char *image, FILE *log) {
    logfile = log;
    static const unsigned char read_first[SAVE_READ_MOVED] = SAVE_READ_FIRST_BYTES;
    static const unsigned char write_first[SAVE_WRITE_MOVED] = SAVE_WRITE_FIRST_BYTES;
    (void)image;
    original_read = (Entry)detour_at(SAVE_READ_RVA, read_first, SAVE_READ_MOVED, (const void *)read_entry);
    original_write = original_read ? (Entry)detour_at(SAVE_WRITE_RVA, write_first, SAVE_WRITE_MOVED, (const void *)write_entry) : NULL;
    if (logfile)
        fprintf(logfile, "Saves: %s\n", original_read && original_write ? "watched; Ratchet's state goes beside each slot"
                                    : original_read ? "only reads watched (no write found): Ratchet's state is not kept"
                                                    : "not found: Ratchet's state is not kept");
    return original_read && original_write;
}
