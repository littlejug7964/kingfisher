// SPDX-License-Identifier: MIT
// Start-up steps that are the same on every console.
#include "ui.h"
#include "../net/net.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char starter[] =
    "# " APP_NAME " configuration. The keys follow Halloy where they overlap;\n"
    "# see config.example.toml in the source for everything.\n"
    "#\n"
    "# [servers.bouncer]\n"
    "# server = \"bouncer.example.com\"\n"
    "# nickname = \"me\"\n"
    "#\n"
    "# [servers.bouncer.sasl.plain]\n"
    "# username = \"me\"\n"
    "# password = \"secret\"\n";

// Before the screens are set up: the config decides how they look
bool app_load_config(void)
{
    bool card = storage_init();
    static const char *const files[] = {"config.toml", "state.toml"};
    for (int i = 0; i < 2; i++)
    {
        char *t = storage_read(files[i]);
        if (t)
        {
            config_parse(&app.conf, t);
            memset(t, 0, strlen(t));
            free(t);
        }
        else if (i == 0 && card)
            storage_write("config.toml", starter);
    }
    return card;
}

void app_welcome(bool card)
{
    if (!card)
        app_log(MSG_ERROR, "Settings cannot be saved: %s.", storage_error());
    if (app.conf.error[0])
        app_log(MSG_ERROR, "%s", app.conf.error);
    if (!app.conf.servers)
        app_log(MSG_INFO, "Welcome! Add your bouncer or a server from the Menu tab, or edit %s/config.toml on a PC.",
                card ? storage_dir() : "data/kingfisher");
    char *zone = storage_read("zone.txt");
    if (zone && app.conf.tz_auto)
        app.tz_offset_min = atoi(zone); // checked again once online
    free(zone);
    char *closed = storage_read("closed.txt");
    if (closed)
        closed_load(closed);
    free(closed);
    app_load_servers();
}

void app_start_network(void)
{
    char *pem = storage_read("ca.pem");
    if (pem)
    {
        net_load_ca(pem);
        free(pem);
    }
    net_start();
}

// Remembers the zone, so that the next start shows right times from the start
void app_clock_tick(void)
{
    static bool was_up, was_known;
    static int asks;
    static uint32_t next;
    if (app.link_up && !app.tz_known && asks < 4 && (!was_up || (int32_t)(plat_ticks_ms() - next) > 0))
    {
        net_ask_time();
        asks++;
        next = plat_ticks_ms() + 15000;
    }
    was_up = app.link_up;
    int64_t t = net_take_time();
    if (t)
        app_learn_utc(t);
    if (app.tz_known && !was_known && app.conf.tz_auto)
    {
        char b[16];
        sprintf(b, "%d", app.tz_offset_min);
        storage_write("zone.txt", b);
    }
    was_known = app.tz_known;
}
