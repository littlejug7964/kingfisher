// SPDX-License-Identifier: MIT
// Private chats that the user closed. A bouncer lists everyone we wrote with
// lately and does not know what was closed, so each start would bring them back.
#include "core.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CLOSED_MAX 100

typedef struct Closed { struct Closed *next; int64_t until; char nick[48], where[100]; } Closed;
static Closed *closed;                  // newest first

static void place(const Server *s, char *out, size_t size)
{
    snprintf(out, size, "%s/%s", s->conf->name, s->netid ? s->netid : "");
}

static Closed **find(const Server *s, const char *nick)
{
    char where[sizeof(closed->where)];
    place(s, where, sizeof(where));
    Closed **p = &closed;
    while (*p && (strcmp((*p)->where, where) || !server_name_eq(s, (*p)->nick, nick)))
        p = &(*p)->next;
    return p;
}

static void put(int64_t until, const char *nick, const char *where)
{
    Closed *c = calloc(1, sizeof(*c));
    if (!c)
        return;
    c->until = until;
    str_copy(c->nick, sizeof(c->nick), nick);
    str_copy(c->where, sizeof(c->where), where);
    c->next = closed;
    closed = c;
}

static void drop(Closed **p)
{
    Closed *c = *p;
    *p = c->next;
    free(c);
}

static void save(void)
{
    int n = 0;
    Closed **p = &closed;
    while (*p && ++n <= CLOSED_MAX)
        p = &(*p)->next;
    while (*p)
        drop(p);
    size_t size = 1 + CLOSED_MAX * (sizeof(Closed) + 24), o = 0;
    char *t = malloc(size);
    if (!t)
        return;
    t[0] = 0;
    for (Closed *c = closed; c; c = c->next)
        o += snprintf(t + o, size - o, "%lld %s %s\n", (long long)c->until, c->nick, c->where);
    plat_save("closed.txt", t);
    free(t);
}

void closed_load(const char *text)
{
    while (closed)
        drop(&closed);
    long long until;
    char nick[48], where[100];
    for (int n; sscanf(text, "%lld %47s %99[^\r\n]%n", &until, nick, where, &n) == 3; text += n)
        put(until, nick, where);
    Closed *turned = NULL;              // the file starts with the newest
    for (Closed *c = closed, *next; c; c = next)
    {
        next = c->next;
        c->next = turned;
        turned = c;
    }
    closed = turned;
}

// Whatever comes after the last message opens it again
void closed_add(const Buffer *b)
{
    int64_t until = b->latest;
    if (b->nmsgs && b->msgs[b->nmsgs - 1]->time > until)
        until = b->msgs[b->nmsgs - 1]->time;
    if (!until)
        until = app_utc_ms();
    char where[sizeof(closed->where)];
    Closed **p = find(b->srv, b->name);
    if (*p)
        drop(p);
    place(b->srv, where, sizeof(where));
    put(until + 999, b->name, where);   // history can have whole seconds only
    save();
}

void closed_forget(const Server *s, const char *nick)
{
    Closed **p = find(s, nick);
    if (!*p)
        return;
    drop(p);
    save();
}

bool closed_has(const Server *s, const char *nick, int64_t latest)
{
    Closed *c = *find(s, nick);
    return c && latest <= c->until;
}
