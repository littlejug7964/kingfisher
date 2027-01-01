// SPDX-License-Identifier: MIT
#include "load.h"
#include "ctr.h"
#include "decode.h"
#include "encode.h"
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define KEEP_FREE   (6 << 20)           // for chats and TLS while decoding
#define PATIENCE_MS 60000               // for a file that was made to take forever

// Drawing needs little of the memory that only the GPU can use; libctru would set half aside
u32 __ctru_linear_heap_size = 8 << 20;
extern u32 __ctru_heap_size;

Load load;

static Http *http;
static FILE *card;                      // instead of http
static const HttpInfo *info;            // NULL until the first look
static u8 *file;
static int file_len, file_room;

static Thread worker;
static const LoadJob *working;          // what the worker does; may be for nobody by now
static u8 *work_file;
static bool work_card;                  // it is from the SD card
static int work_len;
static size_t work_memory;
static volatile bool stop, done;
static const char *result;
static uint32_t since;

static void clear(void)
{
    http_free(http);
    if (card)
        fclose(card);
    http = NULL;
    card = NULL;
    info = NULL;
    free(file);
    file = NULL;
    file_len = file_room = 0;
}

static void failed(const char *why)
{
    if (why != load.error)
        str_copy(load.error, sizeof(load.error), why);
    clear();
    load.state = LOAD_FAILED;
}

static bool take(const char *data, int n)
{
    const char *why = NULL;
    // From the card a BMP is fine: it becomes a PNG
    if (!file_len && n >= 12 && !(card && bmp_is((const u8 *)data, n)) && (why = picture_check((const u8 *)data, n)))
    {
        str_copy(load.error, sizeof(load.error), why);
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
            str_copy(load.error, sizeof(load.error), "Not enough memory");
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
    (void)arg;
    if (work_card && bmp_is(work_file, work_len))
    {
        int n;
        u8 *png = bmp_to_png(work_file, work_len, &n);
        if (!png)
        {
            result = "This BMP is of an unusual kind, or too large";
            done = true;
            return;
        }
        free(work_file);
        work_file = png;
        work_len = n;
    }
    result = working->work(work_file, work_len, work_memory, &stop);
    done = true;
}

// true: the worker is not running any more
static bool reap(bool wait)
{
    if (!worker)
        return true;
    if (!done && !wait)
        return false;
    threadJoin(worker, U64_MAX);
    threadFree(worker);
    worker = NULL;
    if (load.state == LOAD_WORKING)
    {
        // Still wanted
        file = work_file;
        file_len = work_len;
        if (result)
            failed(result);
        else
            load.state = LOAD_DONE;
    }
    else
    {
        free(work_file);
        if (!result)
            working->drop();
    }
    work_file = NULL;
    return true;
}

static void start(void)
{
    struct mallinfo m = mallinfo();
    size_t left = __ctru_heap_size - m.uordblks;
    work_memory = left > KEEP_FREE ? left - KEEP_FREE : 0;
    work_file = file;
    work_len = file_len;
    file = NULL;
    work_card = card != NULL;
    clear();
    working = load.job;
    stop = done = false;
    since = plat_ticks_ms();
    s32 prio = 0x30;
    svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
    // Behind drawing and the network
    worker = threadCreate(work, NULL, 64 * 1024, prio + 2, -2, false);
    if (worker)
    {
        load.state = LOAD_WORKING;
        return;
    }
    free(work_file);
    work_file = NULL;
    failed("Not enough memory");
}

void load_open_card(const char *path, int limit, const LoadJob *job)
{
    load_close();
    load.job = job;
    load.got = 0;
    load.error[0] = 0;
    card = fopen(path, "rb");
    if (!card || fseek(card, 0, SEEK_END) || (load.size = ftell(card)) <= 0)
        failed("The file cannot be read");
    else if (load.size > limit)
        failed("The file is too large");
    else if (!(file = malloc(load.size)))
        failed("Not enough memory");
    else
    {
        file_room = load.size;
        rewind(card);
        setvbuf(card, NULL, _IONBF, 0);
        load.state = LOAD_LOADING;
    }
}

// A piece in each frame, so that the rest goes on
static void read_card(void)
{
    static char buf[0x20000];
    int n = fread(buf, 1, sizeof(buf), card);
    if (n <= 0)
        failed("The file cannot be read");
    else if (!take(buf, n))
        failed(load.error);
    else if ((load.got = file_len) >= load.size)
        start();
}

void load_open(const char *url, int limit, Reach reach, const LoadJob *job)
{
    load_close();
    load.job = job;
    load.got = 0;
    load.size = -1;
    load.error[0] = 0;
    char *t = malloc(strlen(url) + 10);
    if (t)
    {
        sprintf(t, "%s%s", strstr(url, "://") ? "" : "https://", url);
        t[strcspn(t, "#")] = 0;
        http = http_get(t, limit, reach);
        free(t);
    }
    if (!http)
        failed("Not enough memory");
    else
        load.state = LOAD_LOADING;
}

void load_close(void)
{
    // The result of finished work was taken over by whoever asked for it
    load.state = LOAD_NONE;
    load.job = NULL;
    stop = true;
    clear();
    reap(false);
}

void ctr_load_end(void)
{
    load_close();
    reap(true);
}

u8 *load_take(int *size)
{
    u8 *f = file;
    *size = file_len;
    file = NULL;
    file_len = file_room = 0;
    return f;
}

void load_tick(void)
{
    if (!reap(false))
    {
        if (plat_ticks_ms() - since > PATIENCE_MS)
            stop = true;
        return;                         // the next one waits until this has stopped
    }
    if (load.state != LOAD_LOADING)
        return;
    if (card)
    {
        read_card();
        return;
    }
    info = http_poll(http, take);
    load.got = file_len;
    load.size = info->size;
    if (info->state == HTTP_FAILED)
        failed(load.error[0] ? load.error : info->error);
    else if (info->state == HTTP_DONE)
        start();
}
