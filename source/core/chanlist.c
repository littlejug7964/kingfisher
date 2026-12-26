// SPDX-License-Identifier: MIT
// The channels of a network, from /list. Big networks have tens of thousands,
// so only the busiest are kept, and the server is asked to leave out small
// ones where it can. A search finds those.
#include "core.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#ifdef __3DS__
#define LIST_MAX    2000
#define TOPIC_MAX   300
#define FEW_USERS   10          // not worth listing at first
#else
#define LIST_MAX    300
#define TOPIC_MAX   120
#define FEW_USERS   50
#endif
#define SMALL_NETWORK 40        // fewer results than this: list everything after all

// Many networks refuse a LIST that comes too soon after the last one, some
// without naming the command (263 with only a text). soju does not understand
// that: it waits for the end of the list and holds back every later LIST, from
// all devices, until its connection to the network restarts. So leave time
// between requests, and get soju going again when nothing comes back.
enum
{
    GAP_MS      = 12000,        // usual limit: one per 10 seconds
    SLOW_GAP_MS = 30000,        // for networks that refused before
    SILENCE_MS  = 25000,        // nothing at all came back
    PATIENCE_MS = 60000,        // it stopped in the middle
    QUIET_MS    = 10000,
    RETRIES     = 2,
    KEEP_MS     = 10 * 60000,   // the full list, while the user searches
};

ChanList chanlist;
static struct { Server *srv; ChanEntry **e; int n, over, seen; bool cut; uint32_t at; } full;

static bool past(uint32_t t) { return (int32_t)(plat_ticks_ms() - t) >= 0; }

static void entries_free(ChanEntry **e, int n)
{
    for (int i = 0; i < n; i++)
        free(e[i]);
    free(e);
}

static void clear(void)
{
    entries_free(chanlist.e, chanlist.n);
    chanlist.e = NULL;
    chanlist.n = chanlist.seen = 0;
    chanlist.cut = false;
    chanlist.error[0] = 0;
}

static void forget_full(void)
{
    entries_free(full.e, full.n);
    memset(&full, 0, sizeof(full));
}

static void send_list(void)
{
    Server *s = chanlist.srv;
    clear();
    chanlist.waiting = false;
    if (chanlist.over)
        server_send(s, "LIST >%d", chanlist.over);
    else if (chanlist.find[0] && strchr(s->elist, 'M'))
        server_send(s, "LIST *%s*", chanlist.find);
    else
        server_send(s, "LIST");
    s->list_out = s->list_used = true;
    s->list_at = s->list_heard = plat_ticks_ms();
}

// As soon as the network should accept it
static void send_soon(void)
{
    Server *s = chanlist.srv;
    chanlist.at = s->list_used ? s->list_at + (s->list_slow ? SLOW_GAP_MS : GAP_MS) : plat_ticks_ms();
    chanlist.waiting = true;
    if (!s->list_out && past(chanlist.at))
        send_list();
}

static void keep(int users, const char *name, const char *topic);
static bool contains(const char *text, const char *word);
static int busiest_first(const void *a, const void *b);

static void finish(void)
{
    if (chanlist.n)
        qsort(chanlist.e, chanlist.n, sizeof(*chanlist.e), busiest_first);
    chanlist.busy = chanlist.waiting = false;
    app.revision++;
}

void chanlist_ask(Server *s, const char *find)
{
    bool complete = chanlist.srv && !chanlist.busy && !chanlist.error[0] && !chanlist.find[0] && chanlist.n;
    char word[sizeof(chanlist.find)];
    str_copy(word, sizeof(word), find);
    // These would end or split the parameter, or change its meaning
    word[strcspn(word, " ,*?")] = 0;
    if (complete && (chanlist.srv != s || word[0]))
    {
        forget_full();
        full.srv = chanlist.srv; full.e = chanlist.e; full.n = chanlist.n; full.over = chanlist.over;
        full.seen = chanlist.seen; full.cut = chanlist.cut; full.at = plat_ticks_ms();
        chanlist.e = NULL;
        chanlist.n = 0;
    }
    else if (complete)
        forget_full();          // asked for the same again: it should be fresh
    clear();
    if (full.srv && past(full.at + KEEP_MS))
        forget_full();
    chanlist.srv = s;
    chanlist.busy = chanlist.waiting = false;
    chanlist.over = chanlist.tries = chanlist.nudges = 0;
    str_copy(chanlist.find, sizeof(chanlist.find), word);
    app.revision++;
    if (s->state != SRV_ONLINE)
        str_copy(chanlist.error, sizeof(chanlist.error), "Not connected");
    else if ((s->caps & CAP_BOUNCER) && !s->parent)
        str_copy(chanlist.error, sizeof(chanlist.error), "Open one of the bouncer's networks first");
    else if (full.srv == s && !word[0])
    {
        chanlist.e = full.e; chanlist.n = full.n; chanlist.over = full.over;
        chanlist.seen = full.seen; chanlist.cut = full.cut;
        memset(&full, 0, sizeof(full));
    }
    else if (full.srv == s && !full.cut && !full.over)
    {
        // Every channel is here already
        for (int i = 0; i < full.n; i++)
        {
            const char *name = full.e[i]->name, *topic = name + full.e[i]->topic;
            if (contains(name, word) || contains(topic, word))
                keep(full.e[i]->users, name, topic);
        }
        finish();
    }
    else
    {
        chanlist.busy = true;
        if (!word[0] && strchr(s->elist, 'U') && !s->list_small)
            chanlist.over = FEW_USERS;
        send_soon();
    }
}

