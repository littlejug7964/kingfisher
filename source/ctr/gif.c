// SPDX-License-Identifier: MIT
#include "gif.h"
#include <stdlib.h>
#include <string.h>

#define MAX_CODES   4096
#define FRAME_DOTS  GIF_DOTS            // a frame can be larger than the picture

struct Gif
{
    const uint8_t *data;
    size_t n, at, first;
    int w, h;
    uint8_t *rgb, *alpha;               // alpha: in the same block, behind the colours
    uint8_t *kept;                      // what the current frame covered, if it wants that back
    uint8_t global[768];
    int  undo, ux, uy, uw, uh;          // what becomes of the current frame: 2 clear, 3 put back

    // LZW
    size_t block;                       // left of the current piece
    unsigned bits;
    int  have;
    uint16_t before[MAX_CODES];
    uint8_t  last[MAX_CODES], stack[MAX_CODES + 1];
};

static int get(Gif *g) { return g->at < g->n ? g->data[g->at++] : -1; }

static int get16(Gif *g)
{
    int a = get(g), b = get(g);
    return a < 0 || b < 0 ? -1 : a | b << 8;
}

static void skip_blocks(Gif *g)
{
    for (int n; (n = get(g)) > 0;)
        g->at = (size_t)n < g->n - g->at ? g->at + n : g->n;
}

bool gif_is(const uint8_t *d, size_t n) { return n >= 6 && (!memcmp(d, "GIF87a", 6) || !memcmp(d, "GIF89a", 6)); }

bool gif_size(const uint8_t *d, size_t n, int *w, int *h)
{
    if (n < 13 || !gif_is(d, n))
        return false;
    *w = d[6] | d[7] << 8;
    *h = d[8] | d[9] << 8;
    return *w && *h;
}

static bool palette(Gif *g, uint8_t *to, int flags)
{
    size_t size = 3u << ((flags & 7) + 1);
    memset(to, 0, 768);
    if (!(flags & 0x80))
        return false;
    if (size > g->n - g->at)
        size = g->n - g->at;
    memcpy(to, g->data + g->at, size);
    g->at += size;
    return true;
}

void gif_rewind(Gif *g)
{
    g->at = g->first;
    g->undo = 0;
    memset(g->rgb, 0, (size_t)g->w * g->h * 4);
}

Gif *gif_open(const uint8_t *data, size_t n)
{
    int w, h;
    if (!gif_size(data, n, &w, &h) || w > GIF_DOTS / h)
        return NULL;
    Gif *g = calloc(1, sizeof(*g));
    if (!g)
        return NULL;
    g->data = data;
    g->n = n;
    g->w = w;
    g->h = h;
    g->rgb = malloc((size_t)w * h * 4);
    if (!g->rgb)
    {
        gif_close(g);
        return NULL;
    }
    g->alpha = g->rgb + (size_t)w * h * 3;
    g->at = 13;
    palette(g, g->global, data[10]);
    g->first = g->at;
    gif_rewind(g);
    return g;
}

void gif_close(Gif *g)
{
    if (!g)
        return;
    free(g->rgb);
    free(g->kept);
    free(g);
}

const uint8_t *gif_rgb(const Gif *g) { return g->rgb; }
const uint8_t *gif_alpha(const Gif *g) { return g->alpha; }

// A code of size bits, or -1 at the end
static int code(Gif *g, int size)
{
    while (g->have < size)
    {
        if (!g->block)
        {
            int n = get(g);
            if (n <= 0)
            {
                g->at -= n == 0;        // the end mark is for skip_blocks()
                return -1;
            }
            g->block = n;
        }
        int v = get(g);
        if (v < 0)
            return -1;
        g->block--;
        g->bits |= (unsigned)v << g->have;
        g->have += 8;
    }
    int v = g->bits & ((1u << size) - 1);
    g->bits >>= size;
    g->have -= size;
    return v;
}

typedef struct { int x, y, w, h, i, row, pass, clear; const uint8_t *colours; } Frame;

