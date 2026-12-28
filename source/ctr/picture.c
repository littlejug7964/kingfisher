// SPDX-License-Identifier: MIT
// Shows a picture from the web on the top screen. It is fetched only when asked
// for, since whoever keeps it sees our address.
#include "../ui/ui.h"
#include "ctr.h"
#include "decode.h"
#include "screen.h"
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_FILE   (ctr_new ? 24 << 20 : 10 << 20)
#define KEEP_FREE  (6 << 20)            // for chats and TLS while decoding
#define PATIENCE_MS 60000               // for one that was made to take forever
#define ONE        4096                 // fixed point

// Drawing needs little of the memory that only the GPU can use; libctru would set half aside
u32 __ctru_linear_heap_size = 8 << 20;
extern u32 __ctru_heap_size;

static PictureState state;
static char error[120];
static Http *http;
static const HttpInfo *info;            // NULL until the first look
static u8 *file;
static int file_len, file_room;

static Thread worker;                   // decodes; owns file and picture until done
static volatile bool stop, done;
static const char *result;
static Picture picture;
static size_t memory;
static uint32_t since;

static int zoom;                        // times larger than what fits
static int at_x, at_y;                  // the middle of the screen, in the picture

bool picture_can(void) { return true; }

static void clear(void)
{
    free(file);
    free(picture.rgb);
    file = NULL;
    file_len = file_room = 0;
    memset(&picture, 0, sizeof(picture));
}

static void failed(const char *why)
{
    if (why != error)
        str_copy(error, sizeof(error), why);
    http_free(http);
    http = NULL;
    clear();
    state = PICTURE_FAILED;
}

static bool take(const char *data, int n)
{
    const char *why = NULL;
    if (!file_len && (why = picture_check((const u8 *)data, n)) && n >= 12)
    {
        str_copy(error, sizeof(error), why);
        return false;
    }
    if (file_len + n > file_room)
    {
        int room = info && info->size > 0 ? info->size : file_room * 2;
        if (room < file_len + n)
            room = file_len + n + 0x10000;
        u8 *p = realloc(file, room);
        if (!p)
        {
            str_copy(error, sizeof(error), "Not enough memory");
            return false;
        }
        file = p;
        file_room = room;
    }
    memcpy(file + file_len, data, n);
    file_len += n;
    return true;
}

static void work(void *arg)
{
    result = picture_decode(file, file_len, memory, &stop, &picture);
    done = true;
}

// true: the decoder is not running any more
static bool worker_gone(void)
{
    if (!worker)
        return true;
    if (!done)
        return false;
    threadJoin(worker, U64_MAX);
    threadFree(worker);
    worker = NULL;
    return true;
}

void picture_open(const char *url)
{
    picture_close();
    error[0] = 0;
    info = NULL;
    char *t = malloc(strlen(url) + 10);
    if (!t)
        return;
    sprintf(t, "%s%s", strstr(url, "://") ? "" : "https://", url);
    t[strcspn(t, "#")] = 0;
    http = http_get(t, MAX_FILE, REACH_ALL);
    free(t);
    if (!http)
        failed("Not enough memory");
    else
        state = PICTURE_LOADING;
}

void picture_close(void)
{
    stop = true;                        // soon; until then its memory stays
    http_free(http);
    http = NULL;
    state = PICTURE_NONE;
    if (worker_gone())
        clear();
}

void ctr_picture_end(void)
{
    picture_close();
    if (worker)
        threadJoin(worker, U64_MAX);
}

static void decode(void)
{
    struct mallinfo m = mallinfo();
    size_t left = __ctru_heap_size - m.uordblks;
    memory = left > KEEP_FREE ? left - KEEP_FREE : 0;
    stop = done = false;
    since = plat_ticks_ms();
    s32 prio = 0x30;
    svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    // Behind drawing and the network
    worker = threadCreate(work, NULL, 64 * 1024, prio + 2, -2, false);
    if (!worker)
        failed("Not enough memory");
    else
        state = PICTURE_DECODING;
}

PictureState picture_tick(char *t, size_t size)
{
    if (state == PICTURE_LOADING && worker_gone())      // an earlier one may still be stopping
    {
        if (stop)
            clear();
        stop = false;
        info = http_poll(http, take);
        if (info->state == HTTP_FAILED)
            failed(error[0] ? error : info->error);
        else if (info->state == HTTP_DONE)
        {
            http_free(http);
            http = NULL;
            decode();
        }
    }
    if (state == PICTURE_DECODING)
    {
        if (plat_ticks_ms() - since > PATIENCE_MS)
            stop = true;
        if (worker_gone())
        {
            free(file);
            file = NULL;
            file_len = file_room = 0;
            if (result)
                failed(result);
            else
            {
                state = PICTURE_SHOWN;
                zoom = 1;
                at_x = picture.w * ONE / 2;
                at_y = picture.h * ONE / 2;
            }
        }
    }
    int kb = (file_len + 1023) / 1024;
    switch (state)
    {
        case PICTURE_LOADING:
            if (!http || !info || !file_len) str_copy(t, size, "Connecting...");
            else if (info->size > 0) snprintf(t, size, "Loading: %d%% of %d KB", (int)((int64_t)file_len * 100 / info->size), (info->size + 1023) / 1024);
            else snprintf(t, size, "Loading: %d KB", kb);
            break;
        case PICTURE_DECODING: str_copy(t, size, "Decoding..."); break;
        case PICTURE_SHOWN: snprintf(t, size, "%d x %d pixels", picture.full_w, picture.full_h); break;
        default: str_copy(t, size, error); break;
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

bool picture_draw(void)
{
    static u8 row[800 * 3];
    static int from[801];
    if (state != PICTURE_SHOWN)
        return false;
    int s = step(), wide = top_w / 400, x0 = top_w, x1 = 0;
    gfx_fill(0, 0, top_w, 240, 0);
    for (int x = 0; x <= top_w; x++)
    {
        int at = at_x + (x - top_w / 2) * s / wide;
        from[x] = at < 0 ? -1 : at / ONE;
        if (x < top_w && at >= 0 && from[x] < picture.w)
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
                for (const u8 *p = picture.rgb + (v * picture.w + u0) * 3, *e = p + (u1 - u0) * 3; p < e; p += 3)
                    r += p[0], g += p[1], b += p[2];
            u8 *o = row + x * 3;
            if (n > 1)
                r /= n, g /= n, b /= n;
            o[0] = r, o[1] = g, o[2] = b;
        }
        gfx_photo_row(x0, y, x1 - x0, row + x0 * 3);
    }
    return true;
}
