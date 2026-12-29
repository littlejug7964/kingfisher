// SPDX-License-Identifier: MIT
#pragma once
#include <3ds.h>

extern u8 ctr_model;            // CFG_MODEL_*
void ctr_net_init(void);
void ctr_net_stop(void);
void ctr_wifi_hold(bool hold);          // keeps the Wi-Fi while the lid is closed
void ctr_link_tick(void);
Result ctr_open_briefly(Result (*init)(void));
void ctr_update_init(int argc, char **argv);
void ctr_load_end(void);
// Makes the folder if needed and changes the name if it is taken
bool ctr_free_name(const char *dir, char *name, size_t size, char *path, size_t path_size);
extern bool ctr_quit;           // leave the main loop
