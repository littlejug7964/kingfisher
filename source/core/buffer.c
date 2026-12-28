// SPDX-License-Identifier: MIT
#include "core.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __3DS__
#define SCROLLBACK_MAX  4000        // messages in one buffer
#define SCROLLBACK_IDLE 1000        // kept in buffers that are not on screen
#define MEMORY_BUDGET   (12 * 1024 * 1024)
#else
#define SCROLLBACK_MAX  600
#define SCROLLBACK_IDLE 150
#define MEMORY_BUDGET   (900 * 1024)
#endif

static Buffer *all;                 // home, then per server: server, channels, queries

static int rank(const Buffer *b) { return b->type; }

static bool srv_order_before(const Server *a, const Server *b)
{
    for (const Server *s = app.servers; s; s = s->next)
    {
        if (s == a)
            return s != b;
        if (s == b)
            return false;
    }
    return false;
}

Buffer *buffer_new(Server *s, BufType type, const char *name)
{
    Buffer *b = calloc(1, sizeof(*b));
    if (!b)
        return NULL;
    b->srv = s;
    b->type = type;
    b->name = kf_strdup(name);
    b->last_used = plat_ticks_ms();
    Buffer **p = &all;
    for (; *p; p = &(*p)->next)
    {
        Buffer *o = *p;
        if (type == BUF_HOME)
            break;
        if (o->type == BUF_HOME)
            continue;
        if (o->srv == s)
        {
            if (rank(o) > rank(b) || (rank(o) == rank(b) && str_icmp(o->name, name) > 0))
                break;
        }
        else if (srv_order_before(s, o->srv))
            break;
    }
    b->next = *p;
    *p = b;
    app.revision++;
    return b;
}

Buffer *buffer_find(Server *s, const char *name)
{
    for (Buffer *b = all; b; b = b->next)
        if (b->srv == s && b->type >= BUF_CHANNEL && server_name_eq(s, b->name, name))
            return b;
    return NULL;
}

bool buffer_previews(const Buffer *b)
{
    if (!app.conf.previews || b->type < BUF_CHANNEL)
        return false;
    if (!app.conf.preview_channels)
        return true;
    int n = strlen(b->name);
    for (const char *p = app.conf.preview_channels; *p; p += *p == ',')
    {
        int k = strcspn(p, ",");
        if (k == n && str_ieqn(p, b->name, n))
            return true;
        p += k;
    }
    return false;
}

Buffer *sidebar_next(Buffer *b) { return b ? b->next : all; }

static void msg_free(Msg *m)
{
    app.msg_bytes -= sizeof(Msg) + m->size;
    free(m->reacts);
    free(m);
}

static void members_clear(Buffer *b)
{
    for (int i = 0; i < b->nmembers; i++)
        free(b->members[i]);
    free(b->members);
    b->members = NULL;
    b->nmembers = b->members_cap = 0;
}

void buffer_close(Buffer *b)
{
    for (Buffer **p = &all; *p; p = &(*p)->next)
        if (*p == b)
        {
            if (app.active == b)
            {
                Buffer *n = app.last_active && app.last_active != b ? app.last_active
                          : b->srv && b->srv->buf != b ? b->srv->buf : app.home;
                buffer_activate(n);
            }
            if (app.last_active == b)
                app.last_active = NULL;
            *p = b->next;
            break;
        }
    for (int i = 0; i < b->nmsgs; i++)
        msg_free(b->msgs[i]);
    free(b->msgs);
    members_clear(b);
    free(b->name);
    free(b->topic);
    free(b);
    app.revision++;
}

void buffer_trim(Buffer *b, int keep)
{
    int drop = b->nmsgs - keep;
    if (drop <= 0)
        return;
    for (int i = 0; i < drop; i++)
        msg_free(b->msgs[i]);
    memmove(b->msgs, b->msgs + drop, sizeof(Msg *) * keep);
    b->nmsgs = keep;
    b->hist_end = false;            // what we dropped can be fetched again
}

