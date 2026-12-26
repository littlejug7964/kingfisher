// SPDX-License-Identifier: MIT
#include "wifi.h"
#include "../net/net.h"
#include <time.h>

int64_t plat_now_ms(void) { return (int64_t)time(NULL) * 1000; }

static volatile uint32_t frames;
static void on_vblank(void) { frames++; }

// 59.8261 Hz, good enough for timeouts and never wraps for years
uint32_t plat_ticks_ms(void) { return (uint32_t)((uint64_t)frames * 16715 / 1000); }

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    defaultExceptionHandler();
    irqSet(IRQ_VBLANK, on_vblank);
    irqEnable(IRQ_VBLANK);
    if (isDSiMode())
        setCpuClock(true);              // 134 MHz makes TLS twice as quick
    disableSleep();                     // the lid must not drop the connection

    app_init();
    gfx_init();
    bool card = app_load_config();
    theme_load();
    ui_init();
    app_welcome(card);
    ui_frame();

    wifi_start();
    app_start_network();

    while (1)
    {
        cothread_yield_irq(IRQ_VBLANK);
        wifi_tick();
        app_clock_tick();
        app_tick();
        ui_frame();
    }
}
