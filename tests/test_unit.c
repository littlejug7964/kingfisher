// SPDX-License-Identifier: MIT
#include "../source/core/core.h"
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>
// The only parts of the 3DS code that run here
#include "../source/ctr/gif.c"
#include "../source/ctr/decode.c"
#include "../source/ctr/encode.c"

static int fails, checks;
#define CHECK(x) do { checks++; if (!(x)) { fails++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)
#define EQ(a, b) do { checks++; const char *x_ = (a), *y_ = (b); if (!x_ || strcmp(x_, y_)) { fails++; \
    printf("FAIL %s:%d: \"%s\" != \"%s\"\n", __FILE__, __LINE__, x_ ? x_ : "(null)", y_); } } while (0)

static void test_parse(void)
{
    IrcMsg m;
    char v[64];
    char a[] = "@time=2026-12-25T01:02:03.456Z;msgid=ab\\:c\\sd;+x :nick!u@h.x PRIVMSG  #chan :hello :) world ";
    CHECK(ircmsg_parse(&m, a));
    EQ(m.nick, "nick"); EQ(m.user, "u"); EQ(m.host, "h.x"); EQ(m.cmd, "PRIVMSG");
    CHECK(m.nparams == 2); EQ(m.params[0], "#chan"); EQ(m.params[1], "hello :) world ");
    CHECK(ircmsg_tag(m.tags, "msgid", v, sizeof(v))); EQ(v, "ab;c d");
    CHECK(ircmsg_tag(m.tags, "+x", v, sizeof(v))); EQ(v, "");
    CHECK(!ircmsg_tag(m.tags, "tim", v, sizeof(v)));
    char b[] = ":srv.x 005 me A=1 B :are supported";
    CHECK(ircmsg_parse(&m, b)); CHECK(m.nparams == 4); EQ(m.nick, "srv.x"); EQ(m.params[2], "B");
    char c[] = "PING"; CHECK(ircmsg_parse(&m, c)); CHECK(m.nparams == 0);
    char d[] = ":only"; CHECK(!ircmsg_parse(&m, d));
    char e[] = "@a=b"; CHECK(!ircmsg_parse(&m, e));
    char f[] = "X 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20 21 22";
    CHECK(ircmsg_parse(&m, f)); CHECK(m.nparams == IRC_MAX_PARAMS); EQ(m.params[19], "20 21 22");
}

static void test_util(void)
{
    char o[64], s8[8];
    CHECK(iso_to_ms("2026-12-25T00:05:07.250Z") == 1798157107250LL);
    CHECK(iso_to_ms("1970-01-01T00:00:00Z") == 0);
    CHECK(iso_to_ms("garbage") == 0);
    ms_to_iso(1798157107250LL, o); EQ(o, "2026-12-25T00:05:07.250Z");
    ms_to_date(1798157107250LL, o); EQ(o, "Fri 25 Dec");
    for (int64_t t = 0; t < 4102444800000LL; t += 86400000LL * 37 + 12345678) { ms_to_iso(t, o); if (t) CHECK(iso_to_ms(o) == t); }
    str_copy(s8, sizeof(s8), "abcdef\xC3\xA9"); EQ(s8, "abcdef");
    base64_encode(o, (const uint8_t *)"a\0b", 3); EQ(o, "YQBi");
    base64_encode(o, (const uint8_t *)"abcd", 4); EQ(o, "YWJjZA==");
    emoji_to_text(o, sizeof(o), "ok \xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD \xE2\x9D\xA4\xEF\xB8\x8F!"); EQ(o, "ok :+1: <3!");
    char bad[] = "a\xFF" "b\xC3"; utf8_sanitize(bad); EQ(bad, "a?b?");
    char fffd[] = "\xEF\xBF\xBD" "x"; utf8_sanitize(fffd); EQ(fffd, "\xEF\xBF\xBD" "x");
}

static void test_links(void)
{
    CHECK(link_length("https://a.org/b?c=1 and") == 19);
    CHECK(link_length("HTTP://a.org") == 12);
    CHECK(link_length("https://a.org/b).") == 15);
    CHECK(link_length("https://a.org/b_(c), so") == 19);
    CHECK(link_length("https://a.org>") == 13);
    CHECK(link_length("www.a.org\x02") == 9);
    CHECK(link_length("https://") == 0 && link_length("www...") == 0 && link_length("a.org") == 0 && link_length("") == 0);
    CHECK(channel_length("#nds, #3ds") == 4);
    CHECK(channel_length("##c++!") == 5);
    CHECK(channel_length("#3ds") == 4);
    CHECK(channel_length("#\xC3\xA9t\xC3\xA9 x") == 6);
    CHECK(channel_length("#12") == 0 && channel_length("#") == 0 && channel_length("nds") == 0 && channel_length("") == 0);
    char big[200] = "#";
    memset(big + 1, 'a', 150);
    CHECK(channel_length(big) == 0);
}

static void test_public(void)
{
    static const uint8_t home[][4] = {{0, 0, 0, 0}, {10, 1, 2, 3}, {127, 0, 0, 1}, {100, 64, 0, 1}, {100, 127, 9, 9}, {169, 254, 1, 1},
                                      {172, 16, 0, 1}, {172, 31, 255, 1}, {192, 168, 1, 1}, {224, 0, 0, 1}, {255, 255, 255, 255}};
    static const uint8_t out[][4] = {{1, 1, 1, 1}, {100, 63, 0, 1}, {100, 128, 0, 1}, {172, 15, 0, 1}, {172, 32, 0, 1}, {192, 167, 1, 1}, {223, 1, 1, 1}};
    for (size_t i = 0; i < sizeof(home) / 4; i++) CHECK(!ip_is_public(home[i]));
    for (size_t i = 0; i < sizeof(out) / 4; i++) CHECK(ip_is_public(out[i]));
}

#define PIC(s) link_is_picture(s, strlen(s))
static void test_picture_links(void)
{
    CHECK(PIC("https://a.org/HNI_0001.MPO"));
    CHECK(PIC("https://a.org/b.jpg") && PIC("http://a.org/b.JPEG?w=2#x") && PIC("www.a.org/x/y.png") && PIC("https://a.org/c.gif"));
    CHECK(!PIC("https://a.org/b.html?x=.png") && !PIC("https://a.org/b.html#/x.png") && !PIC("https://a.png") && !PIC("www.a.png"));
    CHECK(!PIC("irc://a.org/b.png") && !PIC("https://a.org/b.webp") && !PIC("https://a.org/") && !PIC(""));
    CHECK(!link_is_picture("https://a.org/b.png", 18));
}

static void parse(Config *c, const char *text)
{
    char *t = strdup(text);             // it is changed on the way
    config_parse(c, t);
    free(t);
}

static void test_previews(void)
{
    Config c;
    config_init(&c);
    Buffer b = {.type = BUF_CHANNEL, .name = (char *)"#Retro"};
    parse(&c, "");
    CHECK(!c.previews && !c.preview_channels && !*c.error);
    app.conf.previews = false; CHECK(!buffer_previews(&b));
    parse(&c, "[preview]\nimages = true\nchannels = [\"#nds\", \"#retro\"]\n");
    CHECK(c.previews && !*c.error);
    app.conf.previews = true;
    CHECK(buffer_previews(&b));
    app.conf.preview_channels = c.preview_channels;
    CHECK(buffer_previews(&b));
    b.name = (char *)"#ret"; CHECK(!buffer_previews(&b));
    b.name = (char *)"#nds"; CHECK(buffer_previews(&b));
    b.type = BUF_SERVER; CHECK(!buffer_previews(&b));
    b.type = BUF_CHANNEL;
    parse(&c, "[preview]\nchannels = []\n");
    app.conf.preview_channels = c.preview_channels;
    CHECK(!buffer_previews(&b));                       // an empty list: nowhere
    parse(&c, "[preview]\nimages = 3\n"); CHECK(*c.error);
    app.conf.previews = false;
    app.conf.preview_channels = NULL;
    config_free(&c);
}

