// SPDX-License-Identifier: MIT
#include "wifi.h"
#include "dswifi_shared.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

WifiState wifi_state = WIFI_OFF;
static uint32_t since, retry_at;
static bool from_config;        // using [wifi] from the config, not the firmware
static bool ready;
static int  status = ASSOCSTATUS_DISCONNECTED;

// A hidden access point being joined, and the name we believe it has
static u8   hidden_bssid[6];
static char hidden_name[33];

// Hidden access points that might be the wanted network, best signal first
typedef struct { Wifi_AccessPoint ap; int wfc; } Try;   // wfc: slot, or -1 for the config
static Try tries[8];
static int ntries, tried;
static bool trying;

static void enter(WifiState s)
{
    wifi_state = s;
    since = plat_ticks_ms();
    app.revision++;
}

static void failed(uint32_t wait)
{
    Wifi_DisconnectAP();
    hidden_name[0] = 0;
    trying = false;
    enter(WIFI_FAILED);
    retry_at = plat_ticks_ms() + wait;
}

bool wifi_ap_hidden(const Wifi_AccessPoint *ap)
{
    return ap->ssid_len == 0 || ap->ssid[0] == 0;   // some send zeros instead of nothing
}

// Is dswifi_shared.h right about the library we were linked with?
static bool shared_ok(void)
{
    static int known;
    if (!known)
    {
        Wifi_AccessPoint ap;
        if (Wifi_GetAPData(0, &ap) != WIFI_RETURN_OK)
            return false;               // nothing to compare with yet
        known = -1;
        for (int i = 0; i < KF_MAX_AP && known < 0; i++)
            if (!memcmp((const void *)WifiData->aplist[i].bssid, ap.bssid, 6)
                && WifiData->aplist[i].channel == ap.channel
                && WifiData->aplist[i].security_type == ap.security_type
                && WifiData->wfc_number_of_configs == Wifi_GetData(WIFIGETDATA_NUMWFCAPS, 0, NULL))
                known = 1;
    }
    return known > 0;
}

static void put_name(volatile Wifi_AccessPoint *ap)
{
    if (memcmp((const void *)ap->bssid, hidden_bssid, 6) || ap->ssid[0])
        return;
    memset((void *)ap->ssid, 0, sizeof(ap->ssid));
    strcpy((char *)ap->ssid, hidden_name);
    ap->ssid_len = strlen(hidden_name);
}

// DSWiFi's state machine only advances when it is asked for its status. It
// copies the access point from the scan into the join request, so a hidden one
// gets its name right before and after, ahead of the ARM7 picking it up.
static void poll_status(void)
{
    int lock = 0;
    bool name = hidden_name[0] && shared_ok();
    if (name)
    {
        lock = enterCriticalSection();
        for (int i = 0; i < KF_MAX_AP; i++)
            put_name(&WifiData->aplist[i]);
        put_name(&WifiData->curAp);
        leaveCriticalSection(lock);
    }
    status = Wifi_AssocStatus();
    if (name)
        put_name(&WifiData->curAp);
}

void wifi_retry(void)
{
    if (!ready)
        return;
    app_set_link(false);
    hidden_name[0] = 0;
    trying = false;
    retry_at = 0;
    from_config = app.conf.wifi_ssid && *app.conf.wifi_ssid;
    if (from_config)
    {
        Wifi_DisconnectAP();
        Wifi_ScanMode();
        enter(WIFI_SEARCHING);
        app_log(MSG_INFO, "Looking for Wi-Fi network \"%s\"", app.conf.wifi_ssid);
    }
    else if (Wifi_GetData(WIFIGETDATA_NUMWFCAPS, 0, NULL) > 0)
    {
        Wifi_AutoConnect();
        status = ASSOCSTATUS_SEARCHING;
        enter(WIFI_JOINING);
        app_log(MSG_INFO, "Joining Wi-Fi with the console's own settings");
    }
    else
    {
        app_log(MSG_INFO, "No Wi-Fi network is set up on this console. Pick one under Menu > Wi-Fi networks.");
        enter(WIFI_FAILED);
    }
}

void wifi_start(void)
{
    if (!Wifi_InitDefault(INIT_ONLY | WIFI_ATTEMPT_DSI_MODE))
    {
        app_log(MSG_ERROR, "The Wi-Fi hardware did not start");
        enter(WIFI_FAILED);
        return;
    }
    Wifi_EnableWifi();
    ready = true;
    wifi_retry();
}

void wifi_pick(void)
{
    if (!ready)
        return;
    app_set_link(false);
    hidden_name[0] = 0;
    trying = false;
    Wifi_DisconnectAP();
    Wifi_ScanMode();
    enter(WIFI_PICKING);
}

