// SPDX-License-Identifier: MIT
// Decodes with stb_image. Photos are far larger than the screen, so a JPEG is
// made smaller straight from its colour planes: the picture in full size, three
// bytes for each pixel, would not fit next to them on an old console.
#include "decode.h"
#include "gif.h"
#include <stdlib.h>
#include <string.h>

// ---------------------------------------------------------------- memory with a limit

// The rest of the program keeps running and needs some, too
static size_t allowed;
#define HEAD 16                         // in front of each block: its size

static void *limited_realloc(void *old, size_t n)
{
    char *was = old ? (char *)old - HEAD : NULL;
    size_t had = was ? *(size_t *)was : 0;
    if (n > (size_t)-1 - HEAD || n > allowed + had)
        return NULL;
    char *p = realloc(was, n + HEAD);
    if (!p)
        return NULL;
    allowed = allowed + had - n;
    *(size_t *)p = n;
    return p + HEAD;
}

static void limited_free(void *p)
{
    if (!p)
        return;
    allowed += *(size_t *)((char *)p - HEAD);
    free((char *)p - HEAD);
}

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG                  // the other formats are rare and had more bugs
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_SIMD
#define STBI_NO_THREAD_LOCALS
#define STBI_ASSERT(x) ((void)0)
#define STBI_MAX_DIMENSIONS 20000
#define STBI_MALLOC(n)     limited_realloc(NULL, n)
#define STBI_REALLOC(p, n) limited_realloc(p, n)
#define STBI_FREE(p)       limited_free(p)
// Damaged JPEGs overflow in the arithmetic. That only gives wrong colours, if it is allowed to
#pragma GCC optimize("wrapv")
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "../../third_party/stb_image.h"
#pragma GCC diagnostic pop

// ---------------------------------------------------------------- input

// Handing it over in pieces is what makes it possible to stop
typedef struct { const uint8_t *p; size_t left; const volatile bool *stop; } Source;

static int source_read(void *user, char *to, int n)
{
    Source *s = user;
    if (*s->stop)
        s->left = 0;
    if ((size_t)n > s->left)
        n = s->left;
    memcpy(to, s->p, n);
    s->p += n;
    s->left -= n;
    return n;
}

static void source_skip(void *user, int n)
{
    Source *s = user;
    if (n < 0 || (size_t)n > s->left)
        n = s->left;
    s->p += n;
    s->left -= n;
}

static int source_end(void *user) { return !((Source *)user)->left; }

static bool is_jpeg(const uint8_t *d, size_t n) { return n > 2 && d[0] == 0xFF && d[1] == 0xD8 && d[2] == 0xFF; }
static bool is_png(const uint8_t *d, size_t n) { return n > 7 && !memcmp(d, "\x89PNG\r\n\x1a\n", 8); }

const char *picture_check(const uint8_t *d, size_t n)
{
    if (is_jpeg(d, n) || is_png(d, n) || gif_is(d, n))
        return NULL;
    if (n > 11 && !memcmp(d, "RIFF", 4) && !memcmp(d + 8, "WEBP", 4))
        return "This is a WebP picture. Only JPEG, PNG and GIF can be shown";
    while (n && (*d == ' ' || *d == '\n' || *d == '\r' || *d == '\t' || *d >= 0x80))
        d++, n--;
    if (n && *d == '<')
        return "This link leads to a web page, not straight to a picture";
    return "This is not a JPEG, PNG or GIF picture";
}

// ---------------------------------------------------------------- which way is up

static unsigned number(const uint8_t *p, int n, bool little)
{
    unsigned v = 0;
    for (int i = 0; i < n; i++)
        v = v << 8 | p[little ? n - 1 - i : i];
    return v;
}

// The Exif data of a JPEG: a small TIFF file. NULL: none
static const uint8_t *exif(const uint8_t *d, size_t n, size_t *size)
{
    for (size_t i = 2; i + 4 <= n && d[i] == 0xFF && d[i + 1] != 0xDA;)
    {
        size_t len = number(d + i + 2, 2, false);
        if (len < 2 || len > n - i - 2)
            break;
        if (d[i + 1] == 0xE1 && len > 16 && !memcmp(d + i + 4, "Exif\0", 6))
        {
            *size = len - 8;
            return d + i + 10;
        }
        i += len + 2;
    }
    return NULL;
}