static void enforce_budget(void)
{
    while (app.msg_bytes > MEMORY_BUDGET)
    {
        Buffer *old = NULL;
        for (Buffer *b = all; b; b = b->next)
            if (b != app.active && b->nmsgs > 30 && (!old || (int32_t)(b->last_used - old->last_used) < 0))
                old = b;
        if (!old)
        {
            if (!app.active || app.active->nmsgs <= 60)
                return;
            buffer_trim(app.active, app.active->nmsgs / 2);
            continue;
        }
        buffer_trim(old, 30);
    }
}

void buffer_activate(Buffer *b)
{
    if (!b || app.active == b)
        return;
    Buffer *prev = app.active;
    if (prev)
    {
        prev->last_used = plat_ticks_ms();
        prev->scroll = 0;
        prev->divider = 0;
        buffer_trim(prev, SCROLLBACK_IDLE);
        app.last_active = prev;
    }
    app.active = b;
    b->last_used = plat_ticks_ms();
    if (b->unread || b->unread_hint)
        b->divider = b->read_marker;
    app.read_due = plat_ticks_ms() + 1000;
    if (b->srv && b->srv->state == SRV_ONLINE && (b->srv->caps & CAP_HISTORY) && !b->hist_loaded
        && b->type >= BUF_CHANNEL)
        b->hist_want = true;
    app.revision++;
}

Buffer *buffer_step(int dir, bool unread_only)
{
    Buffer *list[256];
    int n = 0, at = 0;
    for (Buffer *b = all; b && n < 256; b = b->next)
    {
        if (b == app.active)
            at = n;
        list[n++] = b;
    }
    // Mentions come first when hunting for unread buffers
    for (int pass = unread_only ? 0 : 2; pass < 3; pass++)
    {
        if (unread_only && pass == 2)
            break;
        for (int i = 1; i < n; i++)
        {
            Buffer *b = list[(at + dir * i + n * 2) % n];
            if (pass == 2 || (pass == 0 && b->highlight)
                || (pass == 1 && (b->unread || b->unread_hint) && b->type >= BUF_CHANNEL))
                return b;
        }
    }
    return NULL;
}

Member *buffer_member(Buffer *b, const char *nick)
{
    for (int i = 0; i < b->nmembers; i++)
        if (server_name_eq(b->srv, b->members[i]->nick, nick))
            return b->members[i];
    return NULL;
}

Msg *buffer_add(Buffer *b, MsgType type, int flags, int64_t time, const char *id,
                const char *nick, const char *text)
{
    static char clean[4096];
    emoji_to_text(clean, sizeof(clean), text);
    for (char *p = clean; *p; p++)
        if (*p == '\t' || *p == '\r')
            *p = ' ';

    // Usually appended; history pages slot in by time
    int at = b->nmsgs;
    while (at > 0 && b->msgs[at - 1]->time > time)
        at--;

    // Overlapping history pages and reconnects repeat messages. Some bouncers
    // store history with whole seconds only, so a replayed message may be up to
    // a second older than the live copy we already have.
    if (flags & MF_HISTORY)
    {
        int64_t from = time - time % 1000, to = time % 1000 ? time : time + 999;
        int i = at;
        while (i < b->nmsgs && b->msgs[i]->time <= to)
            i++;
        for (i--; i >= 0 && b->msgs[i]->time >= from; i--)
        {
            Msg *m = b->msgs[i];
            if (m->time != time && m->time % 1000 && time % 1000)
                continue;               // both precise and different: distinct
            if ((*id && *m->id) ? !strcmp(m->id, id)
                                : !strcmp(m->nick, nick) && !strcmp(m->text, clean))
                return NULL;
        }
    }

    if (b->nmsgs == b->cap)
    {
        int cap = b->cap ? b->cap * 2 : 16;
        Msg **n = realloc(b->msgs, sizeof(Msg *) * cap);
        if (!n)
            return NULL;
        b->msgs = n;
        b->cap = cap;
    }
    size_t a = strlen(id) + 1, c = strlen(nick) + 1, d = strlen(clean) + 1;
    Msg *m = malloc(sizeof(Msg) + a + c + d);
    if (!m)
    {
        buffer_trim(b, b->nmsgs / 2);
        return NULL;
    }
    memset(m, 0, sizeof(*m));
    m->time = time;
    m->type = type;
    m->flags = flags;
    m->size = a + c + d;
    m->id = memcpy(m->data, id, a);
    m->nick = memcpy(m->data + a, nick, c);
    m->text = memcpy(m->data + a + c, clean, d);
    memmove(b->msgs + at + 1, b->msgs + at, sizeof(Msg *) * (b->nmsgs - at));
    b->msgs[at] = m;
    b->nmsgs++;
    app.msg_bytes += sizeof(Msg) + m->size;
    if (time > b->latest && b->type >= BUF_CHANNEL)
        b->latest = time;

    int limit = b == app.active ? SCROLLBACK_MAX : SCROLLBACK_IDLE;
    if (b->nmsgs > limit + 20)
    {
        buffer_trim(b, limit);
        // The new message may itself have been among the oldest
        bool alive = false;
        for (int i = b->nmsgs - 1; i >= 0 && !alive; i--)
            alive = b->msgs[i] == m;
        if (!alive)
            m = NULL;
    }
    if (app.msg_bytes > MEMORY_BUDGET)
        enforce_budget();
    app.revision++;
    return m;
}

