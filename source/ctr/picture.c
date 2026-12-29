// SPDX-License-Identifier: MIT
// Shows a picture from the web or the SD card on the top screen. It is fetched
// only when asked for, since whoever keeps it sees our address.
#include "../ui/ui.h"
#include "ctr.h"
#include "decode.h"
#include "gif.h"
#include "load.h"
#include "screen.h"
#include "cat_bin.h"                    // a JPEG
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define MAX_FILE   (ctr_new ? 24 << 20 : 10 << 20)
#define ONE        4096                 // fixed point

static PictureState state;
static int shift, right_shift;          // 3D: pixels that each eye is moved, see photo_shift()
static Picture picture, right;          // while loading they belong to the worker. right: for that eye, or empty
static u8 *file;                        // as it was sent
static int file_len;
static const u8 *dots;                  // of the picture or of the current frame

static const u8 *alpha;                 // the same, or NULL
static bool see_through;                // at least in one frame so far
static int behind;                      // 0 theme, 1 white, 2 black; stays for the next picture

static Gif *gif;                        // while it moves
static uint32_t gif_next_at;

static int zoom;                        // times larger than what fits
static int at_x, at_y;                  // the middle of the screen, in the picture

static FILE *out;                       // being saved
static int out_at;
static char out_path[200], saved[150];  // saved: what came out of it

bool picture_can(void) { return true; }

static const char *work(const u8 *file, int size, size_t memory, const volatile bool *stop)
{
    const char *error = picture_decode(file, size, memory, PICTURE_PIXELS, stop, &picture);
    size_t second = error ? 0 : mpo_second(file, size), first = PICTURE_PIXELS * 4;
    memset(&right, 0, sizeof(right));
    // The camera changes the value in the left half when someone plays with its 3D focus, the right one stays
    right_shift = 0;
    if (second && !photo_shift(file + second, size - second, &right_shift))
        photo_shift(file, size, &right_shift);
    if (second && memory > first && !picture_decode(file + second, size - second, memory - first, PICTURE_PIXELS, stop, &right)
        && (right.w != picture.w || right.h != picture.h || right.alpha))
    {
        free(right.rgb);
        right.rgb = NULL;
    }
    return error;
}

static void drop(void)
{
    free(picture.rgb);
    free(right.rgb);
    memset(&picture, 0, sizeof(picture));
    memset(&right, 0, sizeof(right));
}

static const LoadJob job = {work, drop};

// Writes some of it. false: nothing more to do
static bool save_some(void)
{
    if (!out)
        return false;
    int n = file_len - out_at < 0x20000 ? file_len - out_at : 0x20000;
    bool ok = n <= 0 || fwrite(file + out_at, 1, n, out) == (size_t)n;
    out_at += n;
    if (ok && out_at < file_len)
        return true;
    ok &= !fclose(out);
    out = NULL;
    if (ok)
        snprintf(saved, sizeof(saved), "Saved as %s", out_path + strlen("sdmc:/"));
    else
    {
        remove(out_path);
        str_copy(saved, sizeof(saved), "It could not be saved. Is the SD card full?");
    }
    return false;
}

void picture_save(const char *url)
{
    char name[90], raw[300];
    if (state != PICTURE_SHOWN || out || saved[0] || !strcmp(url, CREDITS))
        return;
    // The last part of the address, without %20 and the like
    int n = strcspn(url, "?#"), from = n, o = 0;
    while (from && url[from - 1] != '/')
        from--;
    for (; from < n && o < (int)sizeof(raw) - 1; from++)
    {
        unsigned v;
        if (url[from] == '%' && n - from > 2 && sscanf(url + from + 1, "%2x", &v) == 1)
            from += 2;
        else
            v = (u8)url[from];
        raw[o++] = v ? v : '_';
    }
    raw[o] = 0;
    dcc_clean_name(name, sizeof(name) - 6, raw);
    // The ending has to fit, whatever the address says
    const char *dot = strrchr(name, '.'), *end = gif_is(file, file_len) ? ".gif" : file[0] == 0x89 ? ".png" : ".jpg";
    if (!dot || (strcasecmp(dot, end) && (strcmp(end, ".jpg") || (strcasecmp(dot, ".jpeg") && strcasecmp(dot, ".mpo")))))
        strcat(name, end);
    if (ctr_free_name("sdmc:/3ds/kingfisher/pictures", name, sizeof(name), out_path, sizeof(out_path)))
        out = fopen(out_path, "wb");
    out_at = 0;
    if (out)
        str_copy(saved, sizeof(saved), "Saving...");
    else
        str_copy(saved, sizeof(saved), "It could not be saved");
}

