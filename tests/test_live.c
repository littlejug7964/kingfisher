// SPDX-License-Identifier: MIT
// Drives the real client core against a live soju (127.0.0.1:6668, user
// robin/bouncerpass, networks "ergochat" and "secondnet") in front of an ergo
// server on 127.0.0.1:6667.
#include "../source/core/core.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <signal.h>
extern int net_trace, notify_count, test_tz_min;
static int fails;
static void pump(int ms);
#define STEP(name, cond) do { bool ok_ = false; \
    for (int i_ = 0; i_ < 300 && !(ok_ = (cond)); i_++) pump(20); \
    printf("%s %s\n", ok_ ? "ok  " : "FAIL", name); fails += !ok_; } while (0)

typedef struct { Conn *c; char log[65536]; } Raw;
static Raw alice, phone;

static void raw_pump(Raw *r)
{
    char b[1024];
    int n;
    if (!r->c)
        return;
    while ((n = net_read(r->c, b, sizeof(b) - 1)) > 0)
    {
        b[n] = 0;
        if (strstr(b, "PING "))
            net_write(r->c, "PONG x\r\n", 8);
        if (strlen(r->log) + n < sizeof(r->log))
            strcat(r->log, b);
    }
}
static void raw(Raw *r, const char *l)
{
    char b[600];
    net_write(r->c, b, snprintf(b, sizeof(b), "%s\r\n", l));
}
static void pump(int ms)
{
    uint32_t end = plat_ticks_ms() + ms;
    while ((int32_t)(end - plat_ticks_ms()) > 0)
    {
        app_tick();
        raw_pump(&alice);
        raw_pump(&phone);
        usleep(2000);
    }
}
static bool history_busy(const Server *s)
{
    for (Buffer *b = sidebar_next(NULL); b; b = sidebar_next(b))
        if (b->srv == s && (b->hist_req || (b == app.active && b->hist_want)))
            return true;
    return false;
}
static Server *srv(const char *name)
{
    for (Server *s = app.servers; s; s = s->next)
        if (!strcmp(s->name, name))
            return s;
    return NULL;
}
static Buffer *buf(const char *net, const char *name) { Server *s = srv(net); return s ? buffer_find(s, name) : NULL; }
static bool has(Buffer *b, const char *text)
{
    for (int i = 0; b && i < b->nmsgs; i++)
        if (strstr(b->msgs[i]->text, text))
            return true;
    return false;
}
static int count(Buffer *b, const char *text)
{
    int n = 0;
    for (int i = 0; b && i < b->nmsgs; i++)
        n += strstr(b->msgs[i]->text, text) != NULL;
    return n;
}
static bool sorted(Buffer *b)
{
    for (int i = 1; i < b->nmsgs; i++)
        if (b->msgs[i]->time < b->msgs[i - 1]->time)
            return false;
    return true;
}
static void dump(void)
{
    for (Buffer *b = sidebar_next(NULL); b; b = sidebar_next(b))
    {
        printf("== %s/%s joined=%d unread=%d hl=%d hint=%d loaded=%d members=%d\n", b->srv ? b->srv->name : "-",
               b->name, b->joined, b->unread, b->highlight, b->unread_hint, b->hist_loaded, b->nmembers);
        for (int i = b->nmsgs > 6 ? b->nmsgs - 6 : 0; i < b->nmsgs; i++)
        {
            char t[8];
            ms_to_hm(b->msgs[i]->time, t);
            printf("   %s [%d] <%s> %s\n", t, b->msgs[i]->type, b->msgs[i]->nick, b->msgs[i]->text);
        }
    }
}