void app_log(MsgType type, const char *fmt, ...)
{
    char tmp[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (app.home)
        buffer_add(app.home, type, 0, app_utc_ms(), "", "", tmp);
}

static bool add_match(char out[][40], int *n, int max, const char *word, const char *cand,
                      const char *suffix)
{
    size_t len = strlen(word);
    if (!str_ieqn(cand, word, len) || strlen(cand) + strlen(suffix) >= 40)
        return *n < max;
    for (int i = 0; i < *n; i++)
        if (str_ieqn(out[i], cand, strlen(cand)) && strlen(out[i]) == strlen(cand) + strlen(suffix))
            return *n < max;
    if (*n < max)
        snprintf(out[(*n)++], 40, "%s%s", cand, suffix);
    return *n < max;
}

int app_complete(Buffer *b, const char *word, bool line_start, char out[][40], int max)
{
    static const char *const cmds[] = {
        "/join", "/msg", "/me", "/part", "/query", "/nick", "/topic", "/list", "/names", "/whois", "/dcc", "/away",
        "/back", "/kick", "/invite", "/mode", "/notice", "/close", "/clear", "/connect",
        "/disconnect", "/bouncer", "/raw", "/help", NULL
    };
    int n = 0;
    if (!b || !*word)
        return 0;
    if (line_start && *word == '/')
    {
        for (int i = 0; cmds[i] && add_match(out, &n, max, word, cmds[i], ""); i++)
            ;
        return n;
    }
    if (!b->srv)
        return 0;
    if (server_is_channel(b->srv, word))
    {
        for (Buffer *o = all; o; o = o->next)
            if (o->srv == b->srv && o->type == BUF_CHANNEL && !add_match(out, &n, max, word, o->name, ""))
                break;
        return n;
    }
    // People who spoke recently first, then the member list
    const char *suffix = line_start ? ": " : " ";
    for (int i = b->nmsgs - 1; i >= 0 && i >= b->nmsgs - 100; i--)
        if (b->msgs[i]->type <= MSG_NOTICE && *b->msgs[i]->nick && !(b->msgs[i]->flags & MF_OWN)
            && !add_match(out, &n, max, word, b->msgs[i]->nick, suffix))
            return n;
    for (int i = 0; i < b->nmembers; i++)
        if (!server_is_me(b->srv, b->members[i]->nick)
            && !add_match(out, &n, max, word, b->members[i]->nick, suffix))
            return n;
    return n;
}