const u8 *picture_file(int *size)
{
    *size = file_len;
    if (state == PICTURE_SHOWN)
        photo_anonymous(file, file_len);
    return state == PICTURE_SHOWN ? file : NULL;
}

void picture_close(void)
{
    if (load.job == &job)
        load_close();
    if (state == PICTURE_SHOWN)
    {
        while (save_some())
            ;
        gif_close(gif);
        gif = NULL;
        free(file);
        file = NULL;
        drop();
    }
    state = PICTURE_NONE;
}

static void show(void)
{
    int ms;
    state = PICTURE_SHOWN;
    saved[0] = 0;
    shift = right_shift;
    zoom = 1;
    at_x = picture.w * ONE / 2;
    at_y = picture.h * ONE / 2;
    dots = picture.rgb;
    alpha = picture.alpha;
    see_through = alpha;
    if (gif_is(file, file_len) && picture.full_w * picture.full_h <= GIF_MOVES)
        gif = gif_open(file, file_len);
    if (gif && (ms = gif_next(gif)))
        gif_next_at = plat_ticks_ms() + ms;
}

void picture_open(const char *url)
{
    picture_close();
    if (!strcmp(url, CREDITS))
    {
        static const volatile bool never;
        drop();
        if (!(file = malloc(file_len = cat_bin_size)))
            return;
        memcpy(file, cat_bin, file_len);
        if (work(file, file_len, 16 << 20, &never))
        {
            free(file);
            file = NULL;
        }
        else
            show();
        return;
    }
    state = PICTURE_LOADING;
    if (!strncmp(url, "sdmc:/", 6))
        load_open_card(url, MAX_FILE, &job);
    else
        load_open(url, MAX_FILE, REACH_ALL, &job);
}

// true: there is a new frame
static bool move_on(void)
{
    uint32_t now = plat_ticks_ms();
    if (!gif || (int32_t)(now - gif_next_at) < 0)
        return false;
    int ms = gif_next(gif);
    if (!ms)
    {
        gif_rewind(gif);
        ms = gif_next(gif);
    }
    gif_next_at += ms;
    if ((int32_t)(now - gif_next_at) > 0)
        gif_next_at = now;              // too slow for it; no hurrying after it
    dots = gif_rgb(gif);
    alpha = gif_alpha(gif);
    if (!memchr(alpha, 0, picture.w * picture.h))
        alpha = NULL;
    see_through |= alpha != NULL;
    return ms;
}

PictureState picture_tick(char *t, size_t size, bool *redraw)
{
    *redraw = state == PICTURE_SHOWN && move_on();
    save_some();
    if (state == PICTURE_LOADING || state == PICTURE_DECODING)
    {
        load_tick();
        if (load.state == LOAD_WORKING)
            state = PICTURE_DECODING;
        else if (load.state == LOAD_DONE)
        {
            file = load_take(&file_len);
            show();
        }
        else if (load.state == LOAD_FAILED)
            state = PICTURE_FAILED;
    }
    switch (state)
    {
        case PICTURE_LOADING:
            if (!load.got && load.size < 0) str_copy(t, size, "Connecting...");
            else if (load.size > 0) snprintf(t, size, "Loading: %d%% of %d KB", (int)((int64_t)load.got * 100 / load.size), (load.size + 1023) / 1024);
            else snprintf(t, size, "Loading: %d KB", (load.got + 1023) / 1024);
            break;
        case PICTURE_DECODING: str_copy(t, size, "Decoding..."); break;
        case PICTURE_SHOWN:
            snprintf(t, size, "%d x %d pixels%s%s%s%s%s", picture.full_w, picture.full_h,
                     !right.rgb ? "" : ctr_can_3d ? ", in 3D" : ", in 3D on other models", saved[0] ? "\n" : "", saved,
                     see_through ? ", transparent\nY: change what is behind it" : "", picture.moves && !gif ? ".\nToo large to play, so this is the first frame" : "");
            break;
        default: str_copy(t, size, load.error); break;
    }
    return state;
}

// Dots of the picture for one pixel of the normal screen
static int step(void)
{
    int x = picture.w * ONE / 400, y = picture.h * ONE / 240, s = x > y ? x : y;
    return (s < ONE ? ONE : s) / zoom;  // small ones stay as they are
}

static int limit(int at, int size, int screen)
{
    int half = screen * step() / 2, all = size * ONE;
    return all <= half * 2 ? all / 2 : at < half ? half : at > all - half ? all - half : at;
}