static void test_config(void)
{
    static const char src[] =
        "# hi\ntheme = \"light\"\n[wifi]\nssid = 'My \"AP\"'\npassword=\"a\\\"b\\\\c\" # x\n"
        "[buffer]\nfont = \"small\"\nutc_offset = \"-3:30\"\nhighlights = [\"foo\", \"bar\"]\n[colors]\ntext = \"#ff8000\"\n"
        "[servers.libera]\r\nserver = \"irc.libera.chat\"\r\nnickname = \"robin\"\r\nchannels = [\r\n  \"#halloy\", # c\r\n  \"#ds\"\r\n]\r\n"
        "[servers.libera.sasl.plain]\nusername = \"u\"\npassword = \"p#1\"\n"
        "[servers.\"my net\"]\nserver = \"h\"\nuse_tls = false\nsasl.plain.password = \"z\"\non_connect = [\"/msg a b\", \"/join #x\"]\n";
    Config c;
    config_init(&c);
    char *t = strdup(src);
    config_parse(&c, t);
    EQ(c.error, ""); EQ(c.theme, "light"); EQ(c.wifi_ssid, "My \"AP\""); EQ(c.wifi_password, "a\"b\\c");
    CHECK(c.small_font && !c.tz_auto && c.tz_minutes == -210); EQ(c.highlight_words, "foo,bar");
    CHECK(c.colors[2] == 0x1ff8000);
    ServerConf *s = config_server(&c, "libera", false), *n = config_server(&c, "my net", false);
    CHECK(s && n);
    EQ(s->host, "irc.libera.chat"); EQ(s->channels, "#halloy,#ds"); CHECK(s->port == 6697 && s->use_tls);
    EQ(s->sasl_user, "u"); EQ(s->sasl_pass, "p#1");
    CHECK(!n->use_tls && n->port == 6667); EQ(n->sasl_pass, "z"); EQ(n->on_connect, "/msg a b\n/join #x");

    char *cut = config_remove_server(src, "libera");
    CHECK(!strstr(cut, "libera") && !strstr(cut, "p#1") && strstr(cut, "my net") && strstr(cut, "# hi"));
    char *add = config_append_server(cut, s), *copy = strdup(add);
    Config d;
    config_init(&d);
    config_parse(&d, copy);
    EQ(d.error, "");
    ServerConf *r = config_server(&d, "libera", false);
    CHECK(r != NULL);
    EQ(r->channels, "#halloy,#ds"); EQ(r->sasl_pass, "p#1"); EQ(r->nickname, "robin");
    CHECK(config_server(&d, "my net", false) != NULL);
    free(cut); free(add); free(copy); free(t);
    config_free(&c); config_free(&d);

    const char *bad[] = {"[servers.x\n", "foo\n", "[wifi]\nssid = \"x\n", "[servers.x]\nport = \"a\"\n", "nope = 1\n", "a = [\"x\"", "[", "=", "\"", "[a.b.c.d.e.f.g]\nx.y.z.w=1"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); i++)
    {
        config_init(&c); t = strdup(bad[i]); config_parse(&c, t); CHECK(c.error[0]); free(t); config_free(&c);
    }
}

static void test_buffer(void)
{
    ServerConf *sc = calloc(1, sizeof(*sc));
    sc->name = strdup("t"); sc->host = strdup("x"); sc->nickname = strdup("me"); sc->chathistory = true;
    Server *s = server_new(sc, NULL, NULL);
    Buffer *z = buffer_new(s, BUF_CHANNEL, "#z"), *a = buffer_new(s, BUF_CHANNEL, "#A[]"), *q = buffer_new(s, BUF_QUERY, "bob");
    CHECK(sidebar_next(NULL) == app.home && sidebar_next(app.home) == s->buf && sidebar_next(s->buf) == a
          && sidebar_next(a) == z && sidebar_next(z) == q);
    CHECK(buffer_find(s, "#a{}") == a);
    buffer_add(a, MSG_CHAT, 0, 100, "", "x", "one");
    buffer_add(a, MSG_CHAT, 0, 300, "", "x", "three");
    CHECK(buffer_add(a, MSG_CHAT, MF_HISTORY, 200, "", "x", "two"));
    CHECK(!buffer_add(a, MSG_CHAT, MF_HISTORY, 300, "", "x", "three"));
    CHECK(buffer_add(a, MSG_CHAT, MF_HISTORY, 300, "", "y", "three"));
    CHECK(a->nmsgs == 4); EQ(a->msgs[1]->text, "two");
    for (int i = 0; i < 1000; i++) buffer_add(z, MSG_CHAT, 0, i, "", "n", "msg");
    CHECK(z->nmsgs <= 170 && z->msgs[z->nmsgs - 1]->time == 999);
    char big[3000]; memset(big, 'x', sizeof(big)); big[2999] = 0;
    for (int i = 0; i < 40; i++) { char nm[16]; sprintf(nm, "#b%d", i); Buffer *b = buffer_new(s, BUF_CHANNEL, nm); for (int j = 0; j < 40; j++) buffer_add(b, MSG_CHAT, 0, j, "", "n", big); }
    CHECK(app.msg_bytes < 8 << 20);
    member_test:;
    char m[4][40];
    CHECK(app_complete(a, "x", true, m, 4) == 1); EQ(m[0], "x: ");
    CHECK(app_complete(a, "/jo", true, m, 4) == 1); EQ(m[0], "/join");
    CHECK(app_complete(a, "#z", false, m, 4) == 1);
    buffer_activate(q); buffer_close(q); CHECK(app.active != q);
    server_remove(s);
    CHECK(sidebar_next(app.home) == NULL && !app.servers);
    serverconf_free(sc);
    if (0) goto member_test;
}

static void test_bounce(void)
{
    // 100 pixels at 50 per second with a second of rest: 1 + 2 + 1 + 2 seconds
    CHECK(bounce(0, 100, 50, 1000) == 0 && bounce(999, 100, 50, 1000) == 0);
    CHECK(bounce(2000, 100, 50, 1000) == 50 && bounce(3000, 100, 50, 1000) == 100);
    CHECK(bounce(3999, 100, 50, 1000) == 100 && bounce(5000, 100, 50, 1000) == 50);
    CHECK(bounce(6000, 100, 50, 1000) == 0);
    CHECK(bounce(1234, 0, 50, 1000) == 0 && bounce(1234, -5, 50, 1000) == 0);
    bool inside = true, smooth = true;
    for (int t = 1, last = 0; t < 60000; t++)
    {
        int p = bounce(t, 377, 54, 2500);
        inside &= p >= 0 && p <= 377;
        smooth &= p - last <= 1 && last - p <= 1;
        last = p;
    }
    CHECK(inside && smooth);
    CHECK(bounce(UINT32_MAX, 2000, 54, 2500) >= 0);
}

static void test_config_options(void)
{
    Config c;
    config_init(&c);
    CHECK(c.scroll_topic && !c.notify_open && !c.interface_3d); EQ(led_names[c.led], "yellow");
    char t[] = "[buffer]\nscroll_topic = false\ninterface_3d = true\n[notifications]\nopen_chat = true\nled = \"blue\"\n[servers.a]\nserver = \"x\"\nautoconnect = false\n";
    config_parse(&c, t);
    CHECK(!c.error[0] && !c.scroll_topic && c.interface_3d && c.notify_open && !c.servers->autoconnect);
    EQ(led_names[c.led], "blue");
    char bad[] = "[notifications]\nled = \"pink\"\n";
    config_parse(&c, bad);
    CHECK(c.error[0]); EQ(led_names[c.led], "blue");
    // A server that is written back must stay off
    char *out = config_append_server("", c.servers);
    Config d;
    config_init(&d);
    config_parse(&d, out);
    CHECK(d.servers && !d.servers->autoconnect);
    free(out);
    config_free(&c);
    config_free(&d);
}

extern uint32_t test_skip;
static void skip(int ms) { test_skip += ms; chanlist_tick(); }
static void sent(void) { while (chanlist.waiting) skip(1000); }

