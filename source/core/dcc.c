// SPDX-License-Identifier: MIT
// Receives files that people send with DCC. The file comes straight from the
// sender's computer, unencrypted, so nothing happens without the user's yes.
// Everything in the offer is written by a stranger.
#include "core.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define SILENCE_MS  60000
#define OLD_MS      120000          // offers from a while ago: a bouncer's backlog
#define QUIET_MS    300000          // after a no, the same person cannot ask again for now
#define SIZE_LIMIT  0xFFFFFFFFLL    // of FAT32

Dcc dcc;
static Conn *conn;
static uint32_t heard, second;
static int64_t second_got, confirmed;
static char refused[sizeof(dcc.nick)];
static uint32_t refused_at;

static void say(Server *s, const char *nick, MsgType type, const char *text)
{
    Buffer *b = s ? buffer_find(s, nick) : NULL;
    if (!b && s)
        b = s->buf;
    if (b)
        buffer_add(b, type, 0, app_utc_ms(), "", "", text);
    else
        app_log(type, "%s", text);
    app.revision++;
}

void dcc_size(char *out, size_t size, int64_t n)
{
    if (n <= 0)
        str_copy(out, size, "unknown size");
    else if (n < 1000 * 1024)
        snprintf(out, size, "%d KB", (int)((n + 1023) / 1024));
    else
        snprintf(out, size, "%d.%d MB", (int)(n >> 20), (int)((n & 0xFFFFF) * 10 >> 20));
}

// A plain name: no folders, nothing FAT refuses, nothing that disguises the ending
void dcc_clean_name(char *out, size_t size, const char *name)
{
    char t[300];
    for (const char *p = name; *p; p++)
        if (*p == '/' || *p == '\\')
            name = p + 1;
    int o = 0;
    for (const uint8_t *p = (const uint8_t *)name; *p && o < (int)sizeof(t) - 1; p++)
    {
        // Marks that turn the writing direction around
        if (p[0] == 0xE2 && ((p[1] == 0x80 && ((p[2] >= 0x8E && p[2] <= 0x8F) || (p[2] >= 0xAA && p[2] <= 0xAE)))
                             || (p[1] == 0x81 && p[2] >= 0xA6 && p[2] <= 0xA9)))
        {
            t[o++] = '_';
            p += 2;
        }
        else
            t[o++] = *p < 32 || *p == 127 || strchr("<>:\"|?*", *p) ? '_' : *p;
    }
    t[o] = 0;
    utf8_sanitize(t);
    char *s = t;
    while (*s == '.' || *s == ' ')
        s++;
    // Too long: shorten the middle, the ending says what it is
    size_t n = strlen(s);
    const char *dot = strrchr(s, '.');
    if (n >= size && dot && strlen(dot) < 12)
    {
        str_copy(out, size - strlen(dot), s);
        strcat(out, dot);
    }
    else
        str_copy(out, size, s);
    for (n = strlen(out); n && (out[n - 1] == '.' || out[n - 1] == ' ');)
        out[--n] = 0;
    if (!*out)
        str_copy(out, size, "file");
}

static char *word(char **p)
{
    while (**p == ' ')
        ++*p;
    char *w = *p;
    if (*w == '"' && strchr(w + 1, '"'))
    {
        *p = strchr(++w, '"');
        *(*p)++ = 0;
        return w;
    }
    *p += strcspn(*p, " ");
    if (**p)
        *(*p)++ = 0;
    return w;
}

// Either one number or 1.2.3.4
static bool address(char *out, size_t size, const char *w)
{
    unsigned a, b, c, d;
    char end;
    if (strchr(w, '.'))
    {
        if (sscanf(w, "%3u.%3u.%3u.%3u%c", &a, &b, &c, &d, &end) != 4)
            return false;
    }
    else
    {
        char *e;
        unsigned long long n = strtoull(w, &e, 10);
        if (*w < '0' || *w > '9' || *e || n > 0xFFFFFFFFu)
            return false;
        a = n >> 24 & 255; b = n >> 16 & 255; c = n >> 8 & 255; d = n & 255;
    }
    // This console itself, or no single computer
    if (!a || a == 127 || a >= 224 || a > 255 || b > 255 || c > 255 || d > 255)
        return false;
    snprintf(out, size, "%u.%u.%u.%u", a, b, c, d);
    return true;
}