bool picture_move(int dx, int dy)
{
    int x = at_x, y = at_y;
    if (state != PICTURE_SHOWN)
        return false;
    // A 3D photo that fits has nowhere to go sideways, so that changes the depth
    if (right.rgb && ctr_can_3d && zoom == 1 && dx)
    {
        static int frames;              // slowly, or it is hard to stop at the right place
        int was = shift, most = picture.full_w / 8;
        if (++frames % 3)
            return false;
        shift += dx > 0 ? 1 : -1;
        shift = shift < -most ? -most : shift > most ? most : shift;
        return shift != was;
    }
    at_x = limit(at_x + dx * step(), picture.w, 400);
    at_y = limit(at_y + dy * step(), picture.h, 240);
    return x != at_x || y != at_y;
}

bool picture_zoom(int dir)
{
    int was = zoom;
    if (state != PICTURE_SHOWN)
        return false;
    if (dir > 0 && zoom < 8) zoom *= 2;
    else if (dir < 0 && zoom > 1) zoom /= 2;
    else if (!dir) zoom = zoom < 4 ? zoom * 2 : 1;
    picture_move(0, 0);
    return zoom != was;
}

bool picture_behind(void)
{
    if (state != PICTURE_SHOWN || !see_through)
        return false;
    behind = (behind + 1) % 3;
    return true;
}

// move: 3D, by how many dots to the left. The other eye goes the other way
static void draw_eye(int x_off, int width, int move)
{
    static u8 row[800 * 3];
    static int from[801];
    int s = step(), wide = width / 400, x0 = width, x1 = 0;
    // Black around what has no holes, as around any photo
    Color back = !see_through || behind == 2 ? 0 : behind ? 0xFFFF : theme.background;
    // Low bits stay 0, so that the pattern of gfx_dither() leaves the plain background as it is
    int back_r = (back >> 11) << 3, back_g = (back >> 5 & 63) << 2, back_b = (back & 31) << 3;
    gfx_fill(x_off, 0, width, 240, back);
    for (int x = 0; x <= width; x++)
    {
        int here = at_x + (x - width / 2) * s / wide, at = here + move * ONE, other = here - move * ONE;
        from[x] = at < 0 ? -1 : at / ONE;
        // Only what both eyes can see: an edge for one of them alone hurts
        if (x < width && at >= 0 && from[x] < picture.w && other >= 0 && other / ONE < picture.w)
        {
            x0 = x < x0 ? x : x0;
            x1 = x + 1;
        }
    }
    for (int y = 0; y < 240; y++)
    {
        int top = at_y + (y - 120) * s, y0 = top / ONE, y1 = (top + s) / ONE;
        if (top < 0 || y0 >= picture.h)
            continue;
        y1 = y1 <= y0 ? y0 + 1 : y1 > picture.h ? picture.h : y1;
        for (int x = x0; x < x1; x++)
        {
            // The mean of all dots that fall on this pixel
            int u0 = from[x], u1 = from[x + 1], r = 0, g = 0, b = 0;
            u1 = u1 <= u0 ? u0 + 1 : u1 > picture.w ? picture.w : u1;
            int n = (u1 - u0) * (y1 - y0);
            for (int v = y0; v < y1; v++)
                for (const u8 *p = dots + (v * picture.w + u0) * 3, *e = p + (u1 - u0) * 3; p < e; p += 3)
                    r += p[0], g += p[1], b += p[2];
            u8 *o = row + x * 3;
            if (n > 1)
                r /= n, g /= n, b /= n;
            if (alpha)
            {
                int a = 0;
                for (int v = y0; v < y1; v++)
                    for (int u = u0; u < u1; u++)
                        a += alpha[v * picture.w + u];
                a = 255 - a / n;
                r += back_r * a / 255, g += back_g * a / 255, b += back_b * a / 255;
                r = r > 255 ? 255 : r, g = g > 255 ? 255 : g, b = b > 255 ? 255 : b;
            }
            o[0] = r, o[1] = g, o[2] = b;
        }
        gfx_photo_row(x_off + x0, y, x1 - x0, row + x0 * 3);
    }
}

bool picture_draw(void)
{
    if (state != PICTURE_SHOWN)
        return false;
    bool both = right.rgb && ctr_can_3d;
    gfx_stereo(both);
    gfx_target(0);
    // The picture may be smaller here than in the file
    int move = both ? shift * picture.w / picture.full_w : 0;
    draw_eye(0, both ? 400 : top_w, move);
    if (both)
    {
        const u8 *left = dots;
        dots = right.rgb;
        draw_eye(400, 400, -move);
        dots = left;
    }
    return true;
}