void chanlist_drop(Server *s, const char *why)
{
    s->list_out = false;
    if (full.srv == s && !why)
        forget_full();
    if (chanlist.srv != s)
        return;
    if (!why)
    {
        clear();
        chanlist.srv = NULL;
    }
    else if (chanlist.busy)
        str_copy(chanlist.error, sizeof(chanlist.error), why);
    chanlist.busy = chanlist.waiting = false;
    app.revision++;
}

// Refused (why), or no answer (NULL)
static void failed(Server *s, const char *why)
{
    uint32_t now = plat_ticks_ms();
    s->list_out = false;
    s->list_slow = true;
    s->list_quiet = now + QUIET_MS;     // an end may still follow
    if (why)
        s->list_at = now;
    if (chanlist.srv != s || !chanlist.busy || (chanlist.waiting && why))
        return;
    str_copy(chanlist.error, sizeof(chanlist.error), why ? why : "The server did not answer");
    app.revision++;
    if (chanlist.n || (!chanlist.waiting && chanlist.tries == RETRIES))
    {
        finish();
        return;
    }
    if (!chanlist.waiting)
        chanlist.tries++;
    chanlist.waiting = true;
    chanlist.at = why ? now + SLOW_GAP_MS : now;
    // Twice: when another device was waiting too, soju sends its request first
    if (!why && s->parent)
        chanlist.nudges = 2;
}

// A LIST that goes around soju's queue. Its end takes the stuck one off the queue.
static void nudge(Server *s)
{
    uint32_t now = plat_ticks_ms();
    server_send(s, "PRIVMSG BouncerServ :network quote \"LIST #" APP_NAME "-none\"");
    chanlist.nudges--;
    s->list_at = now;
    s->list_quiet = now + QUIET_MS;
    chanlist.at = now + SLOW_GAP_MS;
}

bool chanlist_nudge_reply(Server *s, const char *nick, const char *target, const char *text)
{
    return s->list_quiet && !past(s->list_quiet)
        && ((!strcasecmp(nick, "BouncerServ") && !strncmp(text, "sent command to ", 16))
            || (!strcasecmp(target, "BouncerServ") && !strncmp(text, "network quote \"LIST #", 21)));
}

// The heap keeps the least busy channel on top while the list comes in
static void swap(int a, int b)
{
    ChanEntry *t = chanlist.e[a];
    chanlist.e[a] = chanlist.e[b];
    chanlist.e[b] = t;
}

static void keep(int users, const char *name, const char *topic)
{
    ChanEntry **e = chanlist.e;
    chanlist.cut |= chanlist.n == LIST_MAX;
    if (chanlist.n == LIST_MAX && users <= e[0]->users)
        return;
    if (!e && !(e = chanlist.e = malloc(LIST_MAX * sizeof(*e))))
        return;
    int nl = strlen(name) + 1, tl = strlen(topic);
    if (tl > TOPIC_MAX)
        for (tl = TOPIC_MAX; tl > 0 && ((uint8_t)topic[tl] & 0xC0) == 0x80;)
            tl--;
    ChanEntry *c = malloc(sizeof(*c) + nl + tl + 1);
    if (!c)
        return;
    c->users = users;
    c->topic = nl;
    memcpy(c->name, name, nl);
    memcpy(c->name + nl, topic, tl);
    c->name[nl + tl] = 0;
    if (chanlist.n < LIST_MAX)
    {
        int i = chanlist.n++;
        e[i] = c;
        for (; i && e[i]->users < e[(i - 1) / 2]->users; i = (i - 1) / 2)
            swap(i, (i - 1) / 2);
        return;
    }
    free(e[0]);
    e[0] = c;
    for (int i = 0, k; (k = i * 2 + 1) < chanlist.n; i = k)
    {
        if (k + 1 < chanlist.n && e[k + 1]->users < e[k]->users)
            k++;
        if (e[i]->users <= e[k]->users)
            break;
        swap(i, k);
    }
}

static bool contains(const char *text, const char *word)
{
    size_t n = strlen(word);
    for (; *text; text++)
        if (!strncasecmp(text, word, n))
            return true;
    return !n;
}

static int busiest_first(const void *a, const void *b)
{
    const ChanEntry *x = *(ChanEntry *const *)a, *y = *(ChanEntry *const *)b;
    return x->users != y->users ? (x->users < y->users ? 1 : -1) : strcasecmp(x->name, y->name);
}

bool chanlist_numeric(Server *s, int n, const char *name, const char *users, const char *topic)
{
    if (!s->list_out)                   // the user's own /raw LIST: text, without the heading
        return n == 321 || (s->list_quiet && !past(s->list_quiet));
    bool ours = chanlist.srv == s && chanlist.busy && !chanlist.waiting;
    s->list_heard = plat_ticks_ms();
    if (n == 322 && ours)
    {
        if (++chanlist.seen % 100 == 0)
            app.revision++;             // the counter on screen
        if (server_is_channel(s, name) && (contains(name, chanlist.find) || contains(topic, chanlist.find)))
            keep(atoi(users), name, topic);
    }
    else if (n == 263)
        failed(s, topic);
    else if (n == 323)
    {
        s->list_out = false;
        if (!ours)
            return true;
        if (chanlist.over && chanlist.n < SMALL_NETWORK)
        {
            s->list_small = true;
            clear();
            chanlist.over = 0;
            send_soon();
            app.revision++;
            return true;
        }
        finish();
    }
    return true;
}

void chanlist_tick(void)
{
    Server *s = chanlist.srv;
    if (!s || !chanlist.busy || s->state != SRV_ONLINE)
        return;
    if (s->list_out)
    {
        bool started = s->list_heard != s->list_at;
        if (past(s->list_heard + (started ? PATIENCE_MS : SILENCE_MS)))
            failed(s, NULL);
    }
    else if (chanlist.waiting && past(chanlist.at))
    {
        if (chanlist.nudges)
            nudge(s);
        else
            send_list();
    }
}
