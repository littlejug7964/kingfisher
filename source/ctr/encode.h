// SPDX-License-Identifier: MIT
// Makes JPEGs, and 3D photos (MPO) of two of them. Plain C, so that the tests can run it on a PC.
#pragma once
#include <stdbool.h>
#include <stdint.h>

// How far things in the right picture are from where they are in the left one, over all: to the right and down
void photo_align(const uint16_t *left, const uint16_t *right, int w, int h, int *dx, int *dy);
// From RGB565. right: NULL for a flat photo. Returns a file from malloc, or NULL
uint8_t *photo_make(const uint16_t *left, const uint16_t *right, int w, int h, int *size);