static void begin_join(Wifi_AccessPoint *ap, const char *name, const char *password, bool wfc)
{
    hidden_name[0] = 0;
    if (wifi_ap_hidden(ap))
    {
        str_copy(hidden_name, sizeof(hidden_name), name);
        memcpy(hidden_bssid, ap->bssid, 6);
    }
    if (wfc)
        Wifi_ConnectWfcAP(ap);
    else if (password && *password)
        Wifi_ConnectSecureAP(ap, password, strlen(password));
    else
        Wifi_ConnectSecureAP(ap, NULL, 0);
    status = ASSOCSTATUS_SEARCHING;
    enter(WIFI_JOINING);
}

void wifi_join(Wifi_AccessPoint *ap, const char *name, const char *password)
{
    trying = false;
    Wifi_SetIP(0, 0, 0, 0, 0);
    app_log(MSG_INFO, "Joining \"%s\"", name);
    begin_join(ap, name, password, !(password && *password) && (ap->flags & WFLAG_APDATA_CONFIG_IN_WFC));
}

static bool key_fits(Wifi_ApSecurityType sec, int len)
{
    switch (sec)
    {
        case AP_SECURITY_OPEN: return len == 0;
        case AP_SECURITY_WEP:  return len == 5 || len == 13 || len == 16;
        default:               return len >= 8;
    }
}

static void add_try(const Wifi_AccessPoint *ap, int wfc)
{
    int at = ntries;
    while (at > 0 && tries[at - 1].ap.rssi < ap->rssi)
        at--;
    if (at >= 8)
        return;
    int move = (ntries < 8 ? ntries : 7) - at;
    memmove(&tries[at + 1], &tries[at], move * sizeof(Try));
    tries[at].ap = *ap;
    tries[at].wfc = wfc;
    if (ntries < 8)
        ntries++;
}

static bool try_next(void)
{
    if (tried >= ntries)
        return false;
    Try *t = &tries[tried++];
    if (t->wfc < 0)
    {
        Wifi_SetIP(0, 0, 0, 0, 0);
        begin_join(&t->ap, app.conf.wifi_ssid, app.conf.wifi_password, false);
    }
    else
    {
        const volatile typeof(WifiData->wfc[0]) *w = &WifiData->wfc[t->wfc];
        Wifi_SetIP(w->ip, w->gateway, w->subnet_mask, w->dns_primary, w->dns_secondary);
        begin_join(&t->ap, (const char *)w->ssid, NULL, true);
    }
    trying = true;
    app_log(MSG_INFO, "Trying hidden network %d of %d as \"%s\"", tried, ntries, hidden_name);
    return true;
}

// The name we look for is nowhere to be seen: maybe it is not being broadcast
static bool try_hidden(void)
{
    ntries = tried = 0;
    if (!shared_ok())
        return false;
    for (int i = 0, n = Wifi_GetNumAP(); i < n; i++)
    {
        Wifi_AccessPoint ap;
        if (Wifi_GetAPData(i, &ap) != WIFI_RETURN_OK || !wifi_ap_hidden(&ap)
            || !(ap.flags & WFLAG_APDATA_COMPATIBLE))
            continue;
        if (from_config)
        {
            if (key_fits(ap.security_type, app.conf.wifi_password ? strlen(app.conf.wifi_password) : 0))
                add_try(&ap, -1);
        }
        else
            for (int k = 0; k < WifiData->wfc_number_of_configs && k < KF_MAX_WFC; k++)
                if (key_fits(ap.security_type, WifiData->wfc[k].security.pass_len))
                    add_try(&ap, k);
    }
    return try_next();
}

// Says why nothing was joined, as far as the scan can tell
static void explain(void)
{
    int seen = 0, hidden = 0;
    for (int i = 0, n = Wifi_GetNumAP(); i < n; i++)
    {
        Wifi_AccessPoint ap;
        if (Wifi_GetAPData(i, &ap) != WIFI_RETURN_OK)
            continue;
        seen++;
        hidden += wifi_ap_hidden(&ap);
        bool match = from_config ? !strcmp(ap.ssid, app.conf.wifi_ssid)
                                 : (ap.flags & WFLAG_APDATA_CONFIG_IN_WFC) != 0;
        if (match && !(ap.flags & WFLAG_APDATA_COMPATIBLE))
        {
            app_log(MSG_ERROR, "\"%s\" is in range but uses %s, which %s cannot do.", ap.ssid,
                    Wifi_ApSecurityTypeString(ap.security_type), isDSiMode() ? "this console" : "DS mode");
            return;
        }
    }
    if (!seen)
        app_log(MSG_ERROR, "No Wi-Fi networks in range. The console needs a 2.4 GHz network.");
    else
        app_log(MSG_ERROR, "Your network was not among the %d in range (%d hidden). It must be 2.4 GHz%s.",
                seen, hidden, isDSiMode() ? "" : ", and open or WEP: DS mode cannot do WPA2");
}

