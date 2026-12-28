// SPDX-License-Identifier: MIT
// Looks for a newer version. Each release on GitHub carries update.txt, made
// by tools/release.py:
//
//   kingfisher-update 1
//   version 0.6.0
//   notes One line about what is new
//   cia 1016768 <SHA-256>
//   3dsx 1916268 <SHA-256>
//   nds 1062400 <SHA-256>
//   sig <ECDSA signature of everything above, hex>
#include "core.h"
#include "update_key.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef UPDATE_URL                      // tests use their own server
#define UPDATE_URL  "https://github.com/littlejug7964/kingfisher/releases/latest/download/"
#endif
#define FIRST_CHECK_MS 15000            // after Wi-Fi is up: chats come first

Update update;

static Http *http;
static char text[2048];
static int text_len;
static bool checked;                    // the automatic check is done for this run

static const uint8_t key[] = {UPDATE_KEY};
static uint8_t want_sha[32];            // of the file for this console
static Sha256 sum;

static bool take_text(const char *data, int n)
{
    if (text_len + n >= (int)sizeof(text))
        return false;
    memcpy(text + text_len, data, n);
    text_len += n;
    return true;
}

static void finish(UpdateState state, const char *error)
{
    update.state = state;
    str_copy(update.error, sizeof(update.error), error);    // may belong to the download
    http_free(http);
    http = NULL;
    app.revision++;
}

void update_check(bool asked)
{
    if (update.state == UP_LOADING || update.state == UP_LOADED)
        return;
    if (update.state == UP_CHECKING)
    {
        update.asked |= asked;
        return;
    }
    checked = true;
    http_free(http);
    text_len = 0;
    memset(&update, 0, sizeof(update));
    update.asked = asked;
    update.state = UP_CHECKING;
    http = http_get(UPDATE_URL "update.txt", sizeof(text) - 1, REACH_ALL);
    if (!http)
        finish(UP_FAILED, "Not enough memory");
    app.revision++;
}

static bool good_version(const char *v)
{
    return strspn(v, "0123456789.") == strlen(v) && v[0] >= '0' && v[0] <= '9';
}

static int unhex(uint8_t *out, int max, const char *p)
{
    int n = 0;
    for (unsigned v; n < max && strspn(p, "0123456789abcdef") >= 2 && sscanf(p, "%2x", &v) == 1; p += 2)
        out[n++] = v;
    return n;
}

static bool signed_by_us(void)
{
    uint8_t hash[32], sig[80];
    const char *at = strstr(text, "\nsig ");
    if (!at)
        return false;
    sha256_init(&sum);
    sha256_add(&sum, text, at + 1 - text);
    sha256_end(&sum, hash);
    int n = unhex(sig, sizeof(sig), at + 5);
    return n && net_verify(key, sizeof(key), hash, sig, n);
}

static bool parse(void)
{
    char file[65];
    const char *kind = plat_update_kind();
    text[text_len] = 0;
    if (strncmp(text, "kingfisher-update 1\n", 20))
        return false;
    // Only what is above the signature counts
    char *end = strstr(text, "\nsig ");
    if (end)
        end[1] = 0;
    for (char *p = text, *e; *p; p = e)
    {
        e = p + strcspn(p, "\n");
        if (*e)
            *e++ = 0;
        if (!strncmp(p, "version ", 8))
            str_copy(update.version, sizeof(update.version), p + 8);
        else if (kind && !strncmp(p, kind, strlen(kind)) && p[strlen(kind)] == ' '
                 && sscanf(p + strlen(kind), " %d %64s", &update.size, file) == 2)
            update.can_install = update.size > 0 && unhex(want_sha, 32, file) == 32;
        else if (!strncmp(p, "notes ", 6))
        {
            str_copy(update.notes, sizeof(update.notes), p + 6);
            utf8_sanitize(update.notes);
            for (char *c = update.notes; *c; c++)
                if ((uint8_t)*c < 32)
                    *c = ' ';
        }
    }
    return good_version(update.version);
}

static void check_done(void)
{
    text[text_len] = 0;
    // Costs the DS a second, and there is nothing to protect if it cannot install
    bool can = plat_update_kind() && sizeof(key) > 1, ok = can && signed_by_us();
    if (!parse())
        finish(UP_FAILED, "The answer made no sense");
    else if (version_cmp(update.version, APP_VERSION) <= 0)
        finish(UP_CURRENT, "");
    else
    {
        update.can_install &= ok;
        if (can && !ok)
        {
            finish(UP_FAILED, "A new version was found, but its signature is wrong");
            return;
        }
        finish(UP_AVAILABLE, "");
        app_log(MSG_INFO, APP_NAME " %s is available, this is " APP_VERSION ". See Menu > Updates.", update.version);
        if (app.active != app.home)
            app.home->unread++;
    }
}

// ---------------------------------------------------------------- download

bool update_file_ok(const uint8_t sha256[32]) { return !memcmp(sha256, want_sha, 32); }

static bool take_file(const char *data, int n)
{
    sha256_add(&sum, data, n);
    return plat_update_write(data, n);
}

void update_download(void)
{
    char url[300];
    if (update.state != UP_AVAILABLE || !update.can_install)
        return;
    update.got = 0;
    sha256_init(&sum);
    if (!plat_update_open())
    {
        finish(UP_FAILED, "The SD card cannot be written");
        return;
    }
    snprintf(url, sizeof(url), UPDATE_URL "kingfisher.%s", plat_update_kind());
    http = http_get(url, update.size, REACH_ALL);
    update.state = UP_LOADING;
    if (!http)
    {
        plat_update_close(false);
        finish(UP_FAILED, "Not enough memory");
    }
}

void update_cancel(void)
{
    if (update.state != UP_LOADING)
        return;
    plat_update_close(false);
    finish(UP_AVAILABLE, "");
}

static void load_tick(void)
{
    uint8_t hash[32];
    const HttpInfo *i = http_poll(http, take_file);
    update.got = i->got;
    if (i->state == HTTP_BUSY)
        return;
    if (i->state == HTTP_FAILED)
    {
        plat_update_close(false);
        finish(UP_FAILED, i->error);
        return;
    }
    sha256_end(&sum, hash);
    bool ok = i->size == update.size && update_file_ok(hash);
    plat_update_close(ok);
    finish(ok ? UP_LOADED : UP_FAILED, ok ? "" : "The downloaded file is damaged");
}

void update_tick(void)
{
    if (!checked && app.conf.check_updates && app.link_up)
    {
        static uint32_t since;
        bool busy = false;
        for (Server *s = app.servers; s; s = s->next)
            busy |= s->state == SRV_CONNECTING || s->state == SRV_REGISTERING;
        if (!since || busy)
            since = plat_ticks_ms() | 1;
        else if (plat_ticks_ms() - since > FIRST_CHECK_MS)
            update_check(false);
    }
    if (!http)
        return;
    if (update.state == UP_LOADING)
    {
        load_tick();
        return;
    }
    const HttpInfo *i = http_poll(http, take_text);
    if (i->state == HTTP_DONE)
        check_done();
    else if (i->state == HTTP_FAILED)
        finish(UP_FAILED, i->status == 404 ? "Nothing has been released yet" : i->error);
}
