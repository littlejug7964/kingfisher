// SPDX-License-Identifier: MIT
#pragma once
#include <dswifi9.h>
#include "../ui/ui.h"

typedef enum { WIFI_OFF, WIFI_SEARCHING, WIFI_JOINING, WIFI_UP, WIFI_FAILED, WIFI_PICKING } WifiState;
extern WifiState wifi_state;
void wifi_start(void);
void wifi_tick(void);
void wifi_pick(void);           // start scanning for the picker
void wifi_retry(void);          // back to automatic mode
void wifi_join(Wifi_AccessPoint *ap, const char *name, const char *password);
bool wifi_ap_hidden(const Wifi_AccessPoint *ap);
void wifi_diagnose(void);       // writes what it knows to the home buffer
int  wifi_strength(void);       // 0-3
int  wifi_ap_strength(const Wifi_AccessPoint *ap);
const char *wifi_describe(void);
