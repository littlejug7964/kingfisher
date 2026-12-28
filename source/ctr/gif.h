// SPDX-License-Identifier: MIT
// Reads a GIF one frame after the other, so that only the current one is in
// memory. Plain C, so that the tests can run it on a PC.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define GIF_DOTS 4000000                // larger ones are refused

typedef struct Gif Gif;

bool gif_is(const uint8_t *data, size_t n);
bool gif_size(const uint8_t *data, size_t n, int *w, int *h);
// The data has to stay until gif_close(). NULL: not a usable GIF, or no memory
Gif *gif_open(const uint8_t *data, size_t n);
// Draws the next frame. Returns how long it stays, in ms, or 0 when there are no more
int  gif_next(Gif *g);
void gif_rewind(Gif *g);
const uint8_t *gif_rgb(const Gif *g);   // 3 bytes per pixel, in the size of the whole picture
const uint8_t *gif_alpha(const Gif *g); // 1 byte per pixel: 255, or 0 where one sees through and the colour is black
void gif_close(Gif *g);
