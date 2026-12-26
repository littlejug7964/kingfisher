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
#define PATIENCE_MS   60000

ChanList chanlist;

static void clear(void)
{
    for (int i = 0; i < chanlist.n; i++)
        free(chanlist.e[i]);
    free(chanlist.e);
    chanlist.e = NULL;
    chanlist.n = chanlist.seen = 0;
    chanlist.cut = false;
    chanlist.error[0] = 0;
}

static void send_list(void)
{
    Server *s = chanlist.srv;
    if (chanlist.over)
        server_send(s, "LIST >%d", chanlist.over);
    else if (chanlist.find[0] && strchr(s->elist, 'M'))
        server_send(s, "LIST *%s*", chanlist.find);
    else
        server_send(s, "LIST");
    s->lists_out++;
    chanlist.heard = plat_ticks_ms();
}

void chanlist_ask(Server *s, const char *find)
{
    clear();
    chanlist.srv = s;
    chanlist.busy = false;
    chanlist.over = 0;
    str_copy(chanlist.find, sizeof(chanlist.find), find);
    // These would end or split the parameter, or change its meaning
    chanlist.find[strcspn(chanlist.find, " ,*?")] = 0;
    app.revision++;
    if (s->state != SRV_ONLINE)
        str_copy(chanlist.error, sizeof(chanlist.error), "Not connected");
    else if ((s->caps & CAP_BOUNCER) && !s->parent)
        str_copy(chanlist.error, sizeof(chanlist.error), "Open one of the bouncer's networks first");
    else
    {
        chanlist.busy = true;
        if (!chanlist.find[0] && strchr(s->elist, 'U'))
            chanlist.over = FEW_USERS;
        send_list();
    }
}

void chanlist_drop(Server *s, const char *why)
{
    s->lists_out = 0;
    if (chanlist.srv != s)
        return;
    if (!why)
    {
        clear();
        chanlist.srv = NULL;
    }
    else if (chanlist.busy)
        str_copy(chanlist.error, sizeof(chanlist.error), why);
    chanlist.busy = false;
    app.revision++;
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
    if (!s->lists_out)
        return n == 321;                // the user's own /raw LIST: text, without the heading
    bool ours = chanlist.srv == s && chanlist.busy && s->lists_out == 1;
    chanlist.heard = plat_ticks_ms();
    if (n == 322 && ours)
    {
        if (++chanlist.seen % 100 == 0)
            app.revision++;             // the counter on screen
        if (server_is_channel(s, name) && (contains(name, chanlist.find) || contains(topic, chanlist.find)))
            keep(atoi(users), name, topic);
    }
    else if (n == 263 && ours)          // "try again later", perhaps without an end
    {
        str_copy(chanlist.error, sizeof(chanlist.error), topic);
        chanlist.heard -= PATIENCE_MS - 3000;
    }
    else if (n == 323)
    {
        s->lists_out--;
        if (!ours)
            return true;
        if (chanlist.over && chanlist.n < SMALL_NETWORK && !chanlist.error[0])
        {
            clear();
            chanlist.over = 0;
            send_list();
            return true;
        }
        if (chanlist.n)
            qsort(chanlist.e, chanlist.n, sizeof(*chanlist.e), busiest_first);
        chanlist.busy = false;
        app.revision++;
    }
    return true;
}

void chanlist_tick(void)
{
    Server *s = chanlist.srv;
    if (s && s->lists_out && (int32_t)(plat_ticks_ms() - chanlist.heard) > PATIENCE_MS)
    {
        char why[sizeof(chanlist.error)];
        str_copy(why, sizeof(why), chanlist.error[0] ? chanlist.error : "The server did not answer");
        chanlist_drop(s, why);
    }
}
