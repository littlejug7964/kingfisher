// SPDX-License-Identifier: MIT
// Small pictures under the messages that link to them. Only what is on screen
// is loaded, one at a time, and never from the local network: here someone
// else decides which address we ask.
#include "../ui/ui.h"
#include "decode.h"
#include "gif.h"
#include "load.h"
#include "screen.h"
#include <stdlib.h>
#include <string.h>

#define MAX_FILE    (3 << 20)
#define HEIGHT      60                  // pixels of the normal screen
#define WIDTH       200
#define DECODE_TO   200000              // pixels; smooth enough when it gets smaller again
#define MAX_KEPT    32
#define MAX_BYTES   (ctr_new ? 12 << 20 : 5 << 20)
#define GIF_BYTES   (ctr_new ? 3 << 20 : 1 << 20)
#define GIF_WORK    (ctr_new ? 120000000 : 40000000)    // pixels to unpack, for one GIF
#define REST_MS     400                 // on screen before it is loaded, so that scrolling past costs nothing

typedef struct
{
    Color *dots;                        // all frames, one after the other
    u8 *alpha;                          // the same; NULL: nothing is transparent
    u16 *ms;                            // how long each one stays
    int  w, h, frames;
} Thumb;

typedef struct Preview
{
    struct Preview *next;
    char *url;
    enum { WAITING, LOADING, READY, BAD } state;
    Thumb t;
    int  frame;
    uint32_t next_at;
    uint32_t seen, since;               // the last drawing it was part of; on screen without a break since
    int  x, y, y0, y1;                  // where that was, and what may be drawn on
    Color back;                         // what is behind it there
    int  depth;
} Preview;

static Preview *all;
static uint32_t drawing;
static int wide = 1, made_for;          // pixels of the screen for one of the normal screen

static Thumb made;                      // by the worker

// ---------------------------------------------------------------- in the worker thread

static void drop(void)
{
    free(made.dots);
    free(made.alpha);
    free(made.ms);
    memset(&made, 0, sizeof(made));
}

static bool add(const u8 *rgb, const u8 *alpha, int w, int h, int ms)
{
    size_t size = (size_t)made.w * made.h;
    u8 *see = NULL;
    if (alpha || made.alpha)
    {
        see = realloc(made.alpha, size * (made.frames + 1));
        if (!see)
            return false;
        if (!made.alpha)
            memset(see, 255, size * made.frames);       // those before had no holes
        made.alpha = see;
        see += size * made.frames;
    }
    Color *out = realloc(made.dots, size * (made.frames + 1) * sizeof(Color));
    if (out)
        made.dots = out;
    u16 *times = realloc(made.ms, (made.frames + 1) * sizeof(u16));
    if (times)
        made.ms = times;
    if (!out || !times)
        return false;
    times[made.frames] = ms;
    out += size * made.frames++;
    for (int y = 0; y < made.h; y++)
        for (int x = 0; x < made.w; x++)
        {
            int x0 = x * w / made.w, x1 = (x + 1) * w / made.w, y0 = y * h / made.h, y1 = (y + 1) * h / made.h;
            x1 += x1 == x0;
            y1 += y1 == y0;
            int c[3] = {0}, n = (x1 - x0) * (y1 - y0);
            for (int v = y0; v < y1; v++)
                for (const u8 *p = rgb + (v * w + x0) * 3, *e = p + (x1 - x0) * 3; p < e; p += 3)
                    c[0] += p[0], c[1] += p[1], c[2] += p[2];
            *out++ = gfx_dither(x, y, c[0] / n, c[1] / n, c[2] / n);
            if (!see)
                continue;
            int a = alpha ? 0 : 255 * n;
            for (int v = y0; alpha && v < y1; v++)
                for (int u = x0; u < x1; u++)
                    a += alpha[v * w + u];
            *see++ = a / n;
        }
    return true;
}

static void size_for(int w, int h)
{
    int tall = h < HEIGHT ? h : HEIGHT, across = w * tall / h;
    if (across > WIDTH)
    {
        across = WIDTH;
        tall = h * WIDTH / w;
    }
    made.w = (across ? across : 1) * made_for;
    made.h = tall ? tall : 1;
}

// Every other frame goes, and the one before stays longer
static void thin_out(void)
{
    size_t dots = made.w * made.h;
    int n = 0;
    for (int i = 0; i < made.frames; i += 2, n++)
    {
        int ms = made.ms[i] + (i + 1 < made.frames ? made.ms[i + 1] : 0);
        memmove(made.dots + dots * n, made.dots + dots * i, dots * sizeof(Color));
        if (made.alpha)
            memmove(made.alpha + dots * n, made.alpha + dots * i, dots);
        made.ms[n] = ms < 0xFFFF ? ms : 0xFFFF;
    }
    made.frames = n;
}

