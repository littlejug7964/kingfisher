// SPDX-License-Identifier: MIT
// Takes photos. Everything about the cameras happens in a thread of its own: they deliver their picture in
// pieces and give up if nobody takes the next one at once, which the main loop cannot promise.
#include "../ui/ui.h"
#include "ctr.h"
#include "encode.h"
#include "screen.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>
#include <time.h>

#define W    640
#define H    480
#define SIZE (W * H * 2)
#define SECOND 1000000000LL

static Thread thread;
static volatile CameraState state;
static volatile bool stop, shoot, fresh, busy;      // busy: the cameras are in use
static volatile int newest;                         // buffer with the last whole picture
static u16 *buf[2];                                 // while a 3D photo is taken: right and left eye
static bool inside, deep;
static bool again;                                  // open it after the HOME Menu
static char name[40], path[100];
static const char *volatile error;

// ---------------------------------------------------------------- in the thread

static bool begin(u32 ports)
{
    CAMU_ClearBuffer(ports);
    if (ports == PORT_BOTH)
        CAMU_SynchronizeVsyncTiming(SELECT_OUT1, SELECT_OUT2);
    return R_SUCCEEDED(CAMU_StartCapture(ports));
}

// Waits for the next picture of each port. ports: PORT_CAM1 goes to a, PORT_CAM2 to b
static bool receive(u32 ports, u32 unit, u16 *a, u16 *b)
{
    Handle done[2] = {0}, broken[2] = {0};
    bool ok = true;
    for (int i = 0; i < 2; i++)
        if (ports & (i ? PORT_CAM2 : PORT_CAM1))
        {
            u32 port = i ? PORT_CAM2 : PORT_CAM1;
            ok &= R_SUCCEEDED(CAMU_GetBufferErrorInterruptEvent(&broken[i], port));
            ok &= R_SUCCEEDED(CAMU_SetReceiving(&done[i], i ? b : a, port, SIZE, (s16)unit));
        }
    for (int i = 0; i < 2; i++)
        if (done[i] && ok)
        {
            Handle any[2] = {done[i], broken[i]};
            s32 which = -1;
            ok = svcWaitSynchronizationN(&which, any, 2, false, SECOND / 2) == 0 && which == 0;
        }
    for (int i = 0; i < 2; i++)
    {
        if (done[i]) svcCloseHandle(done[i]);
        if (broken[i]) svcCloseHandle(broken[i]);
    }
    return ok;
}

static bool save(const u8 *file, int n)
{
    FILE *f = ctr_free_name("sdmc:/3ds/kingfisher/pictures", name, sizeof(name), path, sizeof(path)) ? fopen(path, "wb") : NULL;
    if (!f)
        return false;
    bool ok = fwrite(file, 1, n, f) == (size_t)n;
    ok &= !fclose(f);
    if (!ok)
        remove(path);
    return ok;
}

// Shows what the camera sees until there is a photo. NULL, or what went wrong
static const char *look(void)
{
    u32 cams = inside ? SELECT_IN1 : SELECT_OUT1_OUT2, unit = 0;
    CAMU_SetSize(cams, SIZE_VGA, CONTEXT_A);
    CAMU_SetOutputFormat(cams, OUTPUT_RGB_565, CONTEXT_A);
    CAMU_FlipImage(cams, FLIP_NONE, CONTEXT_A);         // by itself the inner one mirrors
    CAMU_SetFrameRate(cams, FRAME_RATE_15_TO_10);       // longer exposures in dark rooms
    CAMU_SetNoiseFilter(cams, true);
    CAMU_SetAutoExposure(cams, true);
    CAMU_SetAutoWhiteBalance(cams, true);
    CAMU_SetTrimming(PORT_BOTH, false);
    if (R_FAILED(CAMU_GetMaxBytes(&unit, W, H)) || R_FAILED(CAMU_SetTransferBytes(PORT_BOTH, unit, W, H))
        || R_FAILED(CAMU_Activate(cams)))
        return "The camera does not start.";
    bool running = false;
    int failed = 0, next = 0;
    while (!stop && !(shoot && deep))
    {
        if (!running)
            running = begin(PORT_CAM1);
        bool last = shoot;                              // a photo starts after the button
        if (!running || !receive(PORT_CAM1, unit, buf[next], NULL))
        {
            CAMU_StopCapture(PORT_CAM1);
            running = false;
            if (++failed > 10)
                return "The camera does not answer.";
            svcSleepThread(SECOND / 100);
            continue;
        }
        failed = 0;
        newest = next;
        __dmb();
        fresh = true;
        if (state == CAMERA_STARTING)
            state = CAMERA_VIEW;
        if (last && !deep)
            return NULL;
        next ^= 1;
    }
    CAMU_StopCapture(PORT_CAM1);
    if (stop)
        return NULL;
    // Both eyes at once. The first pair can be incomplete
    int good = 0;
    running = false;
    for (failed = 0; good < 2 && !stop;)
    {
        if (!running)
            running = begin(PORT_BOTH);
        if (running && receive(PORT_BOTH, unit, buf[0], buf[1]))
        {
            good++;
            continue;
        }
        CAMU_StopCapture(PORT_BOTH);
        running = false;
        good = 0;
        if (++failed > 10)
            return "The two cameras did not work together. Turn 3D off with X and try again.";
    }
    return NULL;
}

