// SPDX-License-Identifier: MIT
// JPEG, PNG and GIF pictures. Plain C, so that the tests can run it on a PC.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PICTURE_PIXELS 1500000          // enough to zoom in
#define GIF_MOVES (640 * 480)                // pixels of the largest GIF that is played

typedef struct
{
    uint8_t *rgb;                       // from malloc, 3 bytes per pixel. Already multiplied by alpha
    uint8_t *alpha;                     // 1 byte per pixel, in the same block; NULL: nothing is transparent
    int w, h;                           // as it is here
    int full_w, full_h;                 // as it was sent
    bool moves;                         // a GIF with more frames; this is the first
} Picture;

// What the first bytes say about a file. NULL: it can be decoded, else why not
const char *picture_check(const uint8_t *data, size_t n);
// Uses at most memory bytes, and makes what has more than pixels smaller while decoding. *stop can be set from outside to give up soon. NULL: done, else why not
const char *picture_decode(const uint8_t *data, size_t n, size_t memory, int pixels, const volatile bool *stop, Picture *out);
