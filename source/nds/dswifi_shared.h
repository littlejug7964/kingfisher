// SPDX-License-Identifier: MIT
//
// The start of DSWiFi's internal struct, shared between both CPUs. Copied from
// source/common/wifi_shared.h of the DSWiFi in BlocksDS 2.1.0:
//
// Copyright (C) 2005-2006 Stephen Stair - sgstair@akkit.org - http://www.akkit.org
// Copyright (C) 2025 Antonio Niño Díaz
//
// Needed because DSWiFi offers no way to name a hidden network: its scan
// reports those without a name, and joining uses the name from the scan.
// wifi.c checks at run time that this still matches the linked library, and
// does without hidden networks if it does not.
#pragma once
#include <dswifi9.h>

#define KF_MAX_AP  32
#define KF_MAX_WFC 6

typedef struct { u8 pass_len, pass[64], pmk[32]; } KfApSecurity;

typedef struct
{
    u8 curMode, reqMode;
    u8 curChannel, reqChannel;
    u8 authlevel, authctr;
    u32 flags7;
    u16 reqFlags;
    u32 counter7;
    u16 MacAddr[3];
    u8 curLibraryMode, reqLibraryMode;
    Wifi_AccessPoint curAp;
    KfApSecurity curApSecurity;
    u8 maxrate7;
    bool realRates;
    u8 rssi;
    Wifi_AccessPoint aplist[KF_MAX_AP];
    u8 curApScanFlags, reqApScanFlags;
    u8 wfc_number_of_configs;
    struct
    {
        u8 ssid[33], ssid_len;
        u32 ip, gateway, subnet_mask, dns_primary, dns_secondary;
        KfApSecurity security;
    } wfc[KF_MAX_WFC];
} KfWifiShared;

extern volatile KfWifiShared *WifiData;
