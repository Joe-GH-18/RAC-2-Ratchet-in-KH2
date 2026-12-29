// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdio.h>
#include "../bridge/picture.h"

// Ratchet's own save beside each KH2 slot (saves.c). Puts detours on KH2's save entry read and write; 0 when their code
// is not as expected (then Ratchet's state is not kept).
int saves_start(unsigned char *image, FILE *log);
// Each frame, on KH2's thread. in_game: KH2 is in a room, not at its title (area ff).
void saves_frame(volatile PictureHead *head, int in_game);
// The slot of a save entry's name ("BISLPM-66675FM-00": 0), -1 when it names none.
int saves_slot_of(const char *name);
