// SPDX-License-Identifier: MIT
// IRC session: registration, IRCv3 capabilities, bouncer networks, history.
#include "core.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RX_LINE     (8191 + 1024)       // IRCv3 tags + message
#ifdef __3DS__
#define HIST_PAGE   100
#else
#define HIST_PAGE   50
#endif
#define PING_IDLE   90000
#define PING_WAIT   45000

#ifdef __3DS__
#define DEVICE "Nintendo 3DS"
#else
#define DEVICE "Nintendo DS"
#endif

App app;

static const struct { const char *name; uint32_t bit; } cap_table[] = {
    {"batch", CAP_BATCH}, {"message-tags", CAP_TAGS}, {"server-time", CAP_TIME},
    {"echo-message", CAP_ECHO}, {"sasl", CAP_SASL}, {"multi-prefix", CAP_MULTIPREFIX},
    {"away-notify", CAP_AWAY}, {"extended-join", CAP_EXTJOIN}, {"chghost", CAP_CHGHOST},
    {"setname", CAP_SETNAME}, {"invite-notify", CAP_INVITE}, {"account-notify", CAP_ACCOUNT},
    {"standard-replies", CAP_STDREPLIES},
    {"chathistory", CAP_HISTORY}, {"draft/chathistory", CAP_HISTORY},
    {"read-marker", CAP_READ}, {"draft/read-marker", CAP_READ},
    {"multiline", CAP_MULTILINE}, {"draft/multiline", CAP_MULTILINE},
    {"message-redaction", CAP_REDACT}, {"draft/message-redaction", CAP_REDACT},
    {"no-implicit-names", CAP_NONAMES}, {"draft/no-implicit-names", CAP_NONAMES},
    {"soju.im/no-implicit-names", CAP_NONAMES},
    {"soju.im/bouncer-networks", CAP_BOUNCER},
    {"soju.im/bouncer-networks-notify", CAP_BOUNCER_NOTIFY},
    {"znc.in/self-message", CAP_ZNC_SELF}, {"znc.in/playback", CAP_ZNC_PLAYBACK},
};
#define NCAPS (int)(sizeof(cap_table) / sizeof(*cap_table))

int64_t app_utc_ms(void) { return plat_now_ms() - (int64_t)app.tz_offset_min * 60000; }

static bool is(const char *a, const char *b) { return !strcmp(a, b); }

// ---------------------------------------------------------------- names

static int fold(const Server *s, int c)
{
    if (c >= 'A' && c <= 'Z')
        return c + 32;
    if (!s || !s->casemap_ascii)
        switch (c)
        {
            case '[': return '{';
            case ']': return '}';
            case '\\': return '|';
            case '~': return '^';
        }
    return c;
}

bool server_name_eq(const Server *s, const char *a, const char *b)
{
    while (*a && fold(s, (uint8_t)*a) == fold(s, (uint8_t)*b))
        a++, b++;
    return fold(s, (uint8_t)*a) == fold(s, (uint8_t)*b);
}

bool server_is_me(const Server *s, const char *nick) { return server_name_eq(s, s->nick, nick); }

bool server_is_channel(const Server *s, const char *name)
{
    return *name && strchr(s && s->chantypes[0] ? s->chantypes : "#&", *name) != NULL;
}

// ---------------------------------------------------------------- output

static void send_raw(Server *s, const char *line)
{
    char out[1100];
    size_t n = strcspn(line, "\r\n");       // never let input inject lines
    if (!s->conn || !n)
        return;
    if (n > sizeof(out) - 2)
        n = sizeof(out) - 2;
    memcpy(out, line, n);
    memcpy(out + n, "\r\n", 2);
    if (!net_write(s->conn, out, n + 2) && s->buf)
        buffer_add(s->buf, MSG_ERROR, 0, app_utc_ms(), "", "", "Send queue full, a command was lost");
}

