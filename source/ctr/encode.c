// SPDX-License-Identifier: MIT
#include "encode.h"
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#define STBIW_ASSERT(x) ((void)0)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#include "../../third_party/stb_image_write.h"
#pragma GCC diagnostic pop

#define QUALITY 90

typedef struct { uint8_t *p; int n, room; bool failed; } Out;

static void put(void *to, void *data, int n)
{
    Out *o = to;
    if (o->failed)
        return;
    if (o->n + n > o->room)
    {
        int room = o->room * 2 + n + 0x8000;
        uint8_t *p = realloc(o->p, room);
        if (!p)
        {
            o->failed = true;
            return;
        }
        o->p = p;
        o->room = room;
    }
    memcpy(o->p + o->n, data, n);
    o->n += n;
}

// ---------------------------------------------------------------- lining up the two eyes

static int grey(uint16_t c) { return (c >> 11) * 2 + (c >> 5 & 63) * 2 + (c & 31); }

// How badly they match with this offset, over every step-th dot of the middle. The cameras do not agree
// on the brightness, so only differences from the mean count
static unsigned mismatch(const uint16_t *l, const uint16_t *r, int w, int h, int dx, int dy, int step)
{
    int x0 = dx < 0 ? -dx : 0, x1 = dx > 0 ? w - dx : w, y0 = h / 10, y1 = h - h / 10, n = 0;
    int64_t mean = 0;
    for (int y = y0; y < y1; y += step)
        for (int x = x0; x < x1; x += step, n++)
            mean += grey(r[(y + dy) * w + x + dx]) - grey(l[y * w + x]);
    if (!n)
        return ~0u;
    int m = mean / n;
    uint64_t sum = 0;
    for (int y = y0; y < y1; y += step)
        for (int x = x0; x < x1; x += step)
            sum += abs(grey(r[(y + dy) * w + x + dx]) - grey(l[y * w + x]) - m);
    return sum * 256 / n;
}

void photo_align(const uint16_t *l, const uint16_t *r, int w, int h, int *dx, int *dy)
{
    unsigned best = ~0u;
    int bx = 0, by = 0;
    // Roughly first, then around the best place
    for (int y = -8; y <= 8; y += 4)
        for (int x = -w / 4; x <= w / 4; x += 4)
        {
            unsigned v = mismatch(l, r, w, h, x, y, 8);
            if (v < best)
                best = v, bx = x, by = y;
        }
    int cx = bx, cy = by;
    best = ~0u;
    for (int y = cy - 3; y <= cy + 3; y++)
        for (int x = cx - 3; x <= cx + 3; x++)
        {
            unsigned v = mismatch(l, r, w, h, x, y, 4);
            if (v < best)
                best = v, bx = x, by = y;
        }
    *dx = bx;
    *dy = by;
}

// ---------------------------------------------------------------- files

static void write_number(uint8_t **p, unsigned v, int n)        // high byte first
{
    while (n--)
        *(*p)++ = v >> n * 8;
}

static void write_entry(uint8_t **p, unsigned tag, unsigned type, unsigned count, unsigned value)
{
    write_number(p, tag, 2);
    write_number(p, type, 2);
    write_number(p, count, 4);
    write_number(p, value, 4);
}

// The place where decode.c looks for the 3D focus: a note like that of the camera, but without any number of
// the console. shift: see photo_shift()
static int write_exif(uint8_t *to, int shift)
{
    uint8_t *p = to;
    write_number(&p, 0xFFE1, 2);
    write_number(&p, 8 + 126, 2);
    memcpy(p, "Exif\0\0MM\0*", 10);
    p += 10;
    write_number(&p, 8, 4);
    write_number(&p, 1, 2);
    write_entry(&p, 0x8769, 4, 1, 26);
    write_number(&p, 0, 4);
    write_number(&p, 1, 2);
    write_entry(&p, 0x927C, 7, 82, 44);
    write_number(&p, 0, 4);
    write_number(&p, 1, 2);
    write_entry(&p, 0x1101, 7, 64, 62);
    write_number(&p, 0, 4);
    memset(p, 0, 64);
    memcpy(p, "3DS1", 4);
    float f = shift;
    memcpy(p + 0x28, &f, 4);            // little endian, as we are
    return p + 64 - to;
}

// The list of the two pictures. size: of each, with all that is added. The second one starts at place,
// counted from the header in here
static int write_list(uint8_t *to, int first, int second, int place)
{
    uint8_t *p = to;
    write_number(&p, 0xFFE2, 2);
    write_number(&p, 6 + 82, 2);
    memcpy(p, "MPF\0MM\0*", 8);
    p += 8;
    write_number(&p, 8, 4);
    write_number(&p, 3, 2);
    write_entry(&p, 0xB000, 7, 4, 0x30313030);                // version "0100"
    write_entry(&p, 0xB001, 4, 1, 2);
    write_entry(&p, 0xB002, 7, 32, 50);
    write_number(&p, 0, 4);
    write_number(&p, 0x20020002, 4);                            // for the left eye, and the one to show if only one
    write_number(&p, first, 4);
    write_number(&p, 0, 4);
    write_number(&p, 0, 4);
    write_number(&p, 0x00020002, 4);
    write_number(&p, second, 4);
    write_number(&p, place, 4);
    write_number(&p, 0, 4);
    return p - to;
}