void dcc_offer(Server *s, const char *nick, char *text, int64_t time)
{
    char *p = text, name[sizeof(dcc.name)], host[sizeof(dcc.host)], t[300];
    char *kind = word(&p);
    if (app_utc_ms() - time > OLD_MS)
        return;
    if (strcasecmp(kind, "SEND"))
    {
        if (!strcasecmp(kind, "CHAT") || !strcasecmp(kind, "SSEND"))
        {
            snprintf(t, sizeof(t), "%s offered DCC %s, which this version cannot do", nick, *kind == 'C' || *kind == 'c' ? "CHAT" : "SSEND");
            say(s, nick, MSG_INFO, t);
        }
        return;
    }
    dcc_clean_name(name, sizeof(name), word(&p));
    char *ip = word(&p), *port = word(&p), *size = word(&p);
    int64_t bytes = strtoll(size, NULL, 10);
    int n = atoi(port);
    const char *why = NULL;
    if (!plat_files())
        why = "receiving files works on the 3DS only";
    else if (*port == '0' && !n)
        why = "it asks this console to wait for a connection, which cannot get through most routers. Ask for a normal (active) DCC";
    else if (!address(host, sizeof(host), ip) || n < 1024 || n > 65535 || bytes < 0)
        why = "the offer is not valid";
    else if (bytes > SIZE_LIMIT || bytes > plat_files_room())
        why = "it does not fit on the SD card";
    else if (dcc.state != DCC_IDLE)
        why = "one file at a time. Ask again later";
    else if (refused[0] && !strcasecmp(nick, refused) && plat_ticks_ms() - refused_at < QUIET_MS)
        why = "you declined a file from this person a moment ago";
    if (why)
    {
        snprintf(t, sizeof(t), "%s wants to send %s: %s", nick, name, why);
        say(s, nick, MSG_INFO, t);
        return;
    }
    memset(&dcc, 0, sizeof(dcc));
    dcc.state = DCC_OFFERED;
    dcc.srv = s;
    dcc.port = n;
    dcc.size = bytes;
    str_copy(dcc.nick, sizeof(dcc.nick), nick);
    str_copy(dcc.name, sizeof(dcc.name), name);
    str_copy(dcc.host, sizeof(dcc.host), host);
    plat_notify();
    app.revision++;
}

static void finish(const char *error)
{
    char t[400], size[24];
    if (conn)
        net_close(conn);
    conn = NULL;
    if (!plat_file_close(!error) && !error)
        error = "it could not be saved";
    dcc_size(size, sizeof(size), dcc.got);
    if (error)
        snprintf(t, sizeof(t), "%s from %s did not arrive: %s", dcc.name, dcc.nick, error);
    else
        snprintf(t, sizeof(t), "Received %s from %s (%s). It is in %s", dcc.name, dcc.nick, size, plat_files_dir());
    say(dcc.srv, dcc.nick, error ? MSG_ERROR : MSG_INFO, t);
    // The user may be somewhere else by now
    Buffer *b = app.active;
    if (b && (dcc.srv ? b != dcc.srv->buf && b != buffer_find(dcc.srv, dcc.nick) : b != app.home))
        buffer_add(b, error ? MSG_ERROR : MSG_INFO, 0, app_utc_ms(), "", "", t);
    dcc.state = DCC_IDLE;
}

void dcc_answer(bool yes)
{
    if (dcc.state != DCC_OFFERED)
        return;
    if (!yes)
    {
        str_copy(refused, sizeof(refused), dcc.nick);
        refused_at = plat_ticks_ms();
        dcc.state = DCC_IDLE;
        return;
    }
    dcc.state = DCC_RUNNING;
    heard = second = plat_ticks_ms();
    second_got = confirmed = 0;
    if (!plat_file_open(dcc.name, sizeof(dcc.name)))
        finish("the file could not be created on the SD card");
    else if (!(conn = net_open(dcc.host, dcc.port, false, CERT_STRICT, REACH_ALL)))
        finish("too many connections");
}

void dcc_cancel(void)
{
    if (dcc.state == DCC_RUNNING)
        finish("cancelled");
    else
        dcc_answer(false);
}

void dcc_forget(Server *s)
{
    if (dcc.srv == s)
        dcc.srv = NULL;
}

void dcc_tick(void)
{
    static char buf[8192];
    if (dcc.state != DCC_RUNNING)
        return;
    uint32_t now = plat_ticks_ms();
    const char *detail;
    // Before reading: what arrived until then is still to be had
    NetState state = net_state(conn, &detail);
    int n, budget = 8;
    bool more = false;
    while (budget-- && (n = net_read(conn, buf, sizeof(buf))) > 0)
    {
        if (dcc.size && n > dcc.size - dcc.got)
            n = dcc.size - dcc.got;
        if (dcc.got + n > SIZE_LIMIT || !plat_file_write(buf, n))
        {
            finish("it could not be saved. Is the SD card full?");
            return;
        }
        dcc.got += n;
        heard = now;
        more = true;
        if (dcc.size && dcc.got == dcc.size)
            break;
    }
    // How much is here by now. Some senders wait for this after every block, but
    // others have hung up already and it would cost us what is still on its way.
    if (dcc.got != confirmed && state == NET_UP && (!more || now - second >= 1000 || dcc.got == dcc.size))
    {
        char ack[4] = {dcc.got >> 24, dcc.got >> 16, dcc.got >> 8, dcc.got};
        if (net_write(conn, ack, 4))
            confirmed = dcc.got;
    }
    if (now - second >= 1000)
    {
        dcc.rate = (dcc.got - second_got) * 1000 / (now - second);
        second = now;
        second_got = dcc.got;
    }
    if (dcc.size && dcc.got == dcc.size)
        finish(NULL);
    else if (state == NET_CLOSED && !more)
        finish(!dcc.size && dcc.got ? NULL : dcc.got ? "the sender stopped" : *detail ? detail : "the sender hung up");
    else if (now - heard > SILENCE_MS)
        finish("the sender went silent");
}