void server_send(Server *s, const char *fmt, ...)
{
    char tmp[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    send_raw(s, tmp);
}

static void note(Server *s, MsgType t, const char *fmt, ...)
{
    char tmp[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    buffer_add(s->buf ? s->buf : app.home, t, 0, app_utc_ms(), "", "", tmp);
}

// ---------------------------------------------------------------- servers

Server *server_new(ServerConf *conf, Server *parent, const char *netid)
{
    Server *s = calloc(1, sizeof(*s));
    s->conf = conf;
    s->parent = parent;
    s->netid = netid ? kf_strdup(netid) : NULL;
    s->name = kf_strdup(conf->name);
    s->rx = malloc(RX_LINE);
    strcpy(s->chantypes, "#&");
    strcpy(s->prefix_modes, "ov");
    strcpy(s->prefix_chars, "@+");
    str_copy(s->nick, sizeof(s->nick), conf->nickname ? conf->nickname : "dsuser");
    Server **p = &app.servers;
    if (parent)
    {
        for (p = &parent->next; *p && (*p)->parent == parent; p = &(*p)->next)
            ;
    }
    else
        while (*p)
            p = &(*p)->next;
    s->next = *p;
    *p = s;
    s->buf = buffer_new(s, BUF_SERVER, s->name);
    return s;
}

static void batches_clear(Server *s)
{
    while (s->batches)
    {
        Batch *b = s->batches;
        s->batches = b->next;
        free(b->text);
        free(b);
    }
}

static void went_offline(Server *s, const char *why)
{
    if (s->conn)
        net_close(s->conn);
    s->conn = NULL;
    bool was = s->state != SRV_OFFLINE;
    s->state = SRV_OFFLINE;
    s->ready = false;
    batches_clear(s);
    s->elist[0] = 0;
    chanlist_drop(s, "The connection was lost");
    for (Buffer *b = sidebar_next(NULL); b; b = sidebar_next(b))
        if (b->srv == s)
        {
            b->joined = false;
            b->hist_req = HIST_NONE;
            b->names_req = false;
        }
    if (was && why)
        note(s, MSG_ERROR, "Disconnected: %s", why);
    if (s->want)
    {
        static const uint8_t wait[] = {5, 10, 20, 40, 60, 120};
        int n = s->retries < 6 ? s->retries++ : 5;
        s->retry_at = plat_ticks_ms() + wait[n] * 1000;
    }
    app.revision++;
}

void server_connect(Server *s)
{
    if (s->state != SRV_OFFLINE)
        return;
    s->want = true;
    s->retry_at = plat_ticks_ms();
}

void server_disconnect(Server *s, const char *reason)
{
    s->want = false;
    if (s->state >= SRV_REGISTERING)
        server_send(s, "QUIT :%s", reason && *reason ? reason : APP_NAME);
    went_offline(s, "by request");
}

void server_remove(Server *s)
{
    for (Server *c = app.servers, *n; c; c = n)
    {
        n = c->next;
        if (c->parent == s)
        {
            server_remove(c);
            n = app.servers;            // list changed, start over
        }
    }
    server_disconnect(s, NULL);
    for (Buffer *b = sidebar_next(NULL); b;)
    {
        Buffer *n = sidebar_next(b);
        if (b->srv == s)
        {
            if (s->buf == b)
                s->buf = NULL;
            buffer_close(b);
            n = sidebar_next(NULL);
        }
        b = n;
    }
    for (Server **p = &app.servers; *p; p = &(*p)->next)
        if (*p == s)
        {
            *p = s->next;
            break;
        }
    chanlist_drop(s, NULL);
    dcc_forget(s);
    free(s->netid);
    free(s->filehost);
    free(s->name);
    free(s->rx);
    free(s->upstream);
    free(s->upstream_error);
    free(s);
}

static void start_connection(Server *s)
{
    ServerConf *c = s->conf;
    s->conn = net_open(c->host, c->port, c->use_tls, c->accept_invalid_certs ? CERT_ANY : CERT_ASK, REACH_ALL);
    if (!s->conn)
    {
        note(s, MSG_ERROR, "Too many connections. Use /disconnect on another network, then /connect here.");
        s->want = false;
        return;
    }
    s->state = SRV_CONNECTING;
    s->rx_len = 0;
    s->rx_skip = false;
    s->caps = s->caps_ls = 0;
    s->cap_retry_single = s->sasl_started = s->sasl_ok = s->cap_done = s->no_cap = false;
    s->cap_pending = 0;
    str_set(&s->filehost, NULL);
    s->ready = false;
    s->ping_out = false;
    s->last_rx = plat_ticks_ms();
    note(s, MSG_INFO, "Connecting to %s:%d%s", c->host, c->port, c->use_tls ? " (TLS)" : "");
}

static const char *sasl_user(const Server *s)
{
    const ServerConf *c = s->conf;
    return c->sasl_user ? c->sasl_user : c->username ? c->username : c->nickname ? c->nickname : "";
}

static bool wants_sasl(const Server *s)
{
    const ServerConf *c = s->conf;
    // soju takes the bouncer login over SASL, which is needed before BOUNCER BIND
    return c->sasl_pass || (c->password && (s->caps_ls & CAP_BOUNCER) && (s->caps_ls & CAP_SASL));
}

static void begin_registration(Server *s)
{
    ServerConf *c = s->conf;
    s->state = SRV_REGISTERING;
    server_send(s, "CAP LS 302");
    if (c->password && !c->sasl_pass)
        server_send(s, "PASS :%s", c->password);
    server_send(s, "NICK %s", c->nickname ? c->nickname : "dsuser");
    const char *user = c->username ? c->username : c->sasl_user ? c->sasl_user
                     : c->nickname ? c->nickname : "dsuser";
    server_send(s, "USER %s 0 * :%s", user, c->realname ? c->realname : s->nick);
    str_copy(s->nick, sizeof(s->nick), c->nickname ? c->nickname : "dsuser");
}

static void cap_finish(Server *s)
{
    if (s->cap_done || s->cap_pending)
        return;
    if ((s->caps & CAP_SASL) && wants_sasl(s) && !s->sasl_ok)
    {
        if (!s->sasl_started)
        {
            s->sasl_started = true;
            server_send(s, "AUTHENTICATE PLAIN");
        }
        return;
    }
    if (s->netid)
        server_send(s, "BOUNCER BIND %s", s->netid);
    s->cap_done = true;
    server_send(s, "CAP END");
}

static uint32_t caps_wanted(const Server *s)
{
    uint32_t w = ~0u;
    if (!wants_sasl(s))
        w &= ~CAP_SASL;
    if (!s->conf->chathistory)
        w &= ~(CAP_HISTORY | CAP_READ);
    if (s->netid)
        w &= ~CAP_BOUNCER_NOTIFY;       // the control connection watches the list
    return w;
}

// Requests everything we know among the names in list (space separated)
static void cap_request(Server *s, char *list, bool single)
{
    char req[480] = "";
    size_t len = 0;
    uint32_t want = caps_wanted(s), have = s->caps;
    for (char *p = strtok(list, " "); p; p = strtok(NULL, " "))
    {
        p[strcspn(p, "=")] = 0;
        for (int i = 0; i < NCAPS; i++)
            if (is(cap_table[i].name, p) && (want & cap_table[i].bit) && !(have & cap_table[i].bit))
            {
                have |= cap_table[i].bit;   // one spelling is enough
                if (single)
                {
                    s->cap_pending++;
                    server_send(s, "CAP REQ :%s", p);
                }
                else if (len + strlen(p) + 2 < sizeof(req))
                    len += snprintf(req + len, sizeof(req) - len, "%s%s", len ? " " : "", p);
            }
    }
    if (len)
    {
        s->cap_pending++;
        server_send(s, "CAP REQ :%s", req);
    }
}

static void cap_ls_bits(Server *s, const char *list)
{
    while (*list)
    {
        size_t n = strcspn(list, " "), k = strcspn(list, " =");
        for (int i = 0; i < NCAPS; i++)
            if (strlen(cap_table[i].name) == k && !strncmp(cap_table[i].name, list, k))
                s->caps_ls |= cap_table[i].bit;
        list += n;
        while (*list == ' ')
            list++;
    }
}

static void on_cap(Server *s, IrcMsg *m)
{
    static char ls[2048];               // accumulated between continuation lines
    static Server *ls_owner;
    const char *sub = ircmsg_param(m, 1);
    char *list = m->nparams > 2 ? m->params[m->nparams - 1] : NULL;
    if (!list)
        return;
    if (str_ieq(sub, "LS") || str_ieq(sub, "NEW"))
    {
        bool more = m->nparams > 3 && is(m->params[2], "*");
        if (ls_owner != s)
            ls[0] = 0;
        ls_owner = s;
        size_t l = strlen(ls);
        snprintf(ls + l, sizeof(ls) - l, "%s ", list);
        if (more)
            return;
        cap_ls_bits(s, ls);
        cap_request(s, ls, false);
        ls[0] = 0;
        ls_owner = NULL;
        if (!s->cap_done)
            cap_finish(s);
    }
    else if (str_ieq(sub, "ACK") || str_ieq(sub, "DEL"))
    {
        bool ack = str_ieq(sub, "ACK");
        for (char *p = strtok(list, " "); p; p = strtok(NULL, " "))
            for (int i = 0; i < NCAPS; i++)
                if (is(cap_table[i].name, p + (*p == '-')))
                {
                    if (ack && *p != '-')
                        s->caps |= cap_table[i].bit;
                    else
                        s->caps &= ~cap_table[i].bit;
                }
        if (ack && s->cap_pending)
            s->cap_pending--;
        cap_finish(s);
    }
    else if (str_ieq(sub, "NAK"))
    {
        if (s->cap_pending)
            s->cap_pending--;
        if (!s->cap_retry_single)       // one bad name rejects the lot
        {
            s->cap_retry_single = true;
            cap_request(s, list, true);
        }
        cap_finish(s);
    }
}

static void on_authenticate(Server *s, const char *p)
{
    if (!is(p, "+"))
        return;
    const char *u = sasl_user(s), *pw = s->conf->sasl_pass ? s->conf->sasl_pass : s->conf->password;
    char raw[400], b64[540];
    size_t a = strlen(u), b = strlen(pw);
    if (a * 2 + b + 2 > sizeof(raw))
    {
        note(s, MSG_ERROR, "SASL credentials are too long");
        server_send(s, "AUTHENTICATE *");
        return;
    }
    memcpy(raw, u, a);
    raw[a] = 0;
    memcpy(raw + a + 1, u, a);
    raw[a * 2 + 1] = 0;
    memcpy(raw + a * 2 + 2, pw, b);
    size_t n = base64_encode(b64, (uint8_t *)raw, a * 2 + b + 2);
    for (size_t i = 0; i < n; i += 400)
        server_send(s, "AUTHENTICATE %.400s", b64 + i);
    if (n % 400 == 0)
        server_send(s, "AUTHENTICATE +");
    memset(raw, 0, sizeof(raw));
    memset(b64, 0, sizeof(b64));
}

// ---------------------------------------------------------------- history

static void request_history(Buffer *b, HistReq kind)
{
    Server *s = b->srv;
    char ts[32];
    int limit = s->hist_limit > 0 && s->hist_limit < HIST_PAGE ? s->hist_limit : HIST_PAGE;
    // Skip local notices when looking for a reference point
    Msg *ref = NULL;
    for (int i = 0; i < b->nmsgs && !ref; i++)
    {
        Msg *m = b->msgs[kind == HIST_BEFORE ? i : b->nmsgs - 1 - i];
        if (m->type <= MSG_NOTICE)
            ref = m;
    }
    if (kind != HIST_LATEST && !ref)
        kind = HIST_LATEST;
    if (kind == HIST_LATEST)
        server_send(s, "CHATHISTORY LATEST %s * %d", b->name, limit);
    else
    {
        // Ask for the whole second around the reference: the overlap is
        // recognised, a message lost between two pages would not be.
        int64_t sec = ref->time - ref->time % 1000;
        ms_to_iso(kind == HIST_BEFORE ? (b->hist_exact ? sec : sec + 1000) : sec - 1, ts);
        server_send(s, "CHATHISTORY %s %s timestamp=%s %d",
                    kind == HIST_BEFORE ? "BEFORE" : "LATEST", b->name, ts, limit);
    }
    b->hist_req = kind;
    b->hist_ticks = plat_ticks_ms();
    b->hist_count = b->hist_new = 0;
    b->hist_want = false;
}

void buffer_load_older(Buffer *b)
{
    Server *s = b->srv;
    if (!s || s->state != SRV_ONLINE || !(s->caps & CAP_HISTORY) || b->type < BUF_CHANNEL
        || b->hist_req || b->hist_end)
        return;
    for (Buffer *o = sidebar_next(NULL); o; o = sidebar_next(o))
        if (o->srv == s && o->hist_req)
            return;                     // one at a time keeps the pipe free
    request_history(b, HIST_BEFORE);
    app.revision++;
}

static void recount_unread(Buffer *b)
{
    // A channel without a marker was never read anywhere, so there is no
    // meaningful count; live messages still add up.
    if (!(b->srv->caps & CAP_READ) || (!b->read_marker && b->type == BUF_CHANNEL))
        return;
    int unread = 0;
    bool hl = false;
    for (int i = b->nmsgs - 1; i >= 0; i--)
    {
        Msg *m = b->msgs[i];
        if (m->time <= b->read_marker)
            break;
        if (m->type > MSG_NOTICE || (m->flags & MF_OWN))
            continue;
        unread++;
        hl |= (m->flags & MF_HIGHLIGHT) || b->type == BUF_QUERY;
    }
    b->unread = unread;
    b->highlight = hl;
}

static void check_unread(Buffer *b)
{
    if (b->hist_loaded)
    {
        recount_unread(b);
        b->unread_hint = false;
    }
    else if (b->latest > b->read_marker && (b->srv->caps & CAP_READ)
             && (b->read_marker || b->type == BUF_QUERY))
        b->unread_hint = b->hist_want = true;
    else
        b->unread_hint = b->hist_want = false;
    if (b == app.active)
    {
        if ((b->unread || b->unread_hint) && !b->divider)
            b->divider = b->read_marker;
        if (!b->hist_loaded)
            b->hist_want = true;
        app.read_due = plat_ticks_ms() + 1000;
    }
    app.revision++;
}

static void history_done(Buffer *b)
{
    int limit = b->srv->hist_limit > 0 && b->srv->hist_limit < HIST_PAGE ? b->srv->hist_limit : HIST_PAGE;
    if (b->hist_req == HIST_BEFORE && b->hist_new == 0)
    {
        if (b->hist_count >= limit && !b->hist_exact)
        {
            // More than a page within one second: step over it
            b->hist_exact = true;
            request_history(b, HIST_BEFORE);
            return;
        }
        b->hist_end = true;
    }
    b->hist_exact = false;
    if (b->hist_req == HIST_LATEST && b->hist_count < limit)
        b->hist_end = true;
    // A full page after a reconnect means there is a hole before it: keep only
    // the contiguous part, the rest can be scrolled back in.
    if (b->hist_req == HIST_CATCHUP && b->hist_count >= limit && b->hist_new == b->hist_count)
        buffer_trim(b, b->hist_new);
    if (b->hist_req != HIST_BEFORE)
    {
        b->hist_loaded = true;
        check_unread(b);
    }
    b->hist_req = HIST_NONE;
    app.revision++;
}

static Batch *batch_find(Server *s, const char *ref)
{
    for (Batch *b = s->batches; b; b = b->next)
        if (is(b->ref, ref))
            return b;
    return NULL;
}

// ---------------------------------------------------------------- events

// Local notices were stamped before we knew the zone: move them to real UTC
static void tz_learned(int minutes)
{
    int64_t shift = (int64_t)(minutes - app.tz_offset_min) * 60000;
    app.tz_known = true;
    if (!shift)
        return;
    app.tz_offset_min = minutes;
    for (Buffer *b = sidebar_next(NULL); b; b = sidebar_next(b))
        for (int i = 0; i < b->nmsgs; i++)
        {
            Msg *m = b->msgs[i];
            if (m->type >= MSG_INFO)
                m->time -= shift;
            int j = i;
            for (; j > 0 && b->msgs[j - 1]->time > m->time; j--)
                b->msgs[j] = b->msgs[j - 1];
            b->msgs[j] = m;
        }
    app_log(MSG_INFO, "Time zone looks like UTC%c%d:%02d", minutes < 0 ? '-' : '+',
            abs(minutes) / 60, abs(minutes) % 60);
}

// The DS has no idea of time zones, but its clock shows local time. Any
// trustworthy UTC time tells us the difference.
void app_learn_utc(int64_t utc)
{
    if (app.tz_known || !app.conf.tz_auto)
        return;
    int diff = (int)((plat_now_ms() - utc) / 1000);
    int q = (diff + (diff >= 0 ? 450 : -450)) / 900;
    if (q >= -56 && q <= 56)
        tz_learned(q * 15);
    else
    {
        app.tz_known = true;
        app_log(MSG_ERROR, "The console's clock is wrong by days. Set it in the system menu.");
    }
}

static int64_t msg_time(Server *s, const IrcMsg *m, bool history)
{
    char ts[40];
    int64_t t;
    if (!ircmsg_tag(m->tags, "time", ts, sizeof(ts)) || !(t = iso_to_ms(ts)))
        return app_utc_ms();
    if (!history && s->ready)
        app_learn_utc(t);
    return t;
}

static bool word_char(uint32_t c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c >= 0x80;
}

static bool mentions(const char *text, const char *word, size_t len)
{
    if (!len)
        return false;
    for (const char *p = text; *p; p++)
        if (str_ieqn(p, word, len) && (p == text || !word_char((uint8_t)p[-1])) && !word_char((uint8_t)p[len]))
            return true;
    return false;
}

static bool is_highlight(Server *s, const char *text)
{
    if (mentions(text, s->nick, strlen(s->nick)))
        return true;
    for (const char *w = app.conf.highlight_words; w && *w;)
    {
        size_t n = strcspn(w, ",");
        if (mentions(text, w, n))
            return true;
        w += n + (w[n] == ',');
    }
    return false;
}

static void typing_set(Buffer *b, const char *nick, bool on)
{
    int slot = -1;
    for (int i = 0; i < 3; i++)
    {
        if (b->typing[i][0] && server_name_eq(b->srv, b->typing[i], nick))
        {
            slot = i;
            break;
        }
        if (!b->typing[i][0] && slot < 0)
            slot = i;
    }
    if (slot < 0)
        return;
    if (!on)
    {
        if (server_name_eq(b->srv, b->typing[slot], nick))
            b->typing[slot][0] = 0;
    }
    else
    {
        str_copy(b->typing[slot], sizeof(b->typing[slot]), nick);
        b->typing_until[slot] = plat_ticks_ms() + 6500;
    }
    if (b == app.active)
        app.revision++;
}

static void event_text(Buffer *b, int64_t t, const char *text)
{
    buffer_add(b, MSG_EVENT, 0, t, "", "", text);
}

// Joins, parts and quits share one line while nothing else happens
static void event_traffic(Buffer *b, int64_t t, char sign, const char *nick)
{
    if (!app.conf.show_joins)
        return;
    char tmp[256];
    if (b->nmsgs)
    {
        Msg *l = b->msgs[b->nmsgs - 1];
        if (l->type == MSG_EVENT && (l->text[0] == '+' || l->text[0] == '-') && l->text[1] == ' '
            && t - l->time < 600000 && t >= l->time && strlen(l->text) + strlen(nick) + 4 < 200)
        {
            snprintf(tmp, sizeof(tmp), "%s %c %s", l->text, sign, nick);
            int64_t first = l->time;
            app.msg_bytes -= sizeof(Msg) + l->size;
            free(l);
            b->nmsgs--;
            buffer_add(b, MSG_EVENT, 0, first, "", "", tmp);
            return;
        }
    }
    snprintf(tmp, sizeof(tmp), "%c %s", sign, nick);
    event_text(b, t, tmp);
}

static void deliver(Server *s, const char *cmd, const char *tags, const char *nick, const char *target,
                    char *text, int64_t t, const char *id, bool history)
{
    bool notice = str_ieq(cmd, "NOTICE"), own = server_is_me(s, nick);
    MsgType type = notice ? MSG_NOTICE : MSG_CHAT;

    while (*target && strchr(s->statusmsg, *target) && server_is_channel(s, target + 1))
        target++;
    bool chan = server_is_channel(s, target);

    if (text[0] == 1)                   // CTCP
    {
        char *p = text + 1;
        p[strcspn(p, "\x01")] = 0;
        if (str_ieqn(p, "ACTION", 6) && (p[6] == ' ' || !p[6]))
        {
            text = p + 6 + (p[6] == ' ');
            type = MSG_ACTION;
        }
        else
        {
            if (!notice && !history && !own && str_ieq(p, "VERSION"))
                server_send(s, "NOTICE %s :\x01VERSION " APP_NAME " " APP_VERSION " (" DEVICE ")\x01", nick);
            else if (!notice && !history && !own && !chan && str_ieqn(p, "DCC ", 4))
                dcc_offer(s, nick, p + 4, t);
            else if (notice && !own)
                note(s, MSG_INFO, "CTCP reply from %s: %s", nick, p);
            return;
        }
    }

    Buffer *b;
    if (chan)
    {
        b = buffer_find(s, target);
        if (!b)
            b = buffer_new(s, BUF_CHANNEL, target);
    }
    else
    {
        const char *peer = own ? target : nick;
        b = buffer_find(s, peer);
        // Service and server notices would litter the sidebar
        if (!b && (notice || !*peer || strchr(peer, '.')))
            b = s->buf;
        else if (!b)
        {
            b = buffer_new(s, BUF_QUERY, peer);
            b->hist_end = !(s->caps & CAP_HISTORY);
        }
    }

    int flags = (own ? MF_OWN : 0) | (history ? MF_HISTORY : 0);
    if (!own && b != s->buf && is_highlight(s, text))
        flags |= MF_HIGHLIGHT;

    char ref[72], line[4096];
    const char *body = text;
    if (ircmsg_tag(tags, "+draft/reply", ref, sizeof(ref)) || ircmsg_tag(tags, "+reply", ref, sizeof(ref)))
        for (int i = b->nmsgs - 1; i >= 0; i--)
            if (*ref && is(b->msgs[i]->id, ref))
            {
                const char *who = b->msgs[i]->nick;
                if (!str_ieqn(text, who, strlen(who)))
                {
                    snprintf(line, sizeof(line), "\x03" "14\xE2\x86\xB3%s\x03 %s", who, text);
                    body = line;
                }
                break;
            }

    Msg *m = buffer_add(b, type, flags, t, id, nick, body);
    if (history && m)
        b->hist_new++;
    if (history || !m)
        return;
    typing_set(b, nick, false);
    if (own)
    {
        // Sent from here or another client: everything before has been seen
        if (t > b->read_marker)
            b->read_marker = t;
        b->unread = 0;
        b->highlight = false;
        return;
    }
    if (b == s->buf)
        return;
    bool ping = (flags & MF_HIGHLIGHT) || (b->type == BUF_QUERY && !notice);
    if (b == app.active && app.visible)
        app.read_due = plat_ticks_ms() + 1500;
    else
    {
        if (b == app.active && !b->divider && !b->unread)
            b->divider = b->read_marker ? b->read_marker : t - 1;
        b->unread++;
        b->highlight |= ping;
    }
    if (ping && (b != app.active || !app.visible || app.conf.notify_open))
        plat_notify();
}

static void on_message(Server *s, IrcMsg *m)
{
    char id[72], ref[32];
    Batch *bt = NULL;
    if (m->nparams < 2)
        return;
    if (ircmsg_tag(m->tags, "batch", ref, sizeof(ref)))
        bt = batch_find(s, ref);
    bool history = bt && bt->own_history;
    int64_t t = msg_time(s, m, history);
    ircmsg_tag(m->tags, "msgid", id, sizeof(id));
    char *text = m->params[1];
    if (chanlist_nudge_reply(s, m->nick, m->params[0], text))
        return;

    if (bt && strstr(bt->type, "multiline"))
    {
        size_t a = bt->text ? strlen(bt->text) : 0, n = strlen(text);
        if (a + n > 3500)
            return;
        bool concat = ircmsg_tag(m->tags, "draft/multiline-concat", ref, sizeof(ref))
                   || ircmsg_tag(m->tags, "multiline-concat", ref, sizeof(ref));
        bt->text = realloc(bt->text, a + n + 2);
        if (a && !concat)
            bt->text[a++] = '\n';
        memcpy(bt->text + a, text, n + 1);
        if (!bt->nick[0])
            str_copy(bt->nick, sizeof(bt->nick), m->nick);
        str_copy(bt->cmd, sizeof(bt->cmd), m->cmd);
        if (!bt->time)
            bt->time = t;
        return;
    }
    if (history)
    {
        Buffer *b = buffer_find(s, bt->target);
        if (b)
            b->hist_count++;
    }
    deliver(s, m->cmd, m->tags, m->nick, m->params[0], text, t, id, history);
}

static void on_batch(Server *s, IrcMsg *m)
{
    const char *p = ircmsg_param(m, 0);
    if (*p == '+')
    {
        Batch *b = calloc(1, sizeof(*b));
        char ref[32];
        str_copy(b->ref, sizeof(b->ref), p + 1);
        str_copy(b->type, sizeof(b->type), ircmsg_param(m, 1));
        str_copy(b->target, sizeof(b->target), ircmsg_param(m, 2));
        ircmsg_tag(m->tags, "msgid", b->id, sizeof(b->id));
        char ts[40];
        if (ircmsg_tag(m->tags, "time", ts, sizeof(ts)))
            b->time = iso_to_ms(ts);
        b->own_history = is(b->type, "chathistory");
        if (ircmsg_tag(m->tags, "batch", ref, sizeof(ref)))
        {
            Batch *outer = batch_find(s, ref);
            b->own_history |= outer && outer->own_history;
        }
        str_copy(b->nick, sizeof(b->nick), strstr(b->type, "multiline") ? m->nick : "");
        b->next = s->batches;
        s->batches = b;
    }
    else if (*p == '-')
        for (Batch **pp = &s->batches; *pp; pp = &(*pp)->next)
            if (is((*pp)->ref, p + 1))
            {
                Batch *b = *pp;
                *pp = b->next;
                if (is(b->type, "chathistory"))
                {
                    Buffer *buf = buffer_find(s, b->target);
                    if (buf && buf->hist_req)
                        history_done(buf);
                }
                else if (strstr(b->type, "multiline") && b->text)
                {
                    Buffer *buf = b->own_history ? buffer_find(s, b->target) : NULL;
                    if (buf)
                        buf->hist_count++;
                    deliver(s, b->cmd, NULL, b->nick, b->target, b->text,
                            b->time ? b->time : app_utc_ms(), b->id, b->own_history);
                }
                free(b->text);
                free(b);
                return;
            }
}

static void on_tagmsg(Server *s, IrcMsg *m)
{
    char v[64], ref[72];
    const char *target = ircmsg_param(m, 0);
    if (server_is_me(s, m->nick))
        return;
    Buffer *b = buffer_find(s, server_is_channel(s, target) ? target : m->nick);
    if (!b)
        return;
    if (ircmsg_tag(m->tags, "+typing", v, sizeof(v)) || ircmsg_tag(m->tags, "+draft/typing", v, sizeof(v)))
        typing_set(b, m->nick, is(v, "active"));
    if ((ircmsg_tag(m->tags, "+draft/react", v, sizeof(v)) || ircmsg_tag(m->tags, "+react", v, sizeof(v)))
        && (ircmsg_tag(m->tags, "+draft/reply", ref, sizeof(ref)) || ircmsg_tag(m->tags, "+reply", ref, sizeof(ref))))
        for (int i = b->nmsgs - 1; i >= 0; i--)
            if (*ref && is(b->msgs[i]->id, ref))
            {
                Msg *msg = b->msgs[i];
                char e[80], all[160];
                emoji_to_text(e, sizeof(e), v);
                snprintf(all, sizeof(all), "%s%s%s", msg->reacts ? msg->reacts : "", msg->reacts ? " " : "", e);
                str_set(&msg->reacts, all);
                msg->lines_key = 0;
                app.revision++;
                break;
            }
}

static void on_redact(Server *s, IrcMsg *m)
{
    const char *target = ircmsg_param(m, 0), *id = ircmsg_param(m, 1);
    Buffer *b = buffer_find(s, server_is_me(s, target) ? m->nick : target);
    for (int i = b && *id ? b->nmsgs - 1 : -1; i >= 0; i--)
        if (is(b->msgs[i]->id, id))
        {
            b->msgs[i]->flags |= MF_REDACTED;
            b->msgs[i]->lines_key = 0;
            app.revision++;
            return;
        }
}

// ---------------------------------------------------------------- members

static void member_add(Buffer *b, const char *nick, char prefix, bool check)
{
    Member *m = check ? buffer_member(b, nick) : NULL;
    if (m)
    {
        m->prefix = prefix ? prefix : m->prefix;
        return;
    }
    if (b->nmembers == b->members_cap)
    {
        if (b->nmembers >= 4000)
            return;
        int cap = b->members_cap ? b->members_cap * 2 : 16;
        Member **n = realloc(b->members, cap * sizeof(*n));
        if (!n)
            return;
        b->members = n;
        b->members_cap = cap;
    }
    size_t len = strlen(nick) + 1;
    m = malloc(sizeof(Member) + len);
    if (!m)
        return;
    m->prefix = prefix;
    m->away = false;
    memcpy(m->nick, nick, len);
    b->members[b->nmembers++] = m;
}

static void member_del(Buffer *b, const char *nick)
{
    for (int i = 0; i < b->nmembers; i++)
        if (server_name_eq(b->srv, b->members[i]->nick, nick))
        {
            free(b->members[i]);
            memmove(b->members + i, b->members + i + 1, sizeof(Member *) * (--b->nmembers - i));
            return;
        }
}

static Server *sort_srv;

static int member_rank(char prefix)
{
    const char *p = prefix ? strchr(sort_srv->prefix_chars, prefix) : NULL;
    return p ? p - sort_srv->prefix_chars : 99;
}

static int member_cmp(const void *a, const void *b)
{
    const Member *x = *(Member *const *)a, *y = *(Member *const *)b;
    int d = member_rank(x->prefix) - member_rank(y->prefix);
    return d ? d : str_icmp(x->nick, y->nick);
}

static void members_sort(Buffer *b)
{
    sort_srv = b->srv;
    if (b->nmembers)
        qsort(b->members, b->nmembers, sizeof(*b->members), member_cmp);
}

static void on_names(Server *s, IrcMsg *m)
{
    Buffer *b = buffer_find(s, ircmsg_param(m, 2));
    if (!b || m->nparams < 4)
        return;
    if (!b->names_fresh)
    {
        for (int i = 0; i < b->nmembers; i++)
            free(b->members[i]);
        b->nmembers = 0;
        b->names_fresh = true;
    }
    for (char *p = strtok(m->params[3], " "); p; p = strtok(NULL, " "))
    {
        char prefix = strchr(s->prefix_chars, *p) ? *p : 0;
        while (*p && strchr(s->prefix_chars, *p))
            p++;
        p[strcspn(p, "!")] = 0;
        member_add(b, p, prefix, false);
    }
}

// ---------------------------------------------------------------- bouncer

static void on_bouncer(Server *s, IrcMsg *m)
{
    if (!str_ieq(ircmsg_param(m, 0), "NETWORK") || m->nparams < 3)
        return;
    const char *id = m->params[1], *attrs = m->params[2];
    Server *c = app.servers;
    while (c && !(c->parent == s && is(c->netid, id)))
        c = c->next;
    if (is(attrs, "*"))
    {
        if (c)
            c->removed = true;          // reaped in app_tick
        return;
    }
    bool fresh = !c;
    if (!c)
        c = server_new(s->conf, s, id);
    char v[160], old[24] = "";
    if (ircmsg_tag(attrs, "name", v, sizeof(v)) && *v)
    {
        str_set(&c->name, v);
        str_set(&c->buf->name, v);
    }
    else if (fresh && ircmsg_tag(attrs, "host", v, sizeof(v)) && *v)
    {
        str_set(&c->name, v);
        str_set(&c->buf->name, v);
    }
    if (ircmsg_tag(attrs, "nickname", v, sizeof(v)) && *v && c->state == SRV_OFFLINE)
        str_copy(c->nick, sizeof(c->nick), v);
    if (ircmsg_tag(attrs, "error", v, sizeof(v)))
        str_set(&c->upstream_error, *v ? v : NULL);
    if (ircmsg_tag(attrs, "state", v, sizeof(v)))
    {
        if (c->upstream)
            str_copy(old, sizeof(old), c->upstream);
        str_set(&c->upstream, v);
        if (!is(old, v))
        {
            if (is(v, "connected"))
                str_set(&c->upstream_error, NULL);
            note(c, is(v, "disconnected") ? MSG_ERROR : MSG_INFO, "%s is %s on the bouncer%s%s", c->name, v,
                 c->upstream_error ? ": " : "", c->upstream_error ? c->upstream_error : "");
        }
    }
    if (fresh)
        server_connect(c);
    app.revision++;
}

// ---------------------------------------------------------------- numerics & co

static void on_isupport(Server *s, IrcMsg *m)
{
    for (int i = 1; i < m->nparams - 1; i++)
    {
        char *k = m->params[i], *v = strchr(k, '=');
        if (v)
            *v++ = 0;
        else
            v = k + strlen(k);
        if (is(k, "CHANTYPES"))
            str_copy(s->chantypes, sizeof(s->chantypes), v);
        else if (is(k, "STATUSMSG"))
            str_copy(s->statusmsg, sizeof(s->statusmsg), v);
        else if (is(k, "ELIST"))
            str_copy(s->elist, sizeof(s->elist), v);
        else if (is(k, "CASEMAPPING"))
            s->casemap_ascii = is(v, "ascii") || is(v, "rfc7613");
        else if (is(k, "soju.im/FILEHOST") || is(k, "draft/FILEHOST"))
            share_offer(s, v);
        else if (is(k, "CHATHISTORY") || is(k, "draft/CHATHISTORY"))
            s->hist_limit = atoi(v);
        else if (is(k, "PREFIX") && *v == '(')
        {
            char *e = strchr(v, ')');
            if (e)
            {
                *e = 0;
                str_copy(s->prefix_modes, sizeof(s->prefix_modes), v + 1);
                str_copy(s->prefix_chars, sizeof(s->prefix_chars), e + 1);
            }
        }
        else if (is(k, "NETWORK") && !s->parent && !(s->caps & CAP_BOUNCER) && *v)
        {
            // Keep the configured name: it is what the user recognises
        }
    }
}

static void after_motd(Server *s)
{
    if (s->ready)
        return;
    s->ready = true;
    s->retries = 0;
    ServerConf *c = s->conf;
    bool root_bouncer = (s->caps & CAP_BOUNCER) && !s->parent;
    if (root_bouncer && !(s->caps & CAP_BOUNCER_NOTIFY))
        server_send(s, "BOUNCER LISTNETWORKS");
    if (!(s->caps & CAP_BOUNCER))
    {
        char list[400];
        if (c->channels && *c->channels)
        {
            str_copy(list, sizeof(list), c->channels);
            for (char *p = strtok(list, ", "); p; p = strtok(NULL, ", "))
                server_send(s, "JOIN %s", p);
        }
        // Channels we were in before the connection dropped
        for (Buffer *b = sidebar_next(NULL); b; b = sidebar_next(b))
            if (b->srv == s && b->type == BUF_CHANNEL && !b->joined
                && !(c->channels && mentions(c->channels, b->name, strlen(b->name))))
                server_send(s, "JOIN %s", b->name);
        if (c->on_connect)
        {
            char *cmds = kf_strdup(c->on_connect);
            for (char *p = cmds, *e; p; p = e)
            {
                if ((e = strchr(p, '\n')))
                    *e++ = 0;
                app_input(s->buf, p);
            }
            free(cmds);
        }
    }
    if ((s->caps & CAP_HISTORY) && !root_bouncer)
    {
        // Which conversations moved recently? Cheaper than fetching them all.
        char a[32], b[32];
        int64_t now = app_utc_ms();
        ms_to_iso(now + 86400000, a);
        ms_to_iso(now - 14LL * 86400000, b);
        server_send(s, "CHATHISTORY TARGETS timestamp=%s timestamp=%s 50", a, b);
    }
    for (Buffer *b = sidebar_next(NULL); b; b = sidebar_next(b))
        if (b->srv == s && b->type == BUF_QUERY && (s->caps & CAP_HISTORY) && b->hist_loaded)
            b->hist_want = true;
    if ((s->caps & CAP_ZNC_PLAYBACK) && !(s->caps & CAP_HISTORY))
    {
        int64_t last = 0;
        for (Buffer *b = sidebar_next(NULL); b; b = sidebar_next(b))
            if (b->srv == s && b->latest > last)
                last = b->latest;
        server_send(s, "PRIVMSG *playback :play * %d.%03d", (int)(last / 1000), (int)(last % 1000));
    }
}

static void join_params(IrcMsg *m, int from, char *out, size_t size)
{
    size_t o = 0;
    out[0] = 0;
    for (int i = from; i < m->nparams && o + 1 < size; i++)
        o += snprintf(out + o, size - o, "%s%s", i > from ? " " : "", m->params[i]);
}

static void on_numeric(Server *s, IrcMsg *m, int n)
{
    char text[600];
    Buffer *b;
    switch (n)
    {
        case 1:
            str_copy(s->nick, sizeof(s->nick), ircmsg_param(m, 0));
            s->state = SRV_ONLINE;
            app.revision++;
            break;
        case 5:
            on_isupport(s, m);
            return;
        case 376: case 422:
            after_motd(s);
            if (n == 422)
                return;
            break;
        case 221:
            note(s, MSG_INFO, "Your modes: %s", ircmsg_param(m, 1));
            return;
        case 305: case 306:
            s->away = n == 306;
            break;
        case 324: case 329: case 333: case 315: case 352: case 354: case 2: case 3: case 4:
            return;
        case 263:
            // Older servers leave the command out
            if ((strcmp(ircmsg_param(m, 1), "LIST") && (m->nparams != 2 || !s->list_out))
                || !chanlist_numeric(s, n, "", "", ircmsg_param(m, m->nparams - 1)))
                break;
            return;
        case 321: case 322: case 323:
            if (chanlist_numeric(s, n, ircmsg_param(m, 1), ircmsg_param(m, 2), ircmsg_param(m, 3)))
                return;
            break;
        case 332: case 331:
            if ((b = buffer_find(s, ircmsg_param(m, 1))))
            {
                str_set(&b->topic, n == 332 ? ircmsg_param(m, 2) : NULL);
                app.revision++;
            }
            return;
        case 353:
            on_names(s, m);
            return;
        case 366:
            if ((b = buffer_find(s, ircmsg_param(m, 1))))
            {
                b->names_loaded = true;
                b->names_fresh = b->names_req = false;
                members_sort(b);
                app.revision++;
            }
            return;
        case 433: case 437:
            if (s->state != SRV_ONLINE)
            {
                size_t l = strlen(s->nick);
                if (l < sizeof(s->nick) - 1 && l < 24)
                    strcat(s->nick, "_");
                server_send(s, "NICK %s", s->nick);
                return;
            }
            break;
        case 900:
            return;
        case 903: case 907:
            s->sasl_ok = true;
            cap_finish(s);
            return;
        case 902: case 904: case 905: case 906: case 908:
            join_params(m, 1, text, sizeof(text));
            note(s, MSG_ERROR, "Login failed: %s", text);
            if (s->state != SRV_ONLINE)
            {
                s->want = false;        // retrying a bad password gets people banned
                went_offline(s, "check the username and password");
            }
            return;
        case 403: case 471: case 473: case 474: case 475: case 477:
            s->pending_join[0] = 0;
            break;
    }
    join_params(m, 1, text, sizeof(text));
    if (!text[0])
        return;
    MsgType type = n >= 400 && n < 600 ? MSG_ERROR : MSG_INFO;
    b = s->buf;
    // Replies to things typed in a channel belong where the user is looking
    if ((type == MSG_ERROR || n == 301 || (n >= 311 && n <= 319) || n == 330 || n == 671 || n == 341
         || n == 338 || n == 276 || n == 307 || n == 378 || n == 379)
        && app.active && app.active->srv == s && s->ready)
        b = app.active;
    buffer_add(b, type, 0, app_utc_ms(), "", "", text);
}

static void on_mode(Server *s, IrcMsg *m, int64_t t)
{
    Buffer *b = buffer_find(s, ircmsg_param(m, 0));
    if (!b)
        return;
    char text[300], rest[200];
    join_params(m, 1, rest, sizeof(rest));
    snprintf(text, sizeof(text), "%s set mode %s", m->nick, rest);
    event_text(b, t, text);
    // Keep the shown prefix roughly right; NAMES has the full truth
    int arg = 2;
    bool add = true, changed = false;
    for (const char *p = ircmsg_param(m, 1); *p; p++)
    {
        const char *pm;
        if (*p == '+' || *p == '-')
            add = *p == '+';
        else if ((pm = strchr(s->prefix_modes, *p)))
        {
            Member *mb = buffer_member(b, ircmsg_param(m, arg++));
            char c = s->prefix_chars[pm - s->prefix_modes];
            if (mb && add)
            {
                const char *cur = mb->prefix ? strchr(s->prefix_chars, mb->prefix) : NULL;
                if (!cur || pm - s->prefix_modes < cur - s->prefix_chars)
                    mb->prefix = c;
            }
            else if (mb && mb->prefix == c)
                mb->prefix = 0;
            changed = true;
        }
        else if (strchr("beIqkfjl", *p) && (add || *p != 'l'))
            arg++;
    }
    if (changed)
        members_sort(b);
}

static void handle(Server *s, char *line)
{
    IrcMsg m;
    char text[600], v[72];
    utf8_sanitize(line);
    if (!ircmsg_parse(&m, line))
        return;
    const char *c = m.cmd, *p0 = ircmsg_param(&m, 0), *p1 = ircmsg_param(&m, 1);
    Buffer *b;

    if (c[0] >= '0' && c[0] <= '9')
    {
        on_numeric(s, &m, atoi(c));
        return;
    }
    if (is(c, "PING")) { server_send(s, "PONG :%s", p0); return; }
    if (is(c, "PRIVMSG") || is(c, "NOTICE")) { on_message(s, &m); return; }
    if (is(c, "BATCH")) { on_batch(s, &m); return; }
    if (is(c, "CAP")) { on_cap(s, &m); return; }
    if (is(c, "AUTHENTICATE")) { on_authenticate(s, p0); return; }
    if (is(c, "TAGMSG")) { on_tagmsg(s, &m); return; }
    if (is(c, "REDACT")) { on_redact(s, &m); return; }
    if (is(c, "BOUNCER")) { on_bouncer(s, &m); return; }

    // Remaining events inside a history batch are only replayed scenery
    if (ircmsg_tag(m.tags, "batch", v, sizeof(v)))
    {
        Batch *bt = batch_find(s, v);
        if (bt && bt->own_history)
            return;
    }
    int64_t t = msg_time(s, &m, false);
    bool me = *m.nick && server_is_me(s, m.nick);

    if (is(c, "PONG"))
        return;
    if (is(c, "CHATHISTORY") && is(p0, "TARGETS"))
    {
        int64_t latest = iso_to_ms(ircmsg_param(&m, 2));
        b = buffer_find(s, p1);
        if (!b && !server_is_channel(s, p1) && app_utc_ms() - latest < 7LL * 86400000 && !closed_has(s, p1, latest))
        {
            b = buffer_new(s, BUF_QUERY, p1);
            if (s->caps & CAP_READ)
                server_send(s, "MARKREAD %s", p1);
        }
        if (b)
        {
            b->latest = latest > b->latest ? latest : b->latest;
            if (b->read_marker || b == app.active)
                check_unread(b);
        }
    }
    else if (is(c, "MARKREAD"))
    {
        if (!(b = buffer_find(s, p0)))
            return;
        int64_t mark = str_ieqn(p1, "timestamp=", 10) ? iso_to_ms(p1 + 10) : 0;
        if (mark < b->read_marker)
            return;
        b->read_marker = mark;
        check_unread(b);
    }
    else if (is(c, "JOIN"))
    {
        b = buffer_find(s, p0);
        if (me)
        {
            if (!b)
                b = buffer_new(s, BUF_CHANNEL, p0);
            b->joined = true;
            b->names_loaded = !(s->caps & CAP_NONAMES);
            if (b->hist_loaded && (s->caps & CAP_HISTORY))
                b->hist_want = true;            // catch up after a reconnect
            else if (b == app.active)
                b->hist_want = (s->caps & CAP_HISTORY) != 0;
            if (server_name_eq(s, s->pending_join, p0))
            {
                s->pending_join[0] = 0;
                buffer_activate(b);
            }
            app.revision++;
        }
        else if (b)
        {
            if (b->names_loaded)
                member_add(b, m.nick, 0, true);
            event_traffic(b, t, '+', m.nick);
        }
    }
    else if (is(c, "PART"))
    {
        if (!(b = buffer_find(s, p0)))
            return;
        if (me)
        {
            b->joined = false;
            buffer_close(b);
            return;
        }
        member_del(b, m.nick);
        event_traffic(b, t, '-', m.nick);
    }
    else if (is(c, "KICK"))
    {
        if (!(b = buffer_find(s, p0)))
            return;
        member_del(b, p1);
        snprintf(text, sizeof(text), "%s was kicked by %s (%s)", p1, m.nick, ircmsg_param(&m, 2));
        buffer_add(b, server_is_me(s, p1) ? MSG_ERROR : MSG_EVENT, 0, t, "", "", text);
        if (server_is_me(s, p1))
            b->joined = false;
    }
    else if (is(c, "QUIT"))
    {
        for (b = sidebar_next(NULL); b; b = sidebar_next(b))
            if (b->srv == s && ((b->type == BUF_CHANNEL && buffer_member(b, m.nick))
                                || (b->type == BUF_QUERY && server_name_eq(s, b->name, m.nick))))
            {
                member_del(b, m.nick);
                event_traffic(b, t, '-', m.nick);
            }
    }
    else if (is(c, "NICK"))
    {
        if (me)
        {
            str_copy(s->nick, sizeof(s->nick), p0);
            app.revision++;
        }
        snprintf(text, sizeof(text), "%s is now known as %s", m.nick, p0);
        for (b = sidebar_next(NULL); b; b = sidebar_next(b))
        {
            if (b->srv != s)
                continue;
            Member *mb = b->type == BUF_CHANNEL ? buffer_member(b, m.nick) : NULL;
            bool q = b->type == BUF_QUERY && server_name_eq(s, b->name, m.nick);
            if (mb)
            {
                char prefix = mb->prefix;
                member_del(b, m.nick);
                member_add(b, p0, prefix, true);
                members_sort(b);
            }
            if (q && !buffer_find(s, p0))
                str_set(&b->name, p0);
            if (mb || q)
                event_text(b, t, text);
        }
    }
    else if (is(c, "TOPIC"))
    {
        if (!(b = buffer_find(s, p0)))
            return;
        str_set(&b->topic, *p1 ? p1 : NULL);
        snprintf(text, sizeof(text), "%s changed the topic: %s", m.nick, p1);
        event_text(b, t, text);
    }
    else if (is(c, "MODE"))
        on_mode(s, &m, t);
    else if (is(c, "AWAY"))
    {
        for (b = sidebar_next(NULL); b; b = sidebar_next(b))
            if (b->srv == s && b->type == BUF_CHANNEL)
            {
                Member *mb = buffer_member(b, m.nick);
                if (mb)
                    mb->away = m.nparams > 0 && *p0;
            }
        if (me)
            s->away = m.nparams > 0 && *p0;
        app.revision++;
    }
    else if (is(c, "INVITE"))
    {
        if (server_is_me(s, p0))
        {
            note(s, MSG_INFO, "%s invites you to %s (/join %s)", m.nick, p1, p1);
            plat_notify();
        }
    }
    else if (is(c, "ERROR"))
        note(s, MSG_ERROR, "%s", p0);
    else if (is(c, "FAIL") || is(c, "WARN") || is(c, "NOTE"))
    {
        if (is(p0, "CHATHISTORY"))
        {
            for (b = sidebar_next(NULL); b; b = sidebar_next(b))
                if (b->srv == s && b->hist_req)
                {
                    b->hist_req = HIST_NONE;
                    b->hist_loaded = b->hist_end = true;
                    b->unread_hint = false;
                    app.revision++;
                }
            return;
        }
        join_params(&m, 0, text, sizeof(text));
        buffer_add(app.active && app.active->srv == s ? app.active : s->buf,
                   is(c, "FAIL") ? MSG_ERROR : MSG_INFO, 0, t, "", "", text);
    }
    else if (is(c, "ACCOUNT") || is(c, "CHGHOST") || is(c, "SETNAME") || is(c, "REGISTER"))
        return;
    else
    {
        join_params(&m, 0, text, sizeof(text));
        note(s, MSG_INFO, "%s %s", c, text);
    }
}

// ---------------------------------------------------------------- main loop

static void server_read(Server *s)
{
    char buf[1024];
    int budget = 16, n;                 // keep the UI alive during floods
    while (budget-- && s->conn && (n = net_read(s->conn, buf, sizeof(buf))) > 0)
    {
        s->last_rx = app.link_heard = plat_ticks_ms();
        app.link_suspect = false;
        s->ping_out = false;
        for (int i = 0; i < n && s->conn; i++)
        {
            char c = buf[i];
            if (c == '\n')
            {
                if (s->rx_len && s->rx[s->rx_len - 1] == '\r')
                    s->rx_len--;
                s->rx[s->rx_len] = 0;
                if (s->rx_len && !s->rx_skip)
                    handle(s, s->rx);
                s->rx_len = 0;
                s->rx_skip = false;
            }
            else if (c && s->rx_len < RX_LINE - 1)
                s->rx[s->rx_len++] = c;
            else if (c)
                s->rx_skip = true;
        }
    }
}

static void server_tick(Server *s, uint32_t now, bool *busy)
{
    if (s->state == SRV_OFFLINE)
    {
        if (s->want && app.link_up && !*busy && (int32_t)(now - s->retry_at) >= 0
            && (!s->parent || s->parent->state == SRV_ONLINE))
        {
            start_connection(s);
            *busy = true;
        }
        return;
    }
    const char *detail = "";
    NetState st = net_state(s->conn, &detail);
    if (s->state == SRV_CONNECTING)
    {
        if (st == NET_UP)
            begin_registration(s);
        else if (st == NET_CLOSED)
        {
            if (strstr(detail, "timed out"))
                app.link_suspect = true;
            went_offline(s, detail);
            return;
        }
        else
        {
            *busy = true;               // handshakes one after another
            return;
        }
    }
    server_read(s);
    if (!s->conn)
        return;
    if (s->state != SRV_ONLINE)
        *busy = true;
    if (net_state(s->conn, &detail) == NET_CLOSED)
    {
        server_read(s);
        if (s->conn)
            went_offline(s, detail);
        return;
    }
    if (!s->ping_out && now - s->last_rx > PING_IDLE)
    {
        server_send(s, "PING :kf");
        s->ping_out = true;
        s->ping_sent = now;
    }
    else if (s->ping_out && now - s->ping_sent > PING_WAIT)
    {
        app.link_suspect = true;
        went_offline(s, "no answer from the server");
        return;
    }
    if (s->state != SRV_ONLINE || !(s->caps & CAP_HISTORY))
        return;

    // One history request at a time, the visible buffer first
    Buffer *next = NULL;
    for (Buffer *b = sidebar_next(NULL); b; b = sidebar_next(b))
    {
        if (b->srv != s || b->type < BUF_CHANNEL)
            continue;
        if (b->hist_req)
        {
            if (now - b->hist_ticks > 20000)
                b->hist_req = HIST_NONE;
            else
                return;
        }
        if (b->hist_want && (b->joined || b->type == BUF_QUERY) && (!next || b == app.active))
            next = b;
    }
    if (next)
        request_history(next, next->hist_loaded ? HIST_CATCHUP : HIST_LATEST);
}

void app_init(void)
{
    config_init(&app.conf);
    app.visible = true;
    app.home = buffer_new(NULL, BUF_HOME, APP_NAME);
    app.active = app.home;
}

void app_load_servers(void)
{
    if (!app.conf.tz_auto)
    {
        app.tz_offset_min = app.conf.tz_minutes;
        app.tz_known = true;
    }
    for (ServerConf *c = app.conf.servers; c; c = c->next)
    {
        bool have = false;
        for (Server *s = app.servers; s; s = s->next)
            have |= s->conf == c;
        if (have)
            continue;
        if (!c->host || !*c->host)
        {
            app_log(MSG_ERROR, "[servers.%s] has no server address", c->name);
            continue;
        }
        Server *s = server_new(c, NULL, NULL);
        if (c->autoconnect)
            server_connect(s);
    }
}

void app_set_link(bool up)
{
    if (app.link_up == up)
        return;
    app.link_up = up;
    app.link_suspect = false;
    app.link_heard = plat_ticks_ms();
    for (Server *s = app.servers; s; s = s->next)
    {
        if (!up && s->state != SRV_OFFLINE)
            went_offline(s, "Wi-Fi connection lost");
        if (up)
        {
            s->retry_at = plat_ticks_ms();
            s->retries = 0;
        }
    }
    app.revision++;
}

void buffer_mark_read(Buffer *b)
{
    int64_t last = 0;
    if (b->unread || b->highlight || b->unread_hint)
    {
        b->unread = 0;
        b->highlight = b->unread_hint = b->hist_want = false;
        app.revision++;
    }
    if (b->type < BUF_CHANNEL)
        return;
    for (int i = b->nmsgs - 1; i >= 0 && !last; i--)
        if (b->msgs[i]->type <= MSG_NOTICE)
            last = b->msgs[i]->time;
    if (b->latest > last)               // known to the bouncer, not loaded here
        last = b->latest;
    if (last <= b->read_marker)
        return;
    b->read_marker = last;
    if ((b->srv->caps & CAP_READ) && b->srv->state == SRV_ONLINE)
    {
        char ts[32];
        ms_to_iso(last, ts);
        server_send(b->srv, "MARKREAD %s timestamp=%s", b->name, ts);
    }
}

void app_tick(void)
{
    uint32_t now = plat_ticks_ms();
    bool busy = false;
    for (Server *s = app.servers; s; s = s->next)
        busy |= s->state == SRV_CONNECTING;
    for (Server *s = app.servers; s; s = s->next)
        server_tick(s, now, &busy);
    for (Server *s = app.servers, *n; s; s = n)
    {
        n = s->next;
        if (s->removed)
        {
            server_remove(s);
            break;
        }
    }

    chanlist_tick();
    update_tick();
    dcc_tick();
    Buffer *b = app.active;
    if (!b)
        return;
    for (int i = 0; i < 3; i++)
        if (b->typing[i][0] && (int32_t)(now - b->typing_until[i]) > 0)
        {
            b->typing[i][0] = 0;
            app.revision++;
        }
    if (b->type >= BUF_CHANNEL && b->srv->state == SRV_ONLINE && (b->srv->caps & CAP_NONAMES)
        && b->type == BUF_CHANNEL && b->joined && !b->names_loaded && !b->names_req && !b->hist_req
        && b->hist_loaded)
    {
        b->names_req = true;            // only for channels that get looked at
        server_send(b->srv, "NAMES %s", b->name);
    }
    if (app.visible && b->scroll == 0 && (int32_t)(now - app.read_due) >= 0
        && !b->hist_want && !b->hist_req)
    {
        buffer_mark_read(b);
        app.read_due = now + 1500;
    }
}
