// SPDX-License-Identifier: MIT
#include "../ui/ui.h"
#include "../net/net.h"
#include "ctr.h"
#include "screen.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>

u32 __stacksize__ = 128 * 1024;         // the default is 32 KB
bool ctr_quit;
bool ctr_new, ctr_can_wide = true, ctr_can_3d = true;
u8 ctr_model = CFG_MODEL_3DS;

int64_t plat_now_ms(void) { return (int64_t)time(NULL) * 1000; }    // the clock shows local time
uint32_t plat_ticks_ms(void) { return svcGetSystemTick() / (SYSCLOCK_ARM11 / 1000); }

static void on_apt(APT_HookType hook, void *arg)
{
    if (hook == APTHOOK_ONSUSPEND || hook == APTHOOK_ONEXIT)
    {
        ctr_wifi_hold(false);           // ctr_link_tick() takes it back
        camera_pause(true);
    }
    if (hook == APTHOOK_ONRESTORE || hook == APTHOOK_ONWAKEUP)
    {
        camera_pause(false);
        ui_dirty();                     // back from the HOME Menu
    }
}

int main(int argc, char **argv)
{
    osSetSpeedupEnable(true);           // full speed on New consoles
    APT_CheckNew3DS(&ctr_new);
    if (R_SUCCEEDED(cfguInit()))
    {
        if (R_FAILED(CFGU_GetSystemModel(&ctr_model)))
            ctr_model = CFG_MODEL_3DS;
        cfguExit();
    }
    ctr_can_wide = ctr_model != CFG_MODEL_2DS;
    ctr_can_3d = ctr_can_wide && ctr_model != CFG_MODEL_N2DSXL;

    app_init();
    bool card = app_load_config();
    ctr_update_init(argc, argv);
    gfx_init();
    theme_load();
    ui_init();
    app_welcome(card);
    ui_frame();

    aptHookCookie cookie;
    aptHook(&cookie, on_apt, NULL);
    ctr_net_init();
    app_start_network();

    while (aptMainLoop() && !ctr_quit)
    {
        gspWaitForVBlank();
        ctr_link_tick();
        app_clock_tick();
        app_tick();
        gfx_slider_tick();
        ui_frame();
    }
    // Say goodbye properly before the sockets go away
    for (Server *s = app.servers; s; s = s->next)
        server_disconnect(s, NULL);
    camera_close();
    ctr_load_end();
    ctr_net_stop();
    gfxExit();
    return 0;
}
