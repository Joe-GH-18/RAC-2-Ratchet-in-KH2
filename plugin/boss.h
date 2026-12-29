// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
#include <stdio.h>
#include "../bridge/picture.h"

// KH2's own HP gauge for foes, always open on a living boss. 0 when KH2's code is not as expected: then nothing is done.
int boss_start(unsigned char *image, FILE *log);
// Each frame on KH2's thread, after hits_frame listed the foes. `free` is 1 while KH2 gives the player control.
void boss_frame(const volatile PictureHead *head, int free);
uint32_t boss_shown(void);  // the boss's handle, 0 none
