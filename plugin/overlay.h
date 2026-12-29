// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include "../bridge/picture.h"

// KH2's camera for one frame, in its live coordinates (right-handed, Y down).
typedef struct {
    float eye[3], target[3];
    float zoom[2];   // clip x and y of a point one unit aside and one unit ahead
    float depth[2];  // a point w ahead has the depth depth[0] + depth[1] / w
} View;

// What KH2 is drawing with at this moment. Its picture and depth are bound.
typedef struct {
    void *device, *queue, *list, *root;
    unsigned samples, width, height;
} Scene;

void overlay_start(volatile PictureHead *head, FILE *log);
// Watches the render targets made with this device's kind (all KH2 makes after it): 1 when watched.
int overlay_watch_device(void *device);
// Makes a device of D3D12's own for a moment, on a thread of its own, to watch KH2's before KH2 makes it. Logs the outcome.
int overlay_watch_early(void);
// Draws Ratchet into KH2's frame: behind what is nearer, and RC2's 2D over all. Leaves the list as it was.
// 1 when he is in it.
int overlay_draw(const Scene *scene, const View *view, uint32_t request);
void overlay_numbers(uint32_t *drawn, uint32_t *uploaded, uint32_t *failed, uint32_t *shadows);
// The part `box` of the layer world as KH2's camera sees it: corners (bottom left, bottom right, top left, top right)
// in clip space, and how far ahead of it each goes for one unit ahead of the guest's camera. 0 when all is behind it.
// A square of `radius` round `centre` on the floor (KH2's x-z plane), corners as overlay_corners'. 0 when all is behind.
int overlay_ground(const View *view, const float centre[3], float radius, float clip[4][4]);
int overlay_corners(const View *view, const PictureSlot *slot, const float box[4], float clip[4][4], float ahead[4]);