// Looks a tag up in the list at that place. Returns where its value is, or 0
static size_t entry(const uint8_t *t, size_t size, size_t at, unsigned tag)
{
    bool little = *t == 'I';
    if (size < 2 || at > size - 2)
        return 0;
    unsigned count = number(t + at, 2, little);
    for (at += 2; count-- && at + 12 <= size; at += 12)
        if (number(t + at, 2, little) == tag)
            return at + 8;
    return 0;
}

// Phones leave photos lying on their side and say so in the Exif data: 1 to 8
static int orientation(const uint8_t *d, size_t n)
{
    size_t size, at;
    const uint8_t *t = exif(d, n, &size);
    if (!t || !(at = entry(t, size, number(t + 4, 4, *t == 'I'), 0x112)))
        return 1;
    unsigned v = number(t + at, 2, *t == 'I');
    return v >= 1 && v <= 8 ? v : 1;
}

#define NOTE 0x2C                       // bytes of it that we look at

// What the 3DS camera writes about a photo (3dbrew.org: Nintendo 3DS Camera). 0: nothing
static size_t camera_note(const uint8_t *d, size_t n)
{
    size_t size, at;
    const uint8_t *t = exif(d, n, &size);
    if (!t)
        return 0;
    bool little = *t == 'I';
    static const unsigned way[] = {0x8769, 0x927C, 0x1101};
    at = number(t + 4, 4, little);
    for (int i = 0; i < 3; i++)
    {
        if (!(at = entry(t, size, at, way[i])))
            return 0;
        at = number(t + at, 4, little);
    }
    return size < NOTE || at > size - NOTE || memcmp(t + at, "3DS1", 4) ? 0 : t + at - d;
}

bool photo_shift(const uint8_t *d, size_t n, int *shift)
{
    size_t at = camera_note(d, n);
    float f;
    if (!at)
        return false;
    memcpy(&f, d + at + 0x28, 4);       // always little endian, as we are
    *shift = f > -200 && f < 200 ? (int)f : 0;
    return true;
}

void photo_anonymous(uint8_t *d, size_t n)
{
    size_t second = mpo_second(d, n), at = camera_note(d, n);
    if (at)
        memset(d + at + 0x18, 0, 4);
    if (second && (at = camera_note(d + second, n - second)))
        memset(d + second + at + 0x18, 0, 4);
}

// ---------------------------------------------------------------- 3D photos

// CIPA DC-007: an APP2 part of the first picture lists all of them
size_t mpo_second(const uint8_t *d, size_t n)
{
    if (!is_jpeg(d, n))
        return 0;
    for (size_t i = 2; i + 4 <= n && d[i] == 0xFF && d[i + 1] != 0xDA;)
    {
        size_t len = number(d + i + 2, 2, false);
        if (len < 2 || len > n - i - 2)
            return 0;
        const uint8_t *t = d + i + 8;               // offsets count from here
        size_t left = len < 6 ? 0 : len - 6;
        if (d[i + 1] == 0xE2 && left >= 10 && !memcmp(t - 4, "MPF", 4))
        {
            bool little = *t == 'I';
            size_t at = number(t + 4, 4, little);
            if (at > left - 2)
                return 0;
            unsigned count = number(t + at, 2, little);
            for (at += 2; count-- && at + 12 <= left; at += 12)
            {
                if (number(t + at, 2, little) != 0xB002)
                    continue;
                size_t size = number(t + at + 4, 4, little), list = number(t + at + 8, 4, little);
                if (size < 32 || list > left || left - list < 32)
                    return 0;
                // 16 bytes for each picture: kind, size, place. Others than stereo pairs are no concern
                const uint8_t *e = t + list + 16;
                size_t place = number(e + 8, 4, little), base = t - d;
                if ((number(e, 4, little) & 0xFFFFFF) != 0x020002 || !place || place > n - base)
                    return 0;
                place += base;
                return is_jpeg(d + place, n - place) ? place : 0;
            }
            return 0;
        }
        i += len + 2;
    }
    return 0;
}

// ---------------------------------------------------------------- smaller

typedef struct { Picture *pic; int w, h, turn; } Sink;     // w, h: before turning