static const char *play(const u8 *file, int size, const volatile bool *stop)
{
    int w, h;
    if (!gif_size(file, size, &w, &h) || w > GIF_MOVES / h)
        return "large";
    Gif *g = gif_open(file, size);
    if (!g)
        return "memory";
    size_for(w, h);
    int most = GIF_BYTES / (made.w * made.h * ((int)sizeof(Color) + 1)), every = 1, wait = 0;
    most = most > 100 ? 100 : most;
    bool ok = true;
    for (int i = 0, ms; ok && !*stop && i < GIF_WORK / (w * h) + 1 && (ms = gif_next(g)); i++)
    {
        // Once some frames are gone, those that follow are left out at the same rate
        if (i % every)
        {
            wait = made.ms[made.frames - 1] + ms;
            made.ms[made.frames - 1] = wait < 0xFFFF ? wait : 0xFFFF;
            continue;
        }
        if (made.frames == most)
        {
            thin_out();
            every *= 2;
            if (i % every)
            {
                wait = made.ms[made.frames - 1] + ms;
                made.ms[made.frames - 1] = wait < 0xFFFF ? wait : 0xFFFF;
                continue;
            }
        }
        ok = add(gif_rgb(g), memchr(gif_alpha(g), 0, w * h) ? gif_alpha(g) : NULL, w, h, ms);
    }
    gif_close(g);
    if (made.frames)
        return NULL;                    // a damaged end is no reason to show nothing
    drop();
    return "damaged";
}

static const char *work(const u8 *file, int size, size_t memory, const volatile bool *stop)
{
    if (gif_is(file, size) && !play(file, size, stop))
        return NULL;
    Picture p;
    const char *error = picture_decode(file, size, memory, DECODE_TO, stop, &p);
    if (error)
        return error;
    size_for(p.full_w, p.full_h);
    bool ok = add(p.rgb, p.alpha, p.w, p.h, 0);
    free(p.rgb);
    if (!ok)
        drop();
    return ok ? NULL : "Not enough memory";
}

static const LoadJob job = {work, drop};

// ---------------------------------------------------------------- what is kept

static size_t bytes(const Preview *p) { return (size_t)p->t.w * p->t.h * p->t.frames * (sizeof(Color) + (p->t.alpha ? 1 : 0)); }

static void forget(Preview **at)
{
    Preview *p = *at;
    if (p->state == LOADING && load.job == &job)
        load_close();
    *at = p->next;
    free(p->t.dots);
    free(p->t.alpha);
    free(p->t.ms);
    free(p->url);
    free(p);
}

// Whatever was seen last goes last; what is on screen stays
static void tidy(void)
{
    while (1)
    {
        size_t sum = 0;
        int n = 0;
        Preview **oldest = NULL;
        for (Preview **at = &all; *at; at = &(*at)->next, n++)
        {
            sum += bytes(*at);
            if ((*at)->seen != drawing && (!oldest || (*at)->seen < (*oldest)->seen))
                oldest = at;
        }
        if (!oldest || (n <= MAX_KEPT && sum <= (size_t)MAX_BYTES))
            return;
        forget(oldest);
    }
}

void preview_begin(void)
{
    drawing++;
}

// Only once one is drawn: the viewer may use another mode for a while
static void fit(void)
{
    wide = top_w / 400;
    if (wide != made_for)
        while (all)
            forget(&all);
    made_for = wide;
}

static Preview *find(const char *url, int len)
{
    for (Preview *p = all; p; p = p->next)
        if (!strncmp(p->url, url, len) && !p->url[len])
            return p;
    Preview *p = calloc(1, sizeof(*p));
    if (!p || !(p->url = malloc(len + 1)))
    {
        free(p);
        return NULL;
    }
    memcpy(p->url, url, len);
    p->url[len] = 0;
    p->next = all;
    all = p;
    return p;
}

// ---------------------------------------------------------------- drawing

int preview_rows(int line) { return (HEIGHT + 4 + line - 1) / line; }