int main(int argc, char **argv)
{
    net_trace = argc > 1 && strchr(argv[1], 't');
    test_tz_min = 13 * 60;              // a console whose clock shows Auckland time
    char tag[16], line[300];
    snprintf(tag, sizeof(tag), "r%u", plat_ticks_ms() % 100000);

    signal(SIGPIPE, SIG_IGN);
    app_init();
    char conf[] = "[servers.soju]\nserver = \"127.0.0.1\"\nport = 6668\nuse_tls = false\nnickname = \"robin\"\n"
                  "username = \"robin\"\npassword = \"bouncerpass\"\n"
                  "[servers.badpass]\nserver = \"127.0.0.1\"\nport = 6668\nuse_tls = false\nnickname = \"robin\"\n"
                  "username = \"robin\"\npassword = \"wrong\"\n"
                  "[servers.direct]\nserver = \"127.0.0.1\"\nport = 6667\nuse_tls = false\nnickname = \"dsdirect\"\n"
                  "channels = [\"#plain\"]\non_connect = [\"/away testing\"]\n";
    config_parse(&app.conf, conf);
    app_load_servers();
    app_set_link(true);

    alice.c = net_open("127.0.0.1", 6667, false, CERT_ASK, REACH_ALL);
    raw(&alice, "CAP REQ :message-tags echo-message server-time batch draft/multiline");
    raw(&alice, "NICK alice");
    raw(&alice, "USER a 0 * :Alice");
    raw(&alice, "CAP END");

    STEP("SASL login to the bouncer", srv("soju") && srv("soju")->state == SRV_ONLINE);
    STEP("networks discovered", srv("ergochat") && srv("secondnet"));
    STEP("each network online on its own connection", srv("ergochat")->state == SRV_ONLINE && srv("secondnet")->state == SRV_ONLINE);
    STEP("history, read markers and lazy names negotiated",
         (srv("ergochat")->caps & (CAP_HISTORY | CAP_READ | CAP_NONAMES | CAP_ECHO)) == (CAP_HISTORY | CAP_READ | CAP_NONAMES | CAP_ECHO));
    STEP("wrong password stops instead of hammering", srv("badpass")->state == SRV_OFFLINE && !srv("badpass")->want && has(srv("badpass")->buf, "Login failed"));

    app_input(srv("ergochat")->buf, "/join #kingfisher");
    STEP("join activates the channel", app.active && !strcmp(app.active->name, "#kingfisher") && app.active->joined);
    app_input(srv("ergochat")->buf, "/join retro");
    STEP("join without # works", buf("ergochat", "#retro") && buf("ergochat", "#retro")->joined);
    raw(&alice, "JOIN #kingfisher,#retro");
    pump(300);
    buffer_activate(buf("ergochat", "#kingfisher"));
    STEP("member list is fetched when looked at", buf("ergochat", "#kingfisher")->names_loaded && buf("ergochat", "#kingfisher")->nmembers >= 2);

    snprintf(line, sizeof(line), "hello from the DS %s", tag);
    app_input(app.active, line);
    STEP("own message shows exactly once (echo)", count(app.active, line) == 1);
    int n0 = notify_count;
    snprintf(line, sizeof(line), "PRIVMSG #retro :robin: look at this %s", tag);
    raw(&alice, line);
    STEP("mention in a background channel is unread + highlighted", buf("ergochat", "#retro")->unread >= 1 && buf("ergochat", "#retro")->highlight);
    STEP("mention notifies", notify_count > n0);
    Buffer *was = app.active;
    buffer_activate(buf("ergochat", "#retro"));
    app.visible = true;
    n0 = notify_count;
    snprintf(line, sizeof(line), "PRIVMSG #retro :robin: quiet %s", tag);
    raw(&alice, line);
    STEP("a mention on screen", has(buf("ergochat", "#retro"), line + 23));
    STEP("it stays silent", notify_count == n0);
    app.conf.notify_open = true;
    snprintf(line, sizeof(line), "PRIVMSG #retro :robin: loud %s", tag);
    raw(&alice, line);
    STEP("a mention on screen notifies if wanted", has(buf("ergochat", "#retro"), line + 23) && notify_count == n0 + 1);
    app.conf.notify_open = false;
    buffer_activate(was);
    STEP("time zone is learned from the server", app.tz_known && app.tz_offset_min == 780);

    snprintf(line, sizeof(line), "PRIVMSG robin :psst %s", tag);
    raw(&alice, line);
    STEP("private message opens a query", has(buf("ergochat", "alice"), tag));
    raw(&alice, "PRIVMSG #kingfisher :\x01" "ACTION waves\x01");
    STEP("/me arrives as action", has(app.active, "waves") && app.active->msgs[app.active->nmsgs - 1]->type == MSG_ACTION);
    raw(&alice, "@+typing=active TAGMSG #kingfisher");
    STEP("typing indicator", !strcmp(app.active->typing[0], "alice"));

    // Another client of the same bouncer account
    phone.c = net_open("127.0.0.1", 6668, false, CERT_ASK, REACH_ALL);
    raw(&phone, "CAP REQ :draft/read-marker");
    raw(&phone, "PASS bouncerpass");
    raw(&phone, "NICK robin");
    raw(&phone, "USER robin/ergochat 0 * :x");
    raw(&phone, "CAP END");
    STEP("second client attached", strstr(phone.log, " 001 "));
    {
        char ts[32];
        ms_to_iso(buf("ergochat", "#retro")->msgs[buf("ergochat", "#retro")->nmsgs - 1]->time, ts);
        snprintf(line, sizeof(line), "MARKREAD #retro timestamp=%s", ts);
        raw(&phone, line);
    }
    STEP("reading on the phone clears unread here", buf("ergochat", "#retro")->unread == 0 && !buf("ergochat", "#retro")->highlight);
    snprintf(line, sizeof(line), "PRIVMSG #kingfisher :typed on the phone %s", tag);
    raw(&phone, line);
    STEP("message from the other client appears as mine", has(app.active, line + 21) && (app.active->msgs[app.active->nmsgs - 1]->flags & MF_OWN));
    pump(1200);                         // soju's read markers have 1 s resolution
    phone.log[0] = 0;
    raw(&alice, "PRIVMSG #kingfisher :please read me");
    STEP("reading here is synced to the phone", strstr(phone.log, "MARKREAD #kingfisher"));

    // Go away, miss messages, come back
    Server *e = srv("ergochat");
    server_disconnect(e, NULL);
    pump(200);
    for (int i = 0; i < 120; i++)
    {
        snprintf(line, sizeof(line), "PRIVMSG #kingfisher :missed %s %03d", tag, i);
        raw(&alice, line);
        pump(50);
    }
    snprintf(line, sizeof(line), "PRIVMSG #retro :robin: while you were out %s", tag);
    raw(&alice, line);
    pump(1500);
    server_connect(e);
    snprintf(line, sizeof(line), "missed %s 119", tag);
    STEP("backlog arrives after reconnect", has(buf("ergochat", "#kingfisher"), line));
    STEP("gap handled: contiguous and ordered", sorted(buf("ergochat", "#kingfisher")) && count(buf("ergochat", "#kingfisher"), line) == 1);
    STEP("missed mention found by the background fetch", buf("ergochat", "#retro")->highlight && has(buf("ergochat", "#retro"), "while you were out"));
    Buffer *k = buf("ergochat", "#kingfisher");
    for (int i = 0; i < 200 && history_busy(k->srv); i++)
        pump(20);                       // one request per network at a time; more are ignored
    int before = k->nmsgs;
    buffer_load_older(k);
    STEP("scrolling back loads older messages", k->nmsgs >= before + 20);
    for (int i = 0; i < 40 && !k->hist_end && k->nmsgs <= 500; i++)
        pump(150), buffer_load_older(k);
    pump(300);
    int dup = 0;
    for (int i = 0; i < 120; i++)
    {
        snprintf(line, sizeof(line), "missed %s %03d", tag, i);
        dup += count(k, line) != 1;
    }
    printf("%s every missed message present exactly once (%d wrong)\n", dup ? "FAIL" : "ok  ", dup);
    fails += dup != 0;
    STEP("start of history is detected", k->hist_end || k->nmsgs > 500);

    raw(&alice, "NICK alicia");
    STEP("nick change follows into query and members", buf("ergochat", "alicia") && buffer_member(k, "alicia"));
    raw(&alice, "PART #kingfisher");
    STEP("part shown", has(k, "- alicia"));

    app_input(e->buf, "/bouncer network create -addr irc+insecure://127.0.0.1:6667 -name thirdnet -nick robin3");
    STEP("network added on the bouncer shows up live", srv("thirdnet") && srv("thirdnet")->state == SRV_ONLINE);
    app_input(e->buf, "/bouncer network delete thirdnet");
    STEP("deleted network disappears", !srv("thirdnet"));
    app_input(e->buf, "/whois alicia");
    STEP("raw commands answer in the active buffer", has(app.active, "alicia"));
    app_input(app.active, "/list");
    pump(13500);                       // a small network is asked twice, with a pause
    STEP("channel list through the bouncer", chanlist.show && !chanlist.busy && chanlist.n >= 2 && !chanlist.error[0]
         && chanlist.srv == srv("ergochat") && chanlist.e[0]->users >= chanlist.e[1]->users);
    app_input(app.active, "/list RETR");
    STEP("channel search", !chanlist.busy && chanlist.n == 1 && !strcmp(chanlist.e[0]->name, "#retro"));
    if (!buf("ergochat", "alicia"))
        app_input(srv("ergochat")->buf, "/query alicia");
    app_input(buf("ergochat", "alicia"), "/close");
    e = srv("ergochat");
    server_disconnect(e, NULL);
    pump(500);
    server_connect(e);
    STEP("online again", e->state == SRV_ONLINE && e->ready);
    pump(3000);
    STEP("a closed private chat stays closed", !buf("ergochat", "alicia"));
    server_disconnect(e, NULL);
    pump(500);
    snprintf(line, sizeof(line), "PRIVMSG robin :one more thing %s", tag);
    raw(&alice, line);
    pump(1200);
    server_connect(e);
    STEP("until something new arrives", buf("ergochat", "alicia") != NULL);
    app_input(srv("soju")->buf, "/list");
    STEP("the bouncer itself has no channels", !chanlist.busy && strstr(chanlist.error, "networks"));
    app_input(k, "/close");
    STEP("/close parts and removes the buffer", !buf("ergochat", "#kingfisher"));

    // Straight to an IRCv3 server, no bouncer
    STEP("direct connection autojoins", buf("direct", "#plain") && buf("direct", "#plain")->joined);
    STEP("on_connect commands run", srv("direct")->away);
    raw(&alice, "JOIN #plain");
    raw(&alice, "BATCH +7 draft/multiline #plain");
    raw(&alice, "@batch=7 PRIVMSG #plain :first line");
    raw(&alice, "@batch=7 PRIVMSG #plain :second line");
    raw(&alice, "BATCH -7");
    STEP("multiline message is one message", has(buf("direct", "#plain"), "first line\nsecond line"));
    Buffer *pl = buf("direct", "#plain");
    const char *mid = pl->nmsgs ? pl->msgs[pl->nmsgs - 1]->id : "";
    STEP("message ids are kept", *mid);
    snprintf(line, sizeof(line), "@+draft/react=\xF0\x9F\x91\x8D;+draft/reply=%s TAGMSG #plain", mid);
    raw(&alice, line);
    STEP("reaction attaches to its message", pl->msgs[pl->nmsgs - 1]->reacts && !strcmp(pl->msgs[pl->nmsgs - 1]->reacts, ":+1:"));
    snprintf(line, sizeof(line), "@+draft/reply=%s PRIVMSG #plain :a reply", mid);
    raw(&alice, line);
    STEP("reply names who is answered", has(pl, "alicia\x03 a reply"));
    {
        char lng[900];
        memset(lng, 'w', 899);
        for (int i = 9; i < 899; i += 10)
            lng[i] = ' ';
        lng[899] = 0;
        int n1 = pl->nmsgs;
        app_input(pl, lng);
        STEP("long input is split, not truncated", pl->nmsgs >= n1 + 3);
    }
    app_input(pl, "/raw PRIVMSG #plain :a\r\nQUIT :injected");
    pump(300);
    STEP("line injection is impossible", srv("direct")->state == SRV_ONLINE);

    if (fails || (argc > 1 && strchr(argv[1], 'd')))
        dump();
    printf("%d failures\n", fails);
    while (app.servers)
        server_remove(app.servers);
    return fails != 0;
}