static bool sink_open(Sink *s, Picture *pic, int full_w, int full_h, int by, int turn, bool alpha)
{
    s->pic = pic;
    s->turn = turn;
    s->w = (full_w + by - 1) / by;
    s->h = (full_h + by - 1) / by;
    bool side = turn >= 5;
    pic->w = side ? s->h : s->w;
    pic->h = side ? s->w : s->h;
    pic->full_w = side ? full_h : full_w;
    pic->full_h = side ? full_w : full_h;
    size_t dots = (size_t)s->w * s->h;
    pic->rgb = malloc(dots * (alpha ? 4 : 3));
    pic->alpha = pic->rgb && alpha ? pic->rgb + dots * 3 : NULL;
    return pic->rgb;
}

static void sink_put(const Sink *s, int x, int y, int r, int g, int b, int a)
{
    int u = x, v = y;
    switch (s->turn)
    {
        case 2: u = s->w - 1 - x; break;
        case 3: u = s->w - 1 - x; v = s->h - 1 - y; break;
        case 4: v = s->h - 1 - y; break;
        case 5: u = y; v = x; break;
        case 6: u = s->h - 1 - y; v = x; break;
        case 7: u = s->h - 1 - y; v = s->w - 1 - x; break;
        case 8: u = y; v = s->w - 1 - x; break;
    }
    size_t at = (size_t)v * s->pic->w + u;
    uint8_t *p = s->pic->rgb + at * 3;
    p[0] = r, p[1] = g, p[2] = b;
    if (s->pic->alpha)
        s->pic->alpha[at] = a;
}

static int smaller_by(int w, int h, int pixels)
{
    int by = 1;
    while ((int64_t)((w + by - 1) / by) * ((h + by - 1) / by) > pixels)
        by++;
    return by;
}

static int byte(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }

// The mean of what lies under one pixel of the smaller picture. Colour planes
// can have fewer dots than the picture.
static int plane_mean(const stbi__jpeg *j, int k, int x, int y, int by)
{
    int h = j->img_comp[k].h, v = j->img_comp[k].v, stride = j->img_comp[k].w2;
    int x0 = x * by * h / j->img_h_max, x1 = ((x + 1) * by * h - 1) / j->img_h_max;
    int y0 = y * by * v / j->img_v_max, y1 = ((y + 1) * by * v - 1) / j->img_v_max;
    int w = j->img_comp[k].x - 1, last = j->img_comp[k].y - 1, sum = 0;
    x0 = x0 < w ? x0 : w;
    x1 = x1 < x0 ? x0 : x1 < w ? x1 : w;
    y0 = y0 < last ? y0 : last;
    y1 = y1 < y0 ? y0 : y1 < last ? y1 : last;
    for (int i = y0; i <= y1; i++)
        for (const uint8_t *p = j->img_comp[k].data + i * stride + x0, *e = p + (x1 - x0); p <= e; p++)
            sum += *p;
    return sum / ((x1 - x0 + 1) * (y1 - y0 + 1));
}

static const char *jpeg(stbi__context *s, int turn, int pixels, Picture *out)
{
    const char *error = NULL;
    Sink sink;
    stbi__jpeg *j = stbi__malloc(sizeof(*j));
    if (!j)
        return "outofmem";
    memset(j, 0, sizeof(*j));
    j->s = s;
    stbi__setup_jpeg(j);
    if (!stbi__decode_jpeg_image(j))
        error = stbi_failure_reason();
    else
    {
        int w = s->img_x, h = s->img_y, n = s->img_n, by = smaller_by(w, h, pixels);
        // The same rules as in load_jpeg_image()
        bool rgb = n == 3 && (j->rgb == 3 || (j->app14_color_transform == 0 && !j->jfif));
        bool cmyk = n == 4 && j->app14_color_transform == 0, ycck = n == 4 && j->app14_color_transform == 2;
        if (!sink_open(&sink, out, w, h, by, turn, false))
            error = "outofmem";
        for (int y = 0; !error && y < sink.h; y++)
            for (int x = 0; x < sink.w; x++)
            {
                int c[4];
                for (int k = 0; k < n; k++)
                    c[k] = plane_mean(j, k, x, y, by);
                if (n < 3)
                    c[1] = c[2] = c[0];
                else if (cmyk)
                    for (int k = 0; k < 3; k++)
                        c[k] = c[k] * c[3] / 255;
                else if (!rgb)
                {
                    int l = c[0] * 65536 + 32768, cb = c[1] - 128, cr = c[2] - 128;
                    c[0] = byte((l + cr * 91881) >> 16);
                    c[1] = byte((l - cb * 22554 - cr * 46802) >> 16);
                    c[2] = byte((l + cb * 116130) >> 16);
                    for (int k = 0; ycck && k < 3; k++)
                        c[k] = (255 - c[k]) * c[3] / 255;
                }
                sink_put(&sink, x, y, c[0], c[1], c[2], 255);
            }
    }
    stbi__cleanup_jpeg(j);
    limited_free(j);
    return error;
}