int wifi_ap_strength(const Wifi_AccessPoint *ap)
{
    // DSi reports dBm (negative), the DS a small positive number
    if (ap->rssi < 0)
        return ap->rssi > -60 ? 3 : ap->rssi > -75 ? 2 : 1;
    return ap->rssi > 40 ? 3 : ap->rssi > 20 ? 2 : 1;
}

int wifi_strength(void) { return wifi_state == WIFI_UP ? 3 : 0; }

const char *wifi_describe(void)
{
    switch (wifi_state)
    {
        case WIFI_OFF:       return "Starting Wi-Fi";
        case WIFI_SEARCHING: return "Searching for Wi-Fi";
        case WIFI_JOINING:   return status == ASSOCSTATUS_ACQUIRINGDHCP ? "Getting an address"
                                  : status == ASSOCSTATUS_SEARCHING ? "Searching for Wi-Fi" : "Joining Wi-Fi";
        case WIFI_UP:        return "Wi-Fi connected";
        case WIFI_PICKING:   return "Choose a network";
        default:             return "No Wi-Fi";
    }
}

void wifi_diagnose(void)
{
    if (!ready)
    {
        app_log(MSG_ERROR, "Wi-Fi: hardware did not start");
        return;
    }
    char t[200];
    int n = Wifi_GetData(WIFIGETDATA_NUMWFCAPS, 0, NULL), o = 0;
    t[0] = 0;
    if (shared_ok())
        for (int i = 0; i < n && i < KF_MAX_WFC && o < 160; i++)
            o += snprintf(t + o, sizeof(t) - o, "%s\"%s\" key %d", i ? ", " : "",
                          (const char *)WifiData->wfc[i].ssid, WifiData->wfc[i].security.pass_len);
    app_log(MSG_INFO, "Wi-Fi: %s, library state %d, %d saved on the console %s", wifi_describe(), status, n, t);
    n = Wifi_GetNumAP();
    app_log(MSG_INFO, "%d networks seen:", n);
    for (int i = 0; i < n && i < 12; i++)
    {
        Wifi_AccessPoint ap;
        if (Wifi_GetAPData(i, &ap) == WIFI_RETURN_OK)
            app_log(MSG_INFO, " %s ch%d %s %d%s", wifi_ap_hidden(&ap) ? "(hidden)" : ap.ssid, ap.channel,
                    Wifi_ApSecurityTypeString(ap.security_type), ap.rssi,
                    ap.flags & WFLAG_APDATA_COMPATIBLE ? "" : " unusable");
    }
}

void wifi_tick(void)
{
    uint32_t now = plat_ticks_ms();
    if (!ready)
        return;
    switch (wifi_state)
    {
        case WIFI_SEARCHING:
            for (int i = 0, n = Wifi_GetNumAP(); i < n; i++)
            {
                Wifi_AccessPoint ap;
                if (Wifi_GetAPData(i, &ap) == WIFI_RETURN_OK && !strcmp(ap.ssid, app.conf.wifi_ssid)
                    && (ap.flags & WFLAG_APDATA_COMPATIBLE))
                {
                    wifi_join(&ap, app.conf.wifi_ssid, app.conf.wifi_password);
                    return;
                }
            }
            if (now - since > 9000 && !try_hidden())
            {
                explain();
                failed(20000);
            }
            break;
        case WIFI_JOINING:
            poll_status();
            if (status == ASSOCSTATUS_ASSOCIATED)
            {
                trying = false;
                enter(WIFI_UP);
                app_log(MSG_INFO, "Wi-Fi connected");
                app_set_link(true);
            }
            else if (!trying && !from_config && status == ASSOCSTATUS_SEARCHING && now - since > 9000
                     && !hidden_name[0])
            {
                if (!try_hidden())
                {
                    explain();
                    failed(20000);
                }
            }
            else if (status == ASSOCSTATUS_CANNOTCONNECT || now - since > (trying ? 25000u : 40000u))
            {
                bool dhcp = status == ASSOCSTATUS_ACQUIRINGDHCP;
                if (dhcp)
                    app_log(MSG_ERROR, "Joined, but the router gave no address (DHCP)");
                if (!dhcp && trying && try_next())
                    break;
                if (!dhcp)
                    app_log(MSG_ERROR, "The network refused to let us in. Is the password right?");
                failed(20000);
            }
            break;
        case WIFI_UP:
            poll_status();
            if (status != ASSOCSTATUS_ASSOCIATED)
            {
                app_log(MSG_ERROR, "Wi-Fi connection lost");
                app_set_link(false);
                failed(3000);
            }
            else if (app.link_suspect && now - app.link_heard > 60000)
            {
                // Associated on paper, but nothing gets through any more
                app_log(MSG_ERROR, "Wi-Fi went silent, joining again");
                app_set_link(false);
                failed(2000);
            }
            break;
        case WIFI_FAILED:
            if (retry_at && (int32_t)(now - retry_at) >= 0)
                wifi_retry();
            break;
        default:
            break;
    }
}