static bool write_jpeg(Out *o, uint8_t *rgb, const uint16_t *in, int w, int h, int down)
{
    for (int y = 0; y < h; y++)
    {
        int from = y + down;
        const uint16_t *p = in + (from < 0 ? 0 : from >= h ? h - 1 : from) * w;
        for (int x = 0; x < w; x++)
        {
            int r = p[x] >> 11, g = p[x] >> 5 & 63, b = p[x] & 31;
            uint8_t *q = rgb + (y * w + x) * 3;
            q[0] = r << 3 | r >> 2, q[1] = g << 2 | g >> 4, q[2] = b << 3 | b >> 2;
        }
    }
    return stbi_write_jpg_to_func(put, o, w, h, 3, rgb, QUALITY) && !o->failed && o->n > 4;
}

uint8_t *photo_make(const uint16_t *left, const uint16_t *right, int w, int h, int *size)
{
    Out a = {0}, b = {0}, all = {0};
    uint8_t *rgb = malloc(w * h * 3), note[160], pages[100];
    int dx = 0, dy = 0;
    bool ok = rgb && write_jpeg(&a, rgb, left, w, h, 0);
    if (ok && right)
    {
        photo_align(left, right, w, h, &dx, &dy);
        ok = write_jpeg(&b, rgb, right, w, h, dy);
    }
    free(rgb);
    if (ok && !right)
    {
        *size = a.n;
        return a.p;
    }
    if (ok)
    {
        // Nothing should stand far behind or in front of the screen. The camera of the 3DS moves each eye by
        // a bit less than half of the distance, which leaves most things a little behind it
        int notes = write_exif(note, -dx * 43 / 100), lists = write_list(pages, 0, 0, 0);
        int first = a.n + notes + lists, second = b.n + notes, base = 2 + notes + 8;
        write_list(pages, first, second, first - base);
        put(&all, a.p, 2);
        put(&all, note, notes);
        put(&all, pages, lists);
        put(&all, a.p + 2, a.n - 2);
        put(&all, b.p, 2);
        put(&all, note, notes);
        put(&all, b.p + 2, b.n - 2);
    }
    free(a.p);
    free(b.p);
    if (!ok || all.failed)
    {
        free(all.p);
        return NULL;
    }
    *size = all.n;
    return all.p;
}

// ---------------------------------------------------------------- BMP to PNG

#define BMP_SIDE   2048
#define BMP_PIXELS (1 << 20)            // more takes too long on an old console

bool bmp_is(const uint8_t *d, size_t n) { return n > 30 && d[0] == 'B' && d[1] == 'M'; }

static uint32_t little(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

uint8_t *bmp_to_png(const uint8_t *d, size_t n, int *size)
{
    if (!bmp_is(d, n) || n < 54)
        return NULL;
    uint32_t start = little(d + 10), head = little(d + 14), bits = d[28] | d[29] << 8, packed = little(d + 30);
    int32_t w = (int32_t)little(d + 18), h = (int32_t)little(d + 22);
    bool up = h > 0;                    // the usual way: the bottom row first
    if (!up && h != INT32_MIN)
        h = -h;
    if (head < 40 || (bits != 24 && bits != 32) || packed || w <= 0 || h <= 0 || w > BMP_SIDE || h > BMP_SIDE
        || w * h > BMP_PIXELS)
        return NULL;
    size_t row = ((size_t)w * (bits / 8) + 3) & ~(size_t)3;
    if (start < 14 + 40 || start > n || (n - start) / row < (size_t)h)
        return NULL;
    uint8_t *rgb = malloc((size_t)w * h * 3);
    if (!rgb)
        return NULL;
    for (int y = 0; y < h; y++)
    {
        const uint8_t *in = d + start + row * (up ? h - 1 - y : y);
        uint8_t *to = rgb + (size_t)y * w * 3;
        for (int x = 0; x < w; x++, in += bits / 8, to += 3)
            to[0] = in[2], to[1] = in[1], to[2] = in[0];
    }
    Out o = {0};
    bool ok = stbi_write_png_to_func(put, &o, w, h, 3, rgb, w * 3) && !o.failed && o.n > 8;
    free(rgb);
    if (!ok)
    {
        free(o.p);
        return NULL;
    }
    *size = o.n;
    return o.p;
}
