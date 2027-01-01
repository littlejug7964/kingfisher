// SPDX-License-Identifier: MIT
// Makes JPEGs, 3D photos (MPO) of two of them, and PNGs from BMPs. Plain C, so that the tests can run it on a PC.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// How far things in the right picture are from where they are in the left one, over all: to the right and down
void photo_align(const uint16_t *left, const uint16_t *right, int w, int h, int *dx, int *dy);
// From RGB565. right: NULL for a flat photo. Returns a file from malloc, or NULL

// Screenshots of Luma3DS are BMPs, which are large and not shown by every program
bool bmp_is(const uint8_t *data, size_t n);
// As a PNG from malloc. NULL: not a plain BMP with 24 or 32 bits, too large, or no memory
uint8_t *bmp_to_png(const uint8_t *data, size_t n, int *size);

uint8_t *photo_make(const uint16_t *left, const uint16_t *right, int w, int h, int *size);