// From n bytes per pixel, all in memory
// alpha: NULL, or every step bytes one
static const char *shrink(const uint8_t *in, int w, int h, int n, const uint8_t *alpha, int step, int pixels, Picture *out)
{
    // Many have it without using it
    size_t all = (size_t)w * h, i = 0;
    while (alpha && i < all && alpha[i * step] == 255)
        i++;
    if (i == all)
        alpha = NULL;
    int by = smaller_by(w, h, pixels);
    Sink sink;
    if (!sink_open(&sink, out, w, h, by, 1, alpha))
        return "outofmem";
    for (int y = 0; y < sink.h; y++)
        for (int x = 0; x < sink.w; x++)
        {
            int sum[4] = {0}, dots = 0;
            for (int v = y * by; v < h && v < (y + 1) * by; v++)
                for (int u = x * by; u < w && u < (x + 1) * by; u++, dots++)
                {
                    size_t at = (size_t)v * w + u;
                    const uint8_t *p = in + at * n;
                    int a = alpha ? alpha[at * step] : 255;
                    for (int k = 0; k < 3; k++)
                        sum[k] += a == 255 ? p[n < 3 ? 0 : k] : p[n < 3 ? 0 : k] * a / 255;
                    sum[3] += a;
                }
            sink_put(&sink, x, y, sum[0] / dots, sum[1] / dots, sum[2] / dots, sum[3] / dots);
        }
    return NULL;
}

static const char *png(stbi__context *s, int pixels, Picture *out)
{
    int w, h, n;
    stbi__result_info info;
    uint8_t *in = stbi__png_load(s, &w, &h, &n, 0, &info);
    if (!in)
        return stbi_failure_reason();
    if (info.bits_per_channel == 16)
    {
        // Keep the upper halves
        for (size_t i = 0, all = (size_t)w * h * n; i < all; i++)
        {
            uint16_t v;
            memcpy(&v, in + i * 2, 2);
            in[i] = v >> 8;
        }
    }
    const char *error = shrink(in, w, h, n, n % 2 ? NULL : in + n - 1, n, pixels, out);
    limited_free(in);
    return error;
}

// The first frame
static const char *gif(const uint8_t *data, size_t n, int pixels, Picture *out)
{
    int w, h;
    if (!gif_size(data, n, &w, &h))
        return "damaged";
    // It can need room for two pictures
    if (w > GIF_DOTS / h || (size_t)w * h * 8 > allowed)
        return "outofmem";
    Gif *g = gif_open(data, n);
    if (!g)
        return "outofmem";
    const char *error = gif_next(g) ? shrink(gif_rgb(g), w, h, 3, gif_alpha(g), 1, pixels, out) : "damaged";
    out->moves = !error && gif_next(g);
    gif_close(g);
    return error;
}

const char *picture_decode(const uint8_t *data, size_t n, size_t memory, int pixels, const volatile bool *stop, Picture *out)
{
    const char *error = picture_check(data, n);
    memset(out, 0, sizeof(*out));
    if (error)
        return error;
    // What comes out is not taken from the limited memory
    size_t result = pixels * 4;
    allowed = memory > result ? memory - result : 0;
    Source from = {data, n, stop};
    stbi_io_callbacks io = {source_read, source_skip, source_end};
    stbi__context s = {0};              // cleaning up goes by img_n, even if a file ends before that is known
    stbi__start_callbacks(&s, &io, &from);
    error = gif_is(data, n) ? gif(data, n, pixels, out) : is_png(data, n) ? png(&s, pixels, out)
            : jpeg(&s, orientation(data, n), pixels, out);
    if (!error && *stop)
        error = "Stopped";
    if (!error)
        return NULL;
    free(out->rgb);
    out->rgb = out->alpha = NULL;
    return !strcmp(error, "outofmem") || !strcmp(error, "too large") ? "The picture is too large for this console"
           : "The picture is damaged or of an unusual kind";
}