static void paint(const Preview *p)
{
    int w = p->t.w, first = w * p->t.h * p->frame;
    const Color *in = p->t.dots + first;
    const u8 *alpha = p->t.alpha ? p->t.alpha + first : NULL;
    int red = p->back >> 11, green = p->back >> 5 & 63, blue = p->back & 31;
    static Color row[WIDTH * 2];
    for (int y = 0; y < p->t.h; y++, in += w)
    {
        if (p->y + y < p->y0 || p->y + y >= p->y1)
            continue;
        if (!alpha)
        {
            gfx_dots(p->x, p->y + y, w, in);
            continue;
        }
        for (int x = 0; x < w; x++)
        {
            int a = 255 - alpha[y * w + x], c = in[x];
            if (a == 255)
                c = p->back;
            else if (a)
            {
                int r = (c >> 11) + (red * a + 127) / 255, g = (c >> 5 & 63) + (green * a + 127) / 255, b = (c & 31) + (blue * a + 127) / 255;
                c = (r > 31 ? 31 : r) << 11 | (g > 63 ? 63 : g) << 5 | (b > 31 ? 31 : b);
            }
            row[x] = c;
        }
        gfx_dots(p->x, p->y + y, w, row);
    }
}

bool preview_draw(const char *url, int len, int x, int y, int y0, int y1, Color back)
{
    fit();
    Preview *p = find(url, len);
    if (!p || p->state == BAD)
        return false;
    if (p->seen + 1 != drawing && p->seen != drawing)
        p->since = plat_ticks_ms();
    p->seen = drawing;
    p->x = x;
    p->y = y + 2;
    p->y0 = y0;
    p->y1 = y1;
    p->back = back;
    p->depth = gfx_depth_now();
    if (p->state == READY)
    {
        paint(p);
        return true;
    }
    // Something to look at until then
    int w = 90 * wide, h = HEIGHT, top = p->y > y0 ? p->y : y0, low = p->y + h < y1 ? p->y + h : y1;
    if (p->y >= y0) gfx_fill(x, p->y, w, 1, theme.border);
    if (p->y + h <= y1) gfx_fill(x, p->y + h - 1, w, 1, theme.border);
    gfx_fill(x, top, wide, low - top, theme.border);
    gfx_fill(x + w - wide, top, wide, low - top, theme.border);
    int ty = p->y + (h - FONT_H(font_tiny)) / 2;
    if (ty >= y0 && ty + FONT_H(font_tiny) <= y1)
        gfx_center(font_tiny, x, ty, w, "Loading picture", theme.dim, 0);
    return true;
}

void preview_animate(void)
{
    uint32_t now = plat_ticks_ms();
    for (Preview *p = all; p; p = p->next)
    {
        if (p->seen != drawing || p->state != READY || p->t.frames < 2 || (int32_t)(now - p->next_at) < 0)
            continue;
        p->frame = (p->frame + 1) % p->t.frames;
        p->next_at += p->t.ms[p->frame];
        if ((int32_t)(now - p->next_at) > 0)
            p->next_at = now + p->t.ms[p->frame];       // it was off screen
        gfx_target(0);
        gfx_depth(p->depth);
        paint(p);
        int y0 = p->y > p->y0 ? p->y : p->y0, y1 = p->y + p->t.h < p->y1 ? p->y + p->t.h : p->y1;
        if (y1 > y0)
            gfx_present_part(p->x, y0, p->t.w, y1 - y0);
    }
}

bool preview_tick(void)
{
    static Preview *busy;
    bool redraw = false;
    // Gone from the list, or the viewer took over the loader
    Preview *still = all;
    while (still && still != busy)
        still = still->next;
    busy = still;
    if (busy && busy->state == LOADING && load.job != &job)
        busy->state = WAITING;
    if (load.job && load.job != &job)
        return false;
    load_tick();
    if (busy && busy->state == LOADING)
    {
        if (load.state == LOAD_DONE)
        {
            busy->t = made;
            memset(&made, 0, sizeof(made));
            busy->state = READY;
            busy->frame = 0;
            busy->next_at = plat_ticks_ms() + busy->t.ms[0];
            load_close();
            tidy();
        }
        else if (load.state == LOAD_FAILED)
        {
            busy->state = BAD;
            load_close();
        }
        else
            return false;
        redraw = true;
    }
    busy = NULL;
    if (!app.link_up)
        return redraw;
    // The lowest one first, as that is where people read
    for (Preview *p = all; p; p = p->next)
        if (p->seen == drawing && p->state == WAITING && plat_ticks_ms() - p->since > REST_MS && (!busy || p->y > busy->y))
            busy = p;
    if (busy)
    {
        busy->state = LOADING;
        tidy();
        // Our own server may well stand in the same house
        load_open(busy->url, MAX_FILE, share_is_ours(busy->url, strlen(busy->url)) ? REACH_ALL : REACH_PUBLIC, &job);
    }
    return redraw;
}
