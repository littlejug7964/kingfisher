// SPDX-License-Identifier: MIT
// Buttons, stylus, lid, beeper and the network thread of the DS.
#include "../ui/ui.h"
#include "../net/net.h"
#include "wifi.h"
#include <errno.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/socket.h>

void input_init(void)
{
    keysSetRepeat(20, 3);
    soundEnable();
}

void input_read(Input *in)
{
    scanKeys();
    in->down = keysDown();
    in->held = keysHeld();
    in->repeat = keysDownRepeat();
    in->up = keysUp();
    in->closed = (in->held & KEY_LID) != 0;
    if (in->held & KEY_TOUCH)
    {
        touchPosition p;
        touchRead(&p);
        in->x = p.px;
        in->y = p.py;
    }
}

void screens_on(bool on)
{
    if (on)
        powerOn(PM_BACKLIGHT_TOP | PM_BACKLIGHT_BOTTOM);
    else
        powerOff(PM_BACKLIGHT_TOP | PM_BACKLIGHT_BOTTOM);
}

int battery_bars(bool *charging)
{
    u32 b = getBatteryLevel();
    if (!isDSiMode())
        return (b & 15) <= 3 ? 1 : -1;  // these only know "fine" and "low"
    *charging = b & BIT(7);
    return ((b & 15) + 1) / 4;          // 15, 11, 7, 3, 1
}

static int beep_id = -1, beep_left;

void beep_start(void)
{
    if (beep_left)
        return;
    beep_id = soundPlayPSG(DutyCycle_50, 1320, 60, 64);
    beep_left = 10;
}

void beep_tick(void)
{
    if (beep_left && --beep_left == 5)
        soundSetFreq(beep_id, 1760);
    if (!beep_left && beep_id >= 0)
    {
        soundKill(beep_id);
        beep_id = -1;
    }
}

bool link_text(char *out, size_t size, bool *bad)
{
    if (wifi_state == WIFI_UP)
        return false;
    str_copy(out, size, wifi_describe());
    *bad = wifi_state == WIFI_FAILED;
    return true;
}

// ---------------------------------------------------------------- net.h

// Below the main thread, so drawing always wins while time slicing
bool net_thread_start(int (*fn)(void *))
{
    return cothread_create_priority(fn, NULL, 40 * 1024, -1, COTHREAD_DETACHED) >= 0;
}

void net_thread_wait(bool busy)
{
    if (busy)
        cothread_yield();
    else
        cothread_yield_irq(IRQ_VBLANK);
}

void net_heavy_begin(void) { cothread_setup_time_slicing_system_counter(120); }
void net_heavy_end(void) { cothread_setup_time_slicing_system_counter(0); }

void net_nonblocking(int fd)
{
    int on = 1;
    ioctl(fd, FIONBIO, &on);
}

bool net_connect_done(int fd, int *error)
{
    fd_set w;
    struct timeval zero = {0, 0};
    FD_ZERO(&w);
    FD_SET(fd, &w);
    if (select(fd + 1, NULL, &w, NULL, &zero) <= 0)
        return false;
    socklen_t len = sizeof(*error);
    *error = 0;
    if (getsockopt(fd, SOL_SOCKET, SO_ERROR, error, &len) < 0)
        *error = errno;
    return true;
}
