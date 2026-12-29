// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
#include <stdio.h>
#include "../bridge/picture.h"

#define HITS_LOGGED 12  // real hit records written to the log, for finding their fields

// Puts the detour on KH2's hit function. 0 when its code is not as expected: then nothing is changed.
int hits_start(unsigned char *image, FILE *log);
// Ratchet's hit on the figure with this handle, for `damage` HP, from the direction dx, dz (KH2's x and z). Through the
// figure's own way of taking a hit, so it reacts, dies, and gives what it gives. 1 when given; 0 when there is no pattern
// yet (none of Sora's party has hit anyone since the start), the figure is gone or already down.
// `kind` is RP_HIT_LIGHT or RP_HIT_HEAVY (bridge/picture.h).
int hits_give(uint32_t victim, int damage, float dx, float dz, uint32_t kind);
extern int16_t hits_heavy[2];  // the heavy hit's knockback, along the ground and up (ratchet.hit can try others)
uint32_t hits_count(void);
int hits_unit(void);  // HP of one wrench hit now, 0 before any hit was seen
int hits_ready(void);
// Each frame, on KH2's thread: the foes into the picture head, and the guest's new hits into KH2 while `playing`
// (else they are dropped).
void hits_frame(volatile PictureHead *head, int playing);
uint32_t hits_dropped(void);
// Leads KH2's function at `rva` to `detour`, if its first `moved` bytes (at least 14, whole instructions that do not
// depend on where they are) are `first`. Returns the trampoline: those bytes, then on in KH2. NULL: nothing changed.
void *detour_at(uint32_t rva, const unsigned char *first, size_t moved, const void *detour);
// A KH2 handle as a pointer, 0 for none.
uintptr_t kh2_pointer(uint32_t handle);