static void test_chanlist(void)
{
    ServerConf conf = {.name = "n"};
    Server *s = server_new(&conf, NULL, NULL), *other = server_new(&conf, NULL, NULL);
    strcpy(s->chantypes, "#");
    char name[40], users[12];
    chanlist_ask(s, "");
    CHECK(!chanlist.busy && chanlist.error[0]);
    s->state = other->state = SRV_ONLINE;

    // A small network: the shortened list is too short, so it asks again for everything
    strcpy(s->elist, "MNUCT");
    chanlist_ask(s, "");
    CHECK(chanlist.busy && chanlist.over == 50 && s->list_out);
    chanlist_numeric(s, 321, "Channel", "Users", "Name");
    chanlist_numeric(s, 322, "#big", "60", "x");
    chanlist_numeric(s, 323, "", "", "");
    CHECK(chanlist.busy && !chanlist.over && chanlist.waiting && !s->list_out && chanlist.n == 0);
    skip(5000); CHECK(chanlist.waiting);
    skip(8000); CHECK(!chanlist.waiting && s->list_out);
    chanlist_numeric(s, 322, "#abc", "5", "first");
    chanlist_numeric(s, 322, "#frm", "20", "second");
    chanlist_numeric(s, 322, "*", "3", "hidden");
    chanlist_numeric(other, 322, "#stray", "99", "");
    chanlist_numeric(s, 323, "", "", "");
    CHECK(!chanlist.busy && chanlist.n == 2 && !s->list_out);
    EQ(chanlist.e[0]->name, "#frm"); EQ(chanlist.e[1]->name, "#abc");
    EQ(chanlist.e[1]->name + chanlist.e[1]->topic, "first"); CHECK(chanlist.e[0]->users == 20);

    // A big one without filters: only the busiest stay, in order, long topics cut between letters
    s->elist[0] = 0;
    skip(20000);
    char topic[400] = "";
    for (int i = 0; i < 150; i++) strcat(topic, "\u00e9");
    topic[0] = 'x'; topic[1] = 'x'; memmove(topic + 1, topic + 2, strlen(topic + 2) + 1);
    chanlist_ask(s, "");
    for (int i = 0; i < 5000; i++)
    {
        snprintf(name, sizeof(name), "#c%d", i); snprintf(users, sizeof(users), "%d", i * 7919 % 5000);
        chanlist_numeric(s, 322, name, users, topic);
    }
    chanlist_numeric(s, 323, "", "", "");
    CHECK(chanlist.n == 300 && chanlist.seen == 5000 && chanlist.cut);
    bool order = true;
    for (int i = 0; i < chanlist.n; i++) order &= chanlist.e[i]->users == 4999 - i;
    CHECK(order);
    char *cut = chanlist.e[0]->name + chanlist.e[0]->topic, copy[200];
    strcpy(copy, cut); utf8_sanitize(copy); EQ(copy, cut); CHECK(strlen(cut) <= 120 && strlen(cut) >= 118);

    // A search while the previous list is still coming in: its lines do not count
    skip(20000);
    chanlist_ask(s, "");
    CHECK(!chanlist.waiting);
    chanlist_ask(s, "RETRO games,*");
    CHECK(chanlist.waiting && s->list_out); EQ(chanlist.find, "RETRO");
    chanlist_numeric(s, 322, "#retro-old", "1", ""); chanlist_numeric(s, 323, "", "", "");
    CHECK(chanlist.busy && chanlist.n == 0 && chanlist.waiting);
    skip(15000); CHECK(!chanlist.waiting && s->list_out);
    chanlist_numeric(s, 322, "#my-retro", "2", ""); chanlist_numeric(s, 322, "#none", "2", "");
    chanlist_numeric(s, 322, "#x", "1", "All about Retro"); chanlist_numeric(s, 322, "#bad", "", "retro");
    chanlist_numeric(s, 323, "", "", "");
    CHECK(!chanlist.busy && chanlist.n == 3 && chanlist.e[2]->users == 0);

    // Not our request, refused, connection lost, server removed
    CHECK(!chanlist_numeric(s, 322, "#raw", "1", "") && !chanlist_numeric(s, 323, "", "", ""));
    skip(20000);
    chanlist_ask(s, ""); chanlist_numeric(s, 263, "", "", "Slow down");
    EQ(chanlist.error, "Slow down"); CHECK(chanlist.busy && chanlist.waiting);
    CHECK(chanlist_numeric(s, 323, "", "", ""));    // some send the end as well
    sent(); CHECK(!chanlist.waiting && !chanlist.error[0]);
    chanlist_numeric(s, 263, "", "", "Slow down"); sent();
    chanlist_numeric(s, 263, "", "", "Slow down"); sent();
    CHECK(!chanlist.busy); EQ(chanlist.error, "Slow down");
    chanlist_ask(s, ""); sent(); chanlist_drop(s, "gone");
    CHECK(!chanlist.busy && !s->list_out); EQ(chanlist.error, "gone");

    // Search, then back to everything: the list from before, without asking again
    s->elist[0] = 'U'; s->list_small = false;
    chanlist_ask(s, ""); sent(); CHECK(chanlist.over == 50);
    for (int i = 0; i < 60; i++)
        snprintf(name, sizeof(name), "#v%d", i), chanlist_numeric(s, 322, name, "70", "t");
    chanlist_numeric(s, 323, "", "", "");
    chanlist_ask(s, "comp"); CHECK(chanlist.waiting && !s->list_out); sent();
    chanlist_numeric(s, 322, "#comp", "7", "t"); chanlist_numeric(s, 323, "", "", "");
    CHECK(chanlist.n == 1);
    chanlist_ask(s, ""); CHECK(!chanlist.busy && chanlist.n == 60 && chanlist.over == 50 && !s->list_out);
    chanlist_ask(s, ""); CHECK(chanlist.busy);      // again: a fresh one
    sent(); chanlist_numeric(s, 323, "", "", ""); sent();
    // A complete list is searched without the network
    chanlist_numeric(s, 322, "#one", "7", "about x"); chanlist_numeric(s, 322, "#two", "9", "");
    chanlist_numeric(s, 322, "#three", "9", "x"); chanlist_numeric(s, 323, "", "", "");
    chanlist_ask(s, "x"); CHECK(!chanlist.busy && chanlist.n == 2 && !s->list_out); EQ(chanlist.e[0]->name, "#three");
    chanlist_ask(s, "tw"); CHECK(!chanlist.busy && chanlist.n == 1);
    chanlist_ask(s, ""); CHECK(!chanlist.busy && chanlist.n == 3);

    // No answer: through a bouncer its queue gets a push before the next try
    s->parent = other; skip(31000);
    chanlist_ask(s, ""); CHECK(s->list_out);
    skip(26000); CHECK(chanlist.waiting && chanlist.nudges == 2);
    CHECK(!chanlist_nudge_reply(s, "BouncerServ", "robin", "other text"));
    skip(0); CHECK(chanlist.nudges == 1);
    CHECK(chanlist_nudge_reply(s, "BouncerServ", "robin", "sent command to \"n\""));
    CHECK(chanlist_numeric(s, 323, "", "", "") && chanlist.busy);
    skip(31000); CHECK(chanlist.nudges == 0 && chanlist.waiting);
    skip(31000); CHECK(!chanlist.waiting && s->list_out);
    s->parent = NULL;
    chanlist_ask(s, ""); server_remove(s);
    CHECK(!chanlist.srv && !chanlist.n && !chanlist.e);
    server_remove(other);
}

static void hash_is(const char *text, int times, const char *want)
{
    Sha256 s;
    uint8_t h[32];
    char hex[65];
    sha256_init(&s);
    while (times--)
        sha256_add(&s, text, strlen(text));
    sha256_end(&s, h);
    for (int i = 0; i < 32; i++)
        sprintf(hex + i * 2, "%02x", h[i]);
    EQ(hex, want);
}