static void work(void *arg)
{
    if (R_FAILED(camInit()))
        error = "The camera cannot be used. Another program may have it.";
    else
    {
        error = look();
        CAMU_StopCapture(PORT_BOTH);
        CAMU_Activate(SELECT_NONE);
        camExit();
    }
    busy = false;
    if (!stop && !error)
    {
        // This takes a while, so let the rest go on
        svcSetThreadPriority(CUR_THREAD_HANDLE, 0x32);
        int n;
        u8 *file = photo_make(deep ? buf[1] : buf[newest], deep ? buf[0] : NULL, W, H, &n);
        if (!file)
            error = "There is not enough memory for the photo.";
        else if (!save(file, n))
            error = "The photo could not be saved. Is the SD card full?";
        free(file);
    }
    __dmb();
    state = error ? CAMERA_FAILED : CAMERA_TAKEN;
}

// ---------------------------------------------------------------- in the main loop

bool camera_likes_3d(void) { return ctr_can_3d; }
const char *camera_photo(void) { return path; }

void camera_open(bool in, bool in_3d)
{
    camera_close();
    inside = in;
    deep = in_3d && !in;
    stop = shoot = fresh = false;
    error = NULL;
    state = CAMERA_STARTING;
    // Whole pages, so that no line of the cache is shared with other things
    for (int i = 0; i < 2; i++)
        buf[i] = memalign(0x1000, SIZE);
    if (buf[0] && buf[1])
    {
        busy = true;
        thread = threadCreate(work, NULL, 48 * 1024, 0x2F, -2, false);
    }
    if (!thread)
    {
        busy = false;
        error = "There is not enough memory for the camera.";
        state = CAMERA_FAILED;
    }
}

void camera_close(void)
{
    again = false;
    stop = true;
    if (thread)
    {
        threadJoin(thread, U64_MAX);
        threadFree(thread);
        thread = NULL;
    }
    for (int i = 0; i < 2; i++)
    {
        free(buf[i]);
        buf[i] = NULL;
    }
    state = CAMERA_OFF;
}

// Other programs may want the cameras while the HOME Menu is open. A photo that is being saved goes on
void camera_pause(bool pause)
{
    if (pause && busy)
    {
        camera_close();
        again = true;
        state = CAMERA_STARTING;
    }
    else if (!pause && again)
        camera_open(inside, deep);
}

void camera_shoot(void)
{
    if (state != CAMERA_VIEW)
        return;
    time_t now = time(NULL);
    strftime(name, sizeof(name) - 6, "photo_%Y%m%d_%H%M%S", localtime(&now));
    strcat(name, deep ? ".mpo" : ".jpg");
    state = CAMERA_TAKING;
    __dmb();
    shoot = true;
}

CameraState camera_tick(const char **why, bool *redraw)
{
    *redraw = fresh && state == CAMERA_VIEW;
    *why = error;
    return state;
}

bool camera_draw(void)
{
    if (state == CAMERA_OFF || state == CAMERA_FAILED || !buf[0])
        return false;
    gfx_stereo(false);
    gfx_target(0);
    int wide = top_w / 400, w = 320 * wide, x0 = (top_w - w) / 2;
    gfx_fill(0, 0, x0, 240, 0);
    gfx_fill(x0 + w, 0, x0, 240, 0);
    if (!fresh)
    {
        gfx_fill(x0, 0, w, 240, 0);
        return true;
    }
    if (state == CAMERA_VIEW)
        fresh = false;
    __dmb();
    const u16 *from = buf[newest];
    static Color row[W];
    for (int y = 0; y < 240; y++, from += W * 2)
    {
        // The inner camera works like a mirror, but the photo shows how others see us
        for (int x = 0, step = 2 / wide; x < w; x++)
            row[x] = from[inside ? W - 1 - x * step : x * step];
        gfx_dots(x0, y, w, row);
    }
    return true;
}