// false: the frame is full
static bool dot(Gif *g, Frame *f, int c)
{
    int x = f->x + f->i, y = f->y + f->row;
    if (c != f->clear && x < g->w && y < g->h)
    {
        size_t at = (size_t)y * g->w + x;
        memcpy(g->rgb + at * 3, f->colours + c * 3, 3);
        g->alpha[at] = 255;
    }
    if (++f->i < f->w)
        return true;
    f->i = 0;
    if (f->pass < 0)
        return ++f->row < f->h;
    // Interlaced: every 8th row, those between, and so on
    static const uint8_t start[4] = {0, 4, 2, 1}, step[4] = {8, 8, 4, 2};
    f->row += step[f->pass];
    while (f->row >= f->h && ++f->pass < 4)
        f->row = start[f->pass];
    return f->pass < 4;
}

static void unpack(Gif *g, Frame *f, int bits)
{
    int clear = 1 << bits, next = clear + 2, size = bits + 1, old = -1, first = 0;
    g->block = 0;
    g->bits = 0;
    g->have = 0;
    for (int c; (c = code(g, size)) >= 0 && c != clear + 1;)
    {
        if (c == clear)
        {
            next = clear + 2;
            size = bits + 1;
            old = -1;
            continue;
        }
        if (c > next || (c == next && old < 0) || (old < 0 && c >= clear))
            return;                     // damaged
        int n = 0, k = c;
        if (c == next)                  // not known yet: the one before and its first dot again
        {
            g->stack[n++] = first;
            k = old;
        }
        for (; k >= clear + 2; k = g->before[k])
            g->stack[n++] = g->last[k];
        g->stack[n++] = first = k;
        if (old >= 0 && next < MAX_CODES)
        {
            g->before[next] = old;
            g->last[next++] = first;
            if (next == 1 << size && size < 12)
                size++;
        }
        old = c;
        while (n)
            if (!dot(g, f, g->stack[--n]))
                return;
    }
}

static void undo(Gif *g)
{
    for (int y = g->uy; g->undo && y < g->uy + g->uh; y++)
    {
        size_t at = (size_t)y * g->w + g->ux, a = (size_t)g->w * g->h * 3 + at;
        at *= 3;
        if (g->undo == 2)
        {
            memset(g->rgb + at, 0, g->uw * 3);
            memset(g->rgb + a, 0, g->uw);
        }
        else
        {
            memcpy(g->rgb + at, g->kept + at, g->uw * 3);
            memcpy(g->rgb + a, g->kept + a, g->uw);
        }
    }
    g->undo = 0;
}

int gif_next(Gif *g)
{
    int delay = 0, then = 0, clear = -1;
    for (int what; (what = get(g)) >= 0 && what != 0x3B;)
    {
        if (what == 0x21)
        {
            if (get(g) == 0xF9 && g->n - g->at > 4 && g->data[g->at] == 4)
            {
                const uint8_t *p = g->data + g->at + 1;
                then = p[0] >> 2 & 7;
                delay = (p[1] | p[2] << 8) * 10;
                clear = p[0] & 1 ? p[3] : -1;
            }
            skip_blocks(g);
            continue;
        }
        if (what != 0x2C)
            continue;                   // some files have zeros between the parts

        uint8_t own[768];
        Frame f = {.clear = clear, .colours = g->global};
        f.x = get16(g);
        f.y = get16(g);
        f.w = get16(g);
        f.h = get16(g);
        int flags = get(g);
        if (flags < 0 || !f.w || !f.h || f.w > FRAME_DOTS / f.h)
            return 0;
        f.pass = flags & 0x40 ? 0 : -1;
        if (palette(g, own, flags))
            f.colours = own;
        int bits = get(g);
        if (bits < 1 || bits > 8)
            return 0;

        undo(g);
        g->ux = f.x < g->w ? f.x : g->w;
        g->uy = f.y < g->h ? f.y : g->h;
        g->uw = f.w < g->w - g->ux ? f.w : g->w - g->ux;
        g->uh = f.h < g->h - g->uy ? f.h : g->h - g->uy;
        g->undo = then == 2 || then == 3 ? then : 0;
        if (then == 3)
        {
            size_t all = (size_t)g->w * g->h * 4;
            if (!g->kept)
                g->kept = malloc(all);
            if (g->kept)
                memcpy(g->kept, g->rgb, all);
            else
                g->undo = 0;
        }
        unpack(g, &f, bits);
        // Ends at the next piece, so what is left of this one goes first
        g->at = g->block < g->n - g->at ? g->at + g->block : g->n;
        skip_blocks(g);
        return delay > 10 ? delay : 100;    // as browsers do
    }
    return 0;
}