static void test_hash_version(void)
{
    // FIPS 180-2 examples
    hash_is("", 1, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    hash_is("abc", 1, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    hash_is("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 1,
            "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    hash_is("aaaaaaaaaa", 100000, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    CHECK(version_cmp("0.10.0", "0.9.1") > 0 && version_cmp("0.5.0", "0.5.0") == 0);
    CHECK(version_cmp("0.5.0", "0.5.1") < 0 && version_cmp("1.0.0", "0.99.99") > 0);
    CHECK(version_cmp("", "0.0.1") < 0 && version_cmp("0.5", "0.5.0") == 0);
}

// ---------------------------------------------------------------- a small web server on port 8123

static struct { const char *path, *answer; int body; bool cut; } pages[8];
static char big_body[70000];

static void *web(void *arg)
{
    int l = *(int *)arg, c;
    while ((c = accept(l, NULL, NULL)) >= 0)
    {
        char q[4096];
        int n = 0, r;
        while (n < (int)sizeof(q) - 1 && (r = read(c, q + n, sizeof(q) - 1 - n)) > 0)
        {
            q[n += r] = 0;
            if (strstr(q, "\r\n\r\n"))
                break;
        }
        for (int i = 0; i < 8; i++)
        {
            char want[100];
            snprintf(want, sizeof(want), "GET %s HTTP/1.1\r\n", pages[i].path ? pages[i].path : "?");
            if (strncmp(q, want, strlen(want)))
                continue;
            // In small pieces, as slow networks do
            for (const char *p = pages[i].answer; *p; p += r)
                if ((r = write(c, p, strlen(p) < 700 ? strlen(p) : 700)) <= 0)
                    break;
            if (pages[i].body && write(c, big_body, pages[i].cut ? pages[i].body / 2 : pages[i].body) < 0)
                break;
        }
        close(c);
    }
    return NULL;
}

static Sha256 sink_sum;
static int sink_n, sink_stop;
static bool sink(const char *d, int n) { sha256_add(&sink_sum, d, n); sink_n += n; return !sink_stop || sink_n < sink_stop; }

static HttpInfo fetch(const char *url, int limit)
{
    Http *h = http_get(url, limit, REACH_ALL);
    const HttpInfo *i;
    sink_n = 0;
    sha256_init(&sink_sum);
    while ((i = http_poll(h, sink))->state == HTTP_BUSY)
        usleep(500);
    HttpInfo r = *i;
    http_free(h);
    return r;
}

#define AT "http://127.0.0.1:8123"

static void test_http(void)
{
    int l = socket(AF_INET, SOCK_STREAM, 0), on = 1;
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(8123), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    setsockopt(l, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
    CHECK(!bind(l, (void *)&a, sizeof(a)) && !listen(l, 5));
    pthread_t t;
    pthread_create(&t, NULL, web, &l);
    for (int i = 0; i < (int)sizeof(big_body); i++)
        big_body[i] = i * 7 + i / 251;

    static char headers[9000], longloc[2500];
    strcpy(headers, "HTTP/1.1 200 OK\r\nX-Policy: ");
    memset(headers + strlen(headers), 'p', 7000);           // GitHub sends very long headers
    strcat(headers, "\r\ncontent-length: 66000\r\n\r\n");
    strcpy(longloc, "HTTP/1.1 302 Found\r\nLocation: /big?");
    memset(longloc + strlen(longloc), 's', 1500);           // and long signed addresses
    strcat(longloc, "\r\nContent-Length: 0\r\n\r\n");
    static char signed_path[1600] = "/big?";
    memset(signed_path + 5, 's', 1500);

    pages[0].path = "/a"; pages[0].answer = "HTTP/1.1 302 Found\r\nlocation: " AT "/b\r\n\r\n";
    pages[1].path = "/b"; pages[1].answer = longloc;
    pages[2].path = "/loop"; pages[2].answer = "HTTP/1.1 302 Found\r\nLocation: /loop\r\n\r\n";
    pages[3].path = "/cut"; pages[3].answer = "HTTP/1.1 200 OK\r\nContent-Length: 66000\r\n\r\n";
    pages[3].body = 66000; pages[3].cut = true;
    pages[4].path = "/odd"; pages[4].answer = "SSH-2.0-hello\r\n\r\n";
    pages[5].path = "/nosize"; pages[5].answer = "HTTP/1.1 200 OK\r\n\r\nabc";
    pages[6].path = "/file"; pages[6].answer = headers; pages[6].body = 66000;
    pages[7].path = "/huge"; pages[7].answer = "HTTP/1.1 200 OK\r\nContent-Length: 99999999999999999999\r\n\r\n";

    HttpInfo r = fetch(AT "/file", 100000);
    uint8_t got[32], want[32];
    Sha256 s;
    sha256_end(&sink_sum, got); sha256_init(&s); sha256_add(&s, big_body, 66000); sha256_end(&s, want);
    CHECK(r.state == HTTP_DONE && r.size == 66000 && sink_n == 66000 && !memcmp(got, want, 32));
    r = fetch(AT "/file", 65999); CHECK(r.state == HTTP_FAILED && sink_n == 0); EQ(r.error, "The file is too large");
    r = fetch(AT "/huge", 100000); CHECK(r.state == HTTP_FAILED); EQ(r.error, "The file is too large");
    sink_stop = 5000; r = fetch(AT "/file", 100000); sink_stop = 0;
    CHECK(r.state == HTTP_FAILED); EQ(r.error, "The file could not be saved");
    r = fetch(AT "/cut", 100000); CHECK(r.state == HTTP_FAILED && sink_n == 33000); EQ(r.error, "The connection was lost");
    r = fetch(AT "/loop", 100000); CHECK(r.state == HTTP_FAILED); EQ(r.error, "The server sent us in circles");
    r = fetch(AT "/odd", 100000); CHECK(r.state == HTTP_FAILED); EQ(r.error, "That is not a web server");
    r = fetch(AT "/nosize", 100000); CHECK(r.state == HTTP_DONE && r.size == 3 && sink_n == 3);
    r = fetch(AT "/nosize", 2); CHECK(r.state == HTTP_FAILED); EQ(r.error, "The file is too large");
    // Two redirects, the second to a long relative address, which this server does not have
    r = fetch(AT "/a", 100000); CHECK(r.state == HTTP_FAILED); EQ(r.error, "The connection was lost");
    pages[2].path = signed_path; pages[2].answer = "HTTP/1.1 200 OK\r\nContent-Length: 3\r\n\r\nabc";
    // In pieces, as pages made on the fly come
    pages[0].path = "/pieces"; pages[0].answer = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
                                                 "3\r\nabc\r\nA;x=y\r\n0123456789\r\n0\r\n\r\n";
    pages[1].path = "/bad"; pages[1].answer = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n3\r\nabc\r\nzz\r\n";
    pages[3].path = "/short"; pages[3].answer = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n9\r\nabc";
    pages[3].body = 0; pages[3].cut = false;
    pages[4].path = "/minus"; pages[4].answer = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n-9\r\nabc";
    pages[5].path = "/host"; pages[5].answer = "HTTP/1.1 301 Moved\r\nLocation: //127.0.0.1:8123/pieces\r\n\r\n";
    r = fetch(AT "/pieces", 13); CHECK(r.state == HTTP_DONE && r.size == 13 && sink_n == 13);
    r = fetch(AT "/pieces", 12); CHECK(r.state == HTTP_FAILED); EQ(r.error, "The file is too large");
    r = fetch(AT "/bad", 99); CHECK(r.state == HTTP_FAILED); EQ(r.error, "The answer made no sense");
    r = fetch(AT "/short", 99); CHECK(r.state == HTTP_FAILED); EQ(r.error, "The connection was lost");
    r = fetch(AT "/minus", 99); CHECK(r.state == HTTP_FAILED && sink_n == 0);
    r = fetch(AT "/host", 99); CHECK(r.state == HTTP_DONE && sink_n == 13);
    r = fetch("ftp://x/", 9); CHECK(r.state == HTTP_FAILED); EQ(r.error, "Bad address");
    r = fetch("https://x:99999/", 9); CHECK(r.state == HTTP_FAILED);
    r = fetch("http://127.0.0.1", 9); CHECK(r.state == HTTP_FAILED);
}

static UpdateState look(const char *answer)
{
    static char full[3000];
    snprintf(full, sizeof(full), "HTTP/1.1 200 OK\r\nContent-Length: %d\r\n\r\n%s", (int)strlen(answer), answer);
    pages[0].path = "/update.txt"; pages[0].answer = full;
    update_check(true);
    while (update.state == UP_CHECKING)
        update_tick(), usleep(500);
    return update.state;
}

static void test_update(void)
{
    char t[3000];
    CHECK(look("kingfisher-update 1\nversion 999.1.0\nnotes Gr\xc3\xb6\xc3\x9f" "er \x03" "4and\xff better\ncia 1 00\n") == UP_AVAILABLE);
    EQ(update.version, "999.1.0"); EQ(update.notes, "Gr\xc3\xb6\xc3\x9f" "er  4and? better"); CHECK(update.asked);
    snprintf(t, sizeof(t), "kingfisher-update 1\nversion %s\n", APP_VERSION); CHECK(look(t) == UP_CURRENT);
    CHECK(look("kingfisher-update 1\nversion 0.0.9\n") == UP_CURRENT);
    CHECK(look("kingfisher-update 1\nversion 9%s%n\n") == UP_FAILED);
    CHECK(look("kingfisher-update 1\n") == UP_FAILED && look("") == UP_FAILED && look("<html>") == UP_FAILED);
    memset(t, 'x', 2900); t[2900] = 0; CHECK(look(t) == UP_FAILED);

    // A console that can install
    extern const char *update_kind;
    extern int verify_answer, update_written, update_open, update_kept;
    uint8_t h[32];
    char hex[65], good[400];
    Sha256 s;
    update_kind = "cia";
    sha256_init(&s); sha256_add(&s, big_body, 66000); sha256_end(&s, h);
    for (int i = 0; i < 32; i++) sprintf(hex + i * 2, "%02x", h[i]);
    snprintf(good, sizeof(good), "kingfisher-update 1\nversion 999.0.0\ncia 66000 %s\nsig 3045aabb\n", hex);
    verify_answer = 0; CHECK(look(good) == UP_FAILED); CHECK(!strstr(update.error, "made no sense"));
    verify_answer = 1; CHECK(look(good) == UP_AVAILABLE && update.can_install && update.size == 66000);
    CHECK(look("kingfisher-update 1\nversion 999.0.0\n") == UP_FAILED);                     // no signature
    snprintf(t, sizeof(t), "kingfisher-update 1\nversion 999.0.0\nsig 3045\ncia 66000 %s\n", hex);
    CHECK(look(t) == UP_AVAILABLE && !update.can_install);                                  // smuggled in below it
    CHECK(look("kingfisher-update 1\nversion 999.0.0\ncia 66000 abcd\nsig 3045\n") == UP_AVAILABLE && !update.can_install);
    CHECK(look("kingfisher-update 1\nversion 999.0.0\ncia -5 00\nsig 3045\n") == UP_AVAILABLE && !update.can_install);
    update_download(); CHECK(update.state == UP_AVAILABLE);

    pages[1].path = "/kingfisher.cia"; pages[1].answer = "HTTP/1.1 200 OK\r\nContent-Length: 66000\r\n\r\n"; pages[1].body = 66000;
#define LOAD() do { look(good); update_download(); while (update.state == UP_LOADING) update_tick(), usleep(500); } while (0)
    LOAD(); CHECK(update.state == UP_LOADED && update_written == 66000 && update_kept && update_file_ok(h));
    update.state = UP_IDLE; big_body[100] ^= 1; LOAD(); big_body[100] ^= 1;
    CHECK(update.state == UP_FAILED && !update_kept && !update_open); EQ(update.error, "The downloaded file is damaged");
    pages[1].cut = true; LOAD(); CHECK(update.state == UP_FAILED && !update_kept && !update_open); pages[1].cut = false;
    pages[1].answer = "HTTP/1.1 200 OK\r\nContent-Length: 65000\r\n\r\n"; pages[1].body = 65000; LOAD();
    CHECK(update.state == UP_FAILED && !update_kept);
    look(good); update_download(); update_check(false); CHECK(update.state == UP_LOADING && update_open);
    update_cancel(); CHECK(update.state == UP_AVAILABLE && !update_open && !update_kept);
    update_kind = NULL; CHECK(look(good) == UP_AVAILABLE && !update.can_install);

    pages[0].answer = "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n"; update_check(true);
    while (update.state == UP_CHECKING) update_tick(), usleep(500);
    EQ(update.error, "Nothing has been released yet");
}

static void test_keys(void)
{
    enum { B = 2, LEFT = 32, PEN = 4096 };
    KeyState k = {0};
    uint32_t t = 5000;
    // Many short taps in a row stay single
    int n = 0;
    for (int tap = 0; tap < 30; tap++)
        for (int f = 0; f < 9; f++, t += 17)
        {
            keys_update(&k, f < 5 ? B : 0, t);
            n += (k.repeat & B) != 0;
        }
    CHECK(n == 30);
    // One frame of open contact is no second press, two are
    int downs = 0, ups = 0, backs = 0;
    static const uint8_t flutter[] = {1, 1, 0, 1, 1, 0, 0, 1, 1, 0, 0, 0, 0};
    for (unsigned i = 0; i < sizeof(flutter); i++, t += 17)
    {
        keys_update(&k, flutter[i] ? PEN : 0, t);
        downs += k.down == PEN;
        ups += k.up == PEN;
        backs += k.back == PEN;
    }
    CHECK(downs == 2); CHECK(ups == 2); CHECK(backs == 1); CHECK(!k.held);
    // Slow frames do not swallow presses
    keys_update(&k, B, t += 80); CHECK(k.down == B);
    keys_update(&k, 0, t += 80);
    keys_update(&k, B, t += 80); CHECK(k.down == B); CHECK(k.up == B); CHECK(k.held == B);
    // Holding: nothing for a while, then slowly, then fast
    n = 0;
    for (int i = 0; i < 25; i++) { keys_update(&k, B, t += 17); n += k.repeat != 0; }
    CHECK(n == 0);
    for (int i = 0; i < 59; i++) { keys_update(&k, B, t += 17); n += k.repeat != 0; }
    CHECK(n >= 8 && n <= 10);
    int slow = n;
    for (int i = 0; i < 59; i++) { keys_update(&k, B, t += 17); n += k.repeat != 0; }
    CHECK(n - slow >= 15);
    // Only the newest key repeats, and nothing does once it is up
    keys_update(&k, B | LEFT, t += 17); CHECK(k.repeat == LEFT);
    keys_update(&k, B | LEFT, t += 500); CHECK(k.repeat == LEFT);
    keys_update(&k, B, t += 17); keys_update(&k, B, t += 500); CHECK(!k.repeat); CHECK(k.held == B);
    // The clock wraps after 49 days
    KeyState w = {0};
    t = 0xFFFFFF00u;
    keys_update(&w, B, t); keys_update(&w, B, t + 300); CHECK(!w.repeat);
    keys_update(&w, B, t + 460); CHECK(w.repeat == B);
}

extern char saved[];

static void test_closed(void)
{
    ServerConf conf = {.name = "my bouncer"};
    Server *s = server_new(&conf, NULL, "7"), *o = server_new(&conf, NULL, "8");
    Buffer *b = buffer_new(s, BUF_QUERY, "Ann");
    b->latest = 5000;
    closed_add(b);
    EQ(saved, "5999 Ann my bouncer/7\n");
    CHECK(closed_has(s, "ann", 5000) && closed_has(s, "Ann", 5123));
    CHECK(!closed_has(s, "Ann", 6000));         // wrote again since
    CHECK(!closed_has(o, "Ann", 5000) && !closed_has(s, "Anna", 5000));
    buffer_add(b, MSG_CHAT, 0, 9000, "", "Ann", "hi");
    closed_add(b);
    EQ(saved, "9999 Ann my bouncer/7\n");      // once
    char name[20], copy[40000];
    for (int i = 0; i < 120; i++)
    {
        snprintf(name, sizeof(name), "n%d", i);
        Buffer *q = buffer_new(s, BUF_QUERY, name);
        q->latest = 1;
        closed_add(q);
    }
    CHECK(!closed_has(s, "Ann", 1) && !closed_has(s, "n19", 1) && closed_has(s, "n20", 1) && closed_has(s, "n119", 1));
    strcpy(copy, saved);
    closed_load("rubbish"); CHECK(!closed_has(s, "n119", 1));
    closed_load(copy); CHECK(closed_has(s, "n20", 1) && closed_has(s, "n119", 1));
    closed_forget(s, "nobody"); closed_forget(s, "N119"); CHECK(!closed_has(s, "n119", 1) && closed_has(s, "n118", 1));
    CHECK(!strncmp(saved, "1000 n118 ", 10) && strlen(saved) < strlen(copy));
    closed_load("");
    server_remove(s);
    server_remove(o);
}

extern bool files_ok, file_kept;
extern int64_t files_room;
extern char file_name[];
extern FILE *file_out;
static char dcc_mode;               // what the sender does
static int dcc_acked;

static void *dcc_sender(void *arg)
{
    int l = *(int *)arg, c = accept(l, NULL, NULL);
    static char b[300000];
    for (int i = 0; i < (int)sizeof(b); i++) b[i] = i * 31 + i / 256;
    int n = dcc_mode == 'c' ? 100000 : sizeof(b);
    for (int o = 0, r; o < n && (r = send(c, b + o, n - o, MSG_NOSIGNAL)) > 0;) o += r;
    if (dcc_mode == 'w')            // waits for the last confirmation, as old clients do
    {
        uint8_t a[4]; uint32_t v = 0;
        while (v != sizeof(b) && recv(c, a, 4, MSG_WAITALL) == 4) v = a[0] << 24 | a[1] << 16 | a[2] << 8 | a[3];
        dcc_acked = v;
    }
    close(c);
    return NULL;
}

static bool dcc_run(Server *s, char mode, int size)
{
    int l = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t al = sizeof(a);
    bind(l, (void *)&a, sizeof(a)); listen(l, 1); getsockname(l, (void *)&a, &al);
    char t[100];
    snprintf(t, sizeof(t), "SEND a.bin 16909060 %d %d", ntohs(a.sin_port), size);
    dcc_offer(s, "ann", t, app_utc_ms());
    CHECK(dcc.state == DCC_OFFERED);
    strcpy(dcc.host, "127.0.0.1");  // offers cannot name this address
    dcc_mode = mode; file_kept = false;
    pthread_t th;
    pthread_create(&th, NULL, dcc_sender, &l);
    dcc_answer(true);
    for (int i = 0; i < 3000 && dcc.state == DCC_RUNNING; i++) { dcc_tick(); usleep(1000); }
    pthread_join(th, NULL);
    close(l);
    return dcc.state == DCC_IDLE;
}

static void test_dcc(void)
{
    char o[100], t[300];
    #define NAME(in, out) dcc_clean_name(o, sizeof(o), in); EQ(o, out)
    NAME("page 01.zip", "page 01.zip");
    NAME("../../boot.firm", "boot.firm"); NAME("..\\..\\x.cia", "x.cia"); NAME("sdmc:/3ds/a.3dsx", "a.3dsx");
    NAME("..", "file"); NAME("", "file"); NAME("a/", "file"); NAME(".hidden", "hidden"); NAME("a. .", "a");
    NAME("a\tb:c*?.txt", "a_b_c__.txt"); NAME("x\xE2\x80\xAEgpj.exe", "x_gpj.exe"); NAME("caf\xE9.txt", "caf?.txt");
    NAME("\u65e5\u672c.zip", "\u65e5\u672c.zip");
    memset(t, 'n', 200); strcpy(t + 200, ".tar.gz"); dcc_clean_name(o, sizeof(o), t);
    CHECK(strlen(o) == 99); EQ(o + 96, ".gz");

    ServerConf conf = {.name = "n"};
    Server *s = server_new(&conf, NULL, NULL);
    s->state = SRV_ONLINE;
    int64_t now = app_utc_ms();
    #define OFFER(x) (strcpy(t, x), dcc_offer(s, "bob", t, now), dcc.state == DCC_OFFERED)
    #define LAST (s->buf->msgs[s->buf->nmsgs - 1]->text)
    CHECK(OFFER("SEND \"my file.zip\" 3232235777 5000 1234")); EQ(dcc.name, "my file.zip"); EQ(dcc.host, "192.168.1.1");
    CHECK(dcc.port == 5000 && dcc.size == 1234);
    dcc_offer(s, "eve", strcpy(t, "SEND b 3232235777 5000 1"), now); EQ(dcc.nick, "bob"); CHECK(strstr(LAST, "one file at a time") != NULL);
    dcc_answer(false); CHECK(dcc.state == DCC_IDLE);
    CHECK(!OFFER("SEND b 3232235777 5000 1")); CHECK(strstr(LAST, "declined") != NULL);
    test_skip += 301000; now = app_utc_ms();
    CHECK(OFFER("SEND b 10.0.0.7 1024")); CHECK(!dcc.size); dcc_answer(false); test_skip += 301000; now = app_utc_ms();
    static const char *const bad[] = {
        "SEND b 2130706433 5000 1", "SEND b 0 5000 1", "SEND b 4294967295 5000 1", "SEND b 99999999999 5000 1", "SEND b host 5000 1",
        "SEND b 1.2.3 5000 1", "SEND b 1.2.3.400 5000 1", "SEND b 1.2.3.4x 5000 1", "SEND b fe80::1 5000 1", "SEND b 16909060 80 1",
        "SEND b 16909060 70000 1", "SEND b 16909060 5000 -5", "SEND b 16909060 5000 99999999999", "SEND b 16909060 0 1 77",
        "SEND b", "SEND", "", "CHAT chat 1 2", "RESUME b 5000 1"};
    for (int i = 0; i < (int)(sizeof(bad) / sizeof(*bad)); i++) CHECK(!OFFER(bad[i]));
    now -= 200000; CHECK(!OFFER("SEND b 16909060 5000 1")); now += 200000;      // from the backlog
    files_room = 500; CHECK(!OFFER("SEND b 16909060 5000 501")); files_room = 1 << 30;
    files_ok = false; CHECK(!OFFER("SEND b 16909060 5000 1")); files_ok = true;

    CHECK(dcc_run(s, 'n', 300000)); CHECK(file_kept && dcc.got == 300000);
    rewind(file_out); int wrong = 0;
    for (int i = 0; i < 300000; i++) wrong += (char)fgetc(file_out) != (char)(i * 31 + i / 256);
    CHECK(!wrong); CHECK(strstr(LAST, "Received a.bin from ann") != NULL);
    CHECK(dcc_run(s, 'w', 300000)); CHECK(file_kept && dcc_acked == 300000);
    CHECK(dcc_run(s, 'n', 0)); CHECK(file_kept && dcc.got == 300000);           // size not told
    CHECK(dcc_run(s, 'n', 1000)); CHECK(file_kept && dcc.got == 1000);          // more than announced
    CHECK(dcc_run(s, 'c', 300000)); CHECK(!file_kept && dcc.got == 100000); CHECK(strstr(LAST, "the sender stopped") != NULL);
    // Nobody there, and the server goes away meanwhile
    CHECK(OFFER("SEND b 16909060 5000 9")); strcpy(dcc.host, "127.0.0.1"); dcc.port = 1025; dcc_answer(true);
    server_remove(s); CHECK(!dcc.srv);
    for (int i = 0; i < 500 && dcc.state == DCC_RUNNING; i++) { dcc_tick(); usleep(1000); }
    CHECK(dcc.state == DCC_IDLE && !file_kept);
}

// 16 x 8, left half red, right half blue, turned by the Exif data so that red is on top
static const uint8_t small_jpg[] = {
    255,216,255,224,0,16,74,70,73,70,0,1,1,0,0,1,0,1,0,0,255,225,0,34,69,120,105,102,0,0,77,77,0,42,0,0,0,8,0,1,1,
    18,0,3,0,0,0,1,0,6,0,0,0,0,0,0,255,219,0,67,0,27,18,20,23,20,17,27,23,22,23,30,28,27,32,40,66,43,40,37,37,40,
    81,58,61,48,66,96,85,101,100,95,85,93,91,106,120,153,129,106,113,144,115,91,93,133,181,134,144,158,163,171,
    173,171,103,128,188,201,186,166,199,153,168,171,164,255,219,0,67,1,28,30,30,40,35,40,78,43,43,78,164,110,93,
    110,164,164,164,164,164,164,164,164,164,164,164,164,164,164,164,164,164,164,164,164,164,164,164,164,164,164,
    164,164,164,164,164,164,164,164,164,164,164,164,164,164,164,164,164,164,164,164,164,164,164,164,255,192,0,17,
    8,0,8,0,16,3,1,17,0,2,17,1,3,17,1,255,196,0,21,0,1,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,4,5,255,196,0,20,16,1,0,0,0,
    0,0,0,0,0,0,0,0,0,0,0,0,0,255,196,0,22,1,1,1,1,0,0,0,0,0,0,0,0,0,0,0,0,0,6,4,5,255,196,0,20,17,1,0,0,0,0,0,0,
    0,0,0,0,0,0,0,0,0,0,255,218,0,12,3,1,0,2,17,3,17,0,63,0,150,149,186,33,56,235,255,217
};
// 2 x 1, the right dot transparent
static const uint8_t small_png[] = {
    137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,0,0,0,2,0,0,0,1,8,6,0,0,0,244,34,127,138,0,0,0,17,73,68,65,84,
    120,94,99,224,18,145,251,207,192,192,192,0,0,6,148,1,60,160,40,159,132,0,0,0,0,73,69,78,68,174,66,96,130
};

// 4 x 2, all red. Then the left half green for a moment, then one blue dot at the lower right
static const uint8_t small_gif[] = {
    71,73,70,56,57,97,4,0,2,0,129,0,0,255,0,0,0,0,0,0,0,0,0,0,0,33,255,11,78,69,84,83,67,65,80,69,50,46,48,3,1,0,
    0,0,33,249,4,4,5,0,0,0,44,0,0,0,0,4,0,2,0,0,8,7,0,1,8,28,40,48,32,0,33,249,4,13,20,0,2,0,44,0,0,0,0,2,0,2,0,
    129,0,255,0,255,0,0,0,0,0,0,0,0,8,6,0,1,8,4,16,16,0,33,249,4,5,30,0,2,0,44,0,0,0,0,4,0,2,0,129,255,0,0,0,0,
    255,0,0,0,0,0,0,8,11,0,1,0,16,32,64,160,128,0,1,1,0,59
};

// 4 x 1, transparent but for one red dot that moves from the second place to the first
static const uint8_t see_gif[] = {
    71,73,70,56,57,97,4,0,1,0,129,0,0,0,0,0,255,0,0,0,0,0,0,0,0,33,255,11,78,69,84,83,67,65,80,69,50,46,48,3,1,0,
    0,0,33,249,4,9,10,0,0,0,44,0,0,0,0,4,0,1,0,0,8,7,0,1,4,0,0,32,32,0,33,249,4,9,10,0,0,0,44,0,0,0,0,4,0,1,0,129,
    0,0,0,255,0,0,0,0,0,0,0,0,8,6,0,3,0,24,24,16,0,59
};

static bool dot_is(const Gif *g, int x, int y, uint32_t want)
{
    const uint8_t *p = gif_rgb(g) + (y * 4 + x) * 3;
    return (uint32_t)(p[0] << 16 | p[1] << 8 | p[2]) == want;
}

// Two grey pictures of 8 x 8, dark for the left eye and light for the right one, with notes of a 3DS camera
static const uint8_t small_mpo[] = {
    255,216,255,225,0,134,69,120,105,102,0,0,77,77,0,42,0,0,0,8,0,1,135,105,0,4,0,0,0,1,0,0,0,26,0,0,0,0,0,1,146,
    124,0,7,0,0,0,82,0,0,0,44,0,0,0,0,0,1,17,1,0,7,0,0,0,64,0,0,0,62,0,0,0,0,51,68,83,49,0,0,0,0,0,0,0,0,0,0,0,0,
    0,0,0,0,0,0,0,0,222,173,190,239,0,0,0,0,0,0,0,0,0,0,0,0,0,0,57,66,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,255,
    226,0,88,77,80,70,0,77,77,0,42,0,0,0,8,0,3,176,0,0,7,0,0,0,4,48,49,48,48,176,1,0,4,0,0,0,1,0,0,0,2,176,2,0,7,
    0,0,0,32,0,0,0,50,0,0,0,0,32,2,0,2,0,0,1,111,0,0,0,0,0,0,0,0,0,2,0,2,0,0,1,21,0,0,0,221,0,0,0,0,255,219,0,67,
    0,27,18,20,23,20,17,27,23,22,23,30,28,27,32,40,66,43,40,37,37,40,81,58,61,48,66,96,85,101,100,95,85,93,91,106,
    120,153,129,106,113,144,115,91,93,133,181,134,144,158,163,171,173,171,103,128,188,201,186,166,199,153,168,171,
    164,255,192,0,11,8,0,8,0,8,1,1,17,0,255,196,0,20,0,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,5,255,196,0,20,16,1,0,0,0,
    0,0,0,0,0,0,0,0,0,0,0,0,0,255,218,0,8,1,1,0,0,63,0,21,255,217,255,216,255,225,0,134,69,120,105,102,0,0,77,77,
    0,42,0,0,0,8,0,1,135,105,0,4,0,0,0,1,0,0,0,26,0,0,0,0,0,1,146,124,0,7,0,0,0,82,0,0,0,44,0,0,0,0,0,1,17,1,0,7,
    0,0,0,64,0,0,0,62,0,0,0,0,51,68,83,49,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,222,173,190,239,0,0,0,0,0,0,0,0,
    0,0,0,0,205,204,76,193,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,255,219,0,67,0,27,18,20,23,20,17,27,23,22,23,
    30,28,27,32,40,66,43,40,37,37,40,81,58,61,48,66,96,85,101,100,95,85,93,91,106,120,153,129,106,113,144,115,91,
    93,133,181,134,144,158,163,171,173,171,103,128,188,201,186,166,199,153,168,171,164,255,192,0,11,8,0,8,0,8,1,1,
    17,0,255,196,0,20,0,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,5,255,196,0,20,16,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,255,
    218,0,8,1,1,0,0,63,0,97,255,217
};

static void test_mpo(void)
{
    size_t n = sizeof(small_mpo), at = mpo_second(small_mpo, n);
    bool stop = false;
    Picture p;
    CHECK(at > 100 && at < n);
    CHECK(!picture_decode(small_mpo, n, 16 << 20, PICTURE_PIXELS, &stop, &p) && p.w == 8 && abs(p.rgb[0] - 40) < 4);
    free(p.rgb);
    CHECK(!picture_decode(small_mpo + at, n - at, 16 << 20, PICTURE_PIXELS, &stop, &p) && p.w == 8 && abs(p.rgb[0] - 210) < 4);
    free(p.rgb);
    int shift = 0;
    CHECK(photo_shift(small_mpo, n, &shift) && shift == 46 && photo_shift(small_mpo + at, n - at, &shift) && shift == -12);
    CHECK(!photo_shift(small_jpg, sizeof(small_jpg), &shift) && !photo_shift(small_png, sizeof(small_png), &shift));
    uint8_t *mine = malloc(n);
    memcpy(mine, small_mpo, n);
    photo_anonymous(mine, n);
    int changed = 0;
    for (size_t i = 0; i < n; i++)
        changed += mine[i] != small_mpo[i];
    CHECK(changed == 8 && !memmem(mine, n, "\xDE\xAD\xBE\xEF", 4));
    free(mine);
    CHECK(!mpo_second(small_jpg, sizeof(small_jpg)) && !mpo_second(small_png, sizeof(small_png)) && !mpo_second(small_mpo, 0));
    for (int k = 0; k < 3; k++)
        for (size_t i = 1; i < n; i++)
        {
            size_t len = k ? n : i;
            uint8_t *copy = malloc(len);
            memcpy(copy, small_mpo, len);
            if (k)
                copy[i] = k == 1 ? 0xFF : copy[i] ^ 0x80;
            at = mpo_second(copy, len);
            CHECK(at < len);
            int shift = 0;
            photo_shift(copy, len, &shift);
            CHECK(shift > -200 && shift < 200);
            photo_anonymous(copy, len);
            free(copy);
        }
}

// What our camera makes must be readable by our viewer
static void test_camera(void)
{
    enum { W = 320, H = 240 };
    uint16_t *eye[2] = {malloc(W * H * 2), malloc(W * H * 2)};
    for (int to = -40; to <= 60; to += 50)
    {
        // Blocks of different grey. In the right eye all is moved by to, and 2 down
        for (int e = 0; e < 2; e++)
            for (int y = 0; y < H; y++)
                for (int x = 0; x < W; x++)
                {
                    unsigned u = (x - e * to + W) / 9, v = (y - e * 2 + H) / 7, g = (u * 7919 ^ v * 104729) * 2654435761u >> 27;
                    eye[e][y * W + x] = g << 11 | g << 6 | g;
                }
        int dx, dy, n, shift = 99;
        photo_align(eye[0], eye[1], W, H, &dx, &dy);
        CHECK(dx == to && dy == 2);
        uint8_t *f = photo_make(eye[0], eye[1], W, H, &n);
        size_t at = f ? mpo_second(f, n) : 0;
        CHECK(at > 100 && (int)at < n && photo_shift(f + at, n - at, &shift) && shift == -to * 43 / 100);
        for (int e = 0; e < 2 && at; e++)
        {
            bool stop = false;
            Picture p;
            CHECK(!picture_decode(f + at * e, n - at * e, 16 << 20, PICTURE_PIXELS, &stop, &p) && p.w == W && p.h == H);
            // The second one was moved up to match
            int64_t off = 0;
            for (int i = W * 10; i < W * (H - 10); i++)
                off += abs(p.rgb[i * 3 + 1] - ((eye[e][i + e * 2 * W] >> 5 & 63) << 2));
            CHECK(off / (W * (H - 20)) < 12);
            free(p.rgb);
        }
        free(f);
        f = photo_make(eye[0], NULL, W, H, &n);
        CHECK(f && !mpo_second(f, n) && is_jpeg(f, n));
        free(f);
    }
    free(eye[0]);
    free(eye[1]);
}

static void test_bmp(void)
{
    // Like a screenshot of Luma3DS: 24 bits, bottom row first, 64 bytes before the dots. The rows are padded to 4 bytes
    enum { BMP_W = 5, BMP_H = 3, BMP_ROW = 16, BMP_AT = 64 };
    uint8_t b[BMP_AT + BMP_ROW * BMP_H] = {'B', 'M'}, want[BMP_W * BMP_H * 3];
    b[10] = BMP_AT; b[14] = 40; b[18] = BMP_W; b[22] = BMP_H; b[26] = 1; b[28] = 24;
    for (int y = 0; y < BMP_H; y++)
        for (int x = 0; x < BMP_W; x++)
        {
            uint8_t *in = b + BMP_AT + (BMP_H - 1 - y) * BMP_ROW + x * 3, *o = want + (y * BMP_W + x) * 3;
            o[0] = in[2] = 10 + x * 40, o[1] = in[1] = y * 100, o[2] = in[0] = 200 - x;
        }
    int n = 0;
    bool stop = false;
    Picture p;
    uint8_t *png = bmp_to_png(b, sizeof(b), &n);
    CHECK(bmp_is(b, sizeof(b)) && png && is_png(png, n));
    CHECK(png && !picture_decode(png, n, 16 << 20, PICTURE_PIXELS, &stop, &p) && p.w == BMP_W && p.h == BMP_H && !memcmp(p.rgb, want, sizeof(want)));
    if (png) free(p.rgb);
    free(png);
    // Top row first
    uint8_t t[sizeof(b)];
    memcpy(t, b, sizeof(b));
    t[22] = (uint8_t)-BMP_H; t[23] = t[24] = t[25] = 0xFF;
    for (int y = 0; y < BMP_H; y++)
        memcpy(t + BMP_AT + y * BMP_ROW, b + BMP_AT + (BMP_H - 1 - y) * BMP_ROW, BMP_ROW);
    png = bmp_to_png(t, sizeof(t), &n);
    CHECK(png && !picture_decode(png, n, 16 << 20, PICTURE_PIXELS, &stop, &p) && !memcmp(p.rgb, want, sizeof(want)));
    if (png) free(p.rgb);
    free(png);
    // What we do not take: too short for its size, palettes, compression, and sizes that overflow
    CHECK(!bmp_to_png(b, sizeof(b) - 1, &n) && !bmp_to_png(b, 40, &n));
    memcpy(t, b, sizeof(b)); t[28] = 8; CHECK(!bmp_to_png(t, sizeof(t), &n));
    memcpy(t, b, sizeof(b)); t[30] = 1; CHECK(!bmp_to_png(t, sizeof(t), &n));
    memcpy(t, b, sizeof(b)); t[10] = 200; CHECK(!bmp_to_png(t, sizeof(t), &n));
    memcpy(t, b, sizeof(b)); t[21] = 0x7F; CHECK(!bmp_to_png(t, sizeof(t), &n));
    memcpy(t, b, sizeof(b)); t[25] = 0x80; t[22] = 0; CHECK(!bmp_to_png(t, sizeof(t), &n));
    memcpy(t, b, sizeof(b)); t[18] = 0; CHECK(!bmp_to_png(t, sizeof(t), &n));
    CHECK(!bmp_is((const uint8_t *)"\x89PNG and more than thirty bytes of it here", 40));
}

static void test_gif(void)
{
    int w, h;
    CHECK(gif_size(small_gif, sizeof(small_gif), &w, &h) && w == 4 && h == 2);
    Gif *g = gif_open(small_gif, sizeof(small_gif));
    CHECK(g != NULL);
    for (int round = 0; g && round < 2; round++)
    {
        CHECK(gif_next(g) == 50 && dot_is(g, 0, 0, 0xFF0000) && dot_is(g, 3, 1, 0xFF0000));
        CHECK(gif_next(g) == 200 && dot_is(g, 1, 1, 0x00FF00) && dot_is(g, 2, 0, 0xFF0000));
        CHECK(gif_next(g) == 300 && dot_is(g, 1, 1, 0xFF0000) && dot_is(g, 3, 1, 0x0000FF));
        CHECK(gif_next(g) == 0);
        gif_rewind(g);
    }
    gif_close(g);
    for (int k = 0; k < 2; k++)
        for (size_t i = 1; i < sizeof(small_gif); i++)
        {
            size_t n = k ? sizeof(small_gif) : i;
            uint8_t *copy = malloc(n);
            memcpy(copy, small_gif, n);
            if (k)
                copy[i] ^= 0xFF;
            g = gif_open(copy, n);
            for (int f = 0; g && f < 20 && gif_next(g); f++)
                ;
            gif_close(g);
            free(copy);
        }
    // 65535 x 65535 would not even fit into a 32-bit size
    uint8_t *copy = malloc(sizeof(small_gif));
    memcpy(copy, small_gif, sizeof(small_gif));
    memset(copy + 6, 0xFF, 4);
    CHECK(!gif_open(copy, sizeof(small_gif)));
    free(copy);

    Picture p;
    bool stop = false;
    CHECK(!picture_decode(small_gif, sizeof(small_gif), 16 << 20, PICTURE_PIXELS, &stop, &p) && p.w == 4 && p.moves);
    CHECK(p.rgb && p.rgb[0] == 0xFF && !p.rgb[1] && !p.alpha);
    free(p.rgb);

    copy = malloc(sizeof(see_gif));
    memcpy(copy, see_gif, sizeof(see_gif));
    g = gif_open(copy, sizeof(see_gif));
    CHECK(g && gif_next(g) && !gif_alpha(g)[0] && gif_alpha(g)[1] == 255 && dot_is(g, 1, 0, 0xFF0000) && dot_is(g, 0, 0, 0));
    CHECK(g && gif_next(g) && !gif_alpha(g)[1] && gif_alpha(g)[0] == 255 && dot_is(g, 1, 0, 0));    // cleared in between
    gif_close(g);
    CHECK(!picture_decode(copy, sizeof(see_gif), 16 << 20, PICTURE_PIXELS, &stop, &p) && p.alpha && !p.alpha[0] && p.alpha[1] == 255);
    free(p.rgb);
    free(copy);
}

// Otherwise variables of functions get fresh memory, and litter() has no effect
const char *__asan_default_options(void);
const char *__asan_default_options(void) { return "detect_stack_use_after_return=0"; }

// Leaves something behind for whoever forgets to set a variable
static __attribute__((noinline)) void litter(void)
{
    volatile uint8_t junk[60000];
    for (size_t i = 0; i < sizeof(junk); i++)
        junk[i] = 0x7B;
}

static void test_picture(void)
{
    static const char *const large = "The picture is too large for this console";
    size_t room = 16 << 20;
    bool stop = false;
    Picture p;
    CHECK(!picture_decode(small_jpg, sizeof(small_jpg), room, PICTURE_PIXELS, &stop, &p) && p.w == 8 && p.h == 16 && p.full_w == 8 && p.full_h == 16);
    if (p.rgb)
    {
        const uint8_t *top = p.rgb + (2 * 8 + 4) * 3, *low = p.rgb + (13 * 8 + 4) * 3;
        CHECK(!p.alpha && top[0] > 150 && top[2] < 60 && low[0] < 60 && low[2] > 150);
    }
    free(p.rgb);
    CHECK(!picture_decode(small_png, sizeof(small_png), room, PICTURE_PIXELS, &stop, &p) && p.w == 2 && p.h == 1);
    CHECK(p.rgb && !memcmp(p.rgb, "\x0A\x14\x1E\0\0\0", 6) && p.alpha && p.alpha[0] == 255 && !p.alpha[1]);
    free(p.rgb);

    // Cut off anywhere, or with any one byte changed, it must neither crash nor leak
    uint8_t *copy;
    for (int k = 0; k < 2; k++)
    {
        const uint8_t *from = k ? small_png : small_jpg;
        size_t n = k ? sizeof(small_png) : sizeof(small_jpg);
        for (size_t i = 1; i < n; i++)
        {
            copy = malloc(i);           // exact, so that reading past the end is noticed
            memcpy(copy, from, i);
            picture_decode(copy, i, room, PICTURE_PIXELS, &stop, &p);
            free(p.rgb);
            free(copy);
            copy = malloc(n);
            memcpy(copy, from, n);
            copy[i] ^= 0xFF;
            picture_decode(copy, n, room, PICTURE_PIXELS, &stop, &p);
            free(p.rgb);
            free(copy);
        }
    }
    CHECK(allowed == room - PICTURE_PIXELS * 4);

    // Over before it says how many colours it has
    litter();
    CHECK(picture_decode((const uint8_t *)"\xFF\xD8\xFF\xD9", 4, room, PICTURE_PIXELS, &stop, &p) && !p.rgb);

    // A tiny file that claims to be huge
    copy = malloc(sizeof(small_png));
    memcpy(copy, small_png, sizeof(small_png));
    copy[18] = copy[22] = 0x40;
    const char *why = picture_decode(copy, sizeof(small_png), room, PICTURE_PIXELS, &stop, &p);
    CHECK(why && !p.rgb);
    free(copy);
    why = picture_decode(small_jpg, sizeof(small_jpg), PICTURE_PIXELS * 4 + 100, PICTURE_PIXELS, &stop, &p); CHECK(why); EQ(why ? why : "", large);
    why = picture_decode(small_png, sizeof(small_png), PICTURE_PIXELS * 4 + 10, PICTURE_PIXELS, &stop, &p); CHECK(why); EQ(why ? why : "", large);
    stop = true;
    CHECK(picture_decode(small_jpg, sizeof(small_jpg), room, PICTURE_PIXELS, &stop, &p) && !p.rgb);
    CHECK(!strncmp(picture_check((const uint8_t *)"\n<!doctype html>", 16), "This link leads to a web page", 29));
    CHECK(!strncmp(picture_check((const uint8_t *)"RIFF1234WEBPVP8", 15), "This is a WebP", 14));
    CHECK(picture_check((const uint8_t *)"", 0) != NULL);
}

static char post_got[70000];
static int post_n;
static const char *post_answer;
static bool post_early;             // answers without waiting for the file

static void *post_server(void *arg)
{
    int c = accept(*(int *)arg, NULL, NULL), r, want = 1 << 30;
    post_n = 0;
    while (post_n < want && (r = read(c, post_got + post_n, sizeof(post_got) - 1 - post_n)) > 0)
    {
        post_got[post_n += r] = 0;
        char *end = strstr(post_got, "\r\n\r\n"), *len = strstr(post_got, "Content-Length: ");
        if (end && len)
            want = post_early ? 0 : end + 4 - post_got + atoi(len + 16);
    }
    if (write(c, post_answer, strlen(post_answer)) < 0)
        perror("post_server");
    close(c);
    return NULL;
}

static HttpInfo post(Server *s, const char *answer, bool early, char *where)
{
    int l = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t al = sizeof(a);
    bind(l, (void *)&a, sizeof(a)); listen(l, 1); getsockname(l, (void *)&a, &al);
    char host[60];
    snprintf(host, sizeof(host), "http://127.0.0.1:%d/uploads", ntohs(a.sin_port));
    share_offer(s, host);
    post_answer = answer;
    post_early = early;
    pthread_t t;
    pthread_create(&t, NULL, post_server, &l);
    Http *h = share_send(s, "my \"photo\"\r\nX: 1/\xC3\xA9.jpg", "image/jpeg", (const uint8_t *)big_body, 60000);
    const HttpInfo *i;
    while ((i = http_poll(h, NULL))->state == HTTP_BUSY)
        usleep(500);
    HttpInfo r = *i;
    char *u = http_location(h);
    snprintf(where, 300, "%s", u ? u : "");
    free(u);
    http_free(h);
    pthread_join(t, NULL);
    close(l);
    return r;
}

static void test_share(void)
{
    ServerConf c = {.name = (char *)"x", .host = (char *)"x", .sasl_user = (char *)"ann/net@ds", .sasl_pass = (char *)"p:w", .use_tls = true};
    Server *s = server_new(&c, NULL, NULL);
    char u[300], here[300];
    s->caps_ls = CAP_BOUNCER;
    CHECK(!share_host(s) && !share_host(NULL));
    share_offer(s, "http://a.org/uploads"); CHECK(!share_host(s));              // no password in the clear
    share_offer(s, "https://a.org/up\r\nX: 1"); CHECK(!share_host(s));
    share_offer(s, "ftp://a.org/"); CHECK(!share_host(s));
    share_offer(s, "https://a.org/uploads"); EQ(share_host(s), "https://a.org/uploads");
    Server *child = server_new(&c, s, "1");
    EQ(share_host(child), "https://a.org/uploads");
#define OURS(x) share_is_ours(x, strlen(x))
    CHECK(OURS("https://a.org/uploads/ann/1.jpg") && !OURS("https://a.org/uploadsx/1.jpg") && !OURS("https://b.org/uploads/1.jpg") && !OURS("https://a.org/uploads"));
    server_remove(child);

    c.use_tls = false;
    HttpInfo r = post(s, "HTTP/1.1 201 Created\r\nLocation: /uploads/ann/1-x.jpg\r\nContent-Length: 0\r\n\r\n", false, u);
    CHECK(r.state == HTTP_DONE && r.sent == 60000);
    snprintf(here, sizeof(here), "%s/ann/1-x.jpg", share_host(s)); EQ(u, here);
    const char *body = strstr(post_got, "\r\n\r\n") + 4;
    CHECK(!strncmp(post_got, "POST /uploads HTTP/1.1\r\n", 24) && !memcmp(body, big_body, 60000));
    CHECK(strstr(post_got, "\r\nAuthorization: Basic YW5uOnA6dw==\r\n"));                 // ann:p:w
    CHECK(strstr(post_got, "\r\nContent-Disposition: attachment; filename=\"my__photo___X:_1___.jpg\"\r\n"));
    CHECK(strstr(post_got, "\r\nContent-Type: image/jpeg\r\n"));
    r = post(s, "HTTP/1.1 201 Created\r\nLocation: https://b.org/1.jpg\r\n\r\n", false, u); CHECK(r.state == HTTP_DONE); EQ(u, "https://b.org/1.jpg");
    r = post(s, "HTTP/1.1 201 Created\r\n\r\n", false, u); CHECK(r.state == HTTP_FAILED);
    r = post(s, "HTTP/1.1 302 Found\r\nLocation: http://b.org/\r\n\r\n", false, u); CHECK(r.state == HTTP_FAILED);
    r = post(s, "HTTP/1.1 403 Forbidden\r\n\r\nno", false, u); EQ(r.error, "The server refused the login");
    r = post(s, "HTTP/1.1 413 Too Large\r\n\r\n", false, u); EQ(r.error, "The file is too large for the server");
    server_remove(s);
}

int main(void)
{
    signal(SIGPIPE, SIG_IGN);
    app_init();
    test_parse(); test_util();
    test_links(); test_public(); test_picture_links(); test_config(); test_buffer(); test_bounce(); test_config_options(); test_chanlist(); test_hash_version();
    test_http(); test_update(); test_keys(); test_dcc(); test_closed(); test_picture(); test_gif(); test_mpo(); test_camera(); test_bmp(); test_previews(); test_share();
    printf("%d checks, %d failures\n", checks, fails);
    return fails != 0;
}
