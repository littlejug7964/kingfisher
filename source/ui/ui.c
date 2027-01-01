// SPDX-License-Identifier: MIT
// Top screen: the conversation. Bottom screen: tabs with a keyboard, the
// buffer list, the user list and a menu.
#include "ui.h"
#include "../net/net.h"
#ifdef __NDS__
#include "../nds/wifi.h"
#else
#include "../ctr/screen.h"
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Sizes come from the console's screen and font; platform.h has the rest
#define FW       FONT_W(font_ui)
#define FH       FONT_H(font_ui)
#define COLS     ((BOT_W - 10) / FW)
#define LINE_H   (FH + 1)
#define CHIP_H   (FH + 3)
#define COMP_Y   (TAB_H + CHIP_H + 2)           // composer

static Tab  tab;
static Mode mode;
static bool dirty_top = true, dirty_bot = true;
static uint32_t seen_revision, frame;
static bool lid_closed;

// ---------------------------------------------------------------- composer

#define COMPOSE_MAX 900
#define HISTORY     12
static char text[COMPOSE_MAX + 1];
static int  cursor;
static char *sent[HISTORY];
static int  sent_at = -1;
static bool winding;            // Left and Right go through what was sent, not through the text
static char chips[4][40];
static int  nchips;
static int  page;               // 0 letters, 1 shifted, 2 symbols
static bool caps;               // stays shifted
static uint32_t shift_at;       // when Shift went down
static int  pressed = -1;       // key index held by the stylus

static int step_left(int c)
{
    if (c > 0)
        do c--; while (c > 0 && ((u8)text[c] & 0xC0) == 0x80);
    return c;
}

static int step_right(int c)
{
    if (text[c])
        do c++; while (((u8)text[c] & 0xC0) == 0x80);
    return c;
}

static int word_start(void)
{
    int s = cursor;
    while (s > 0 && text[s - 1] != ' ')
        s--;
    return s;
}

static void refresh_chips(void)
{
    nchips = 0;
    if (mode != MODE_NORMAL)
        return;
    char word[64];
    int s = word_start();
    if (cursor - s >= (int)sizeof(word))
        return;
    snprintf(word, sizeof(word), "%.*s", cursor - s, text + s);
    if (*word)
        nchips = app_complete(app.active, word, s == 0, chips, 4);
    if (nchips == 1 && !strcmp(chips[0], word))
        nchips = 0;
}

static void select_end(void)
{
    dirty_top |= chat_selecting();
    chat_select_end();
}

static void set_text(const char *t)
{
    str_copy(text, sizeof(text), t);
    cursor = strlen(text);
    winding = false;
    select_end();
    refresh_chips();
    dirty_bot = true;
}

static void insert(const char *t)
{
    int n = strlen(t), len = strlen(text);
    if (len + n > COMPOSE_MAX)
        return;
    memmove(text + cursor + n, text + cursor, len - cursor + 1);
    memcpy(text + cursor, t, n);
    cursor += n;
    winding = false;
    refresh_chips();
    dirty_bot = true;
    dirty_top |= mode == MODE_FORM;
    if (mode == MODE_NORMAL && text[0] != '/')
        app_typing(app.active, true);
}

// For Left on an empty line
static void remember(void)
{
    free(sent[HISTORY - 1]);
    memmove(sent + 1, sent, sizeof(*sent) * (HISTORY - 1));
    sent[0] = kf_strdup(text);
    sent_at = -1;
}

static void backspace(void)
{
    int p = step_left(cursor);
    memmove(text + p, text + cursor, strlen(text + cursor) + 1);
    cursor = p;
    winding = false;
    refresh_chips();
    dirty_bot = true;
    dirty_top |= mode == MODE_FORM;
}

// All of it. In the chat it can be brought back, like what was sent
static void wipe(void)
{
    if (!text[0])
        return;
    if (mode == MODE_NORMAL)
        remember();
    set_text("");
    dirty_bot = true;
    dirty_top |= mode == MODE_FORM;
}

static void complete(int i)
{
    if (i >= nchips)
        return;
    int s = word_start(), n = cursor - s;
    char pick[42];
    snprintf(pick, sizeof(pick), "%s%s", chips[i], chips[i][0] == '/' || strchr("#&", chips[i][0]) ? " " : "");
    memmove(text + s, text + cursor, strlen(text + cursor) + 1);
    cursor -= n;
    insert(pick);
    nchips = 0;
}

static bool can_show(PartKind kind, const char *url)
{
    return kind == PART_LINK && picture_can() && (str_ieqn(url, "http", 4) || str_ieqn(url, "www.", 4));
}

static void picture_show(const char *url);

// Puts what is picked in the conversation to use
static void select_use(bool second)
{
    static char part[COMPOSE_MAX + 1], t[COMPOSE_MAX + 1];
    PartKind kind;
    bool more;
    if (!chat_selected(&kind, part, sizeof(part), &more) || (second && kind != PART_NICK && !can_show(kind, part)))
        return;
    if (second && kind == PART_LINK)
    {
        picture_show(part);             // what is picked stays so for when it is closed
        return;
    }
    select_end();
    if (kind == PART_NICK && !second)
    {
        snprintf(t, sizeof(t), cursor ? "%s " : "%s: ", part);
        insert(t);
    }
    else if (kind == PART_NICK || kind == PART_CHANNEL)
    {
        snprintf(t, sizeof(t), kind == PART_NICK ? "/query %s" : "/join %s", part);
        app_input(app.active, t);
        dirty_top = dirty_bot = true;
    }
    else
    {
        for (char *p = part; *p; p++)
            if (*p == '\n')
                *p = ' ';
        // Someone else's "/quit" is text here, not a command
        int slash = !cursor && part[0] == '/', room = COMPOSE_MAX - (int)strlen(text) - slash;
        t[0] = '/';
        if (room <= 0)
            return;
        ui_plain(part, t + slash, room + 1);
        insert(t);
    }
}

static void go_chat(void) { tab = TAB_CHAT; dirty_bot = true; }

static void send_line(void)
{
    if (!text[0] || !app.active)
        return;
    remember();
    char line[COMPOSE_MAX + 1];
    strcpy(line, text);
    set_text("");
    page = caps;
    app.active->scroll = 0;
    app.active->divider = 0;
    app_typing(app.active, false);
    app_input(app.active, line);
    dirty_top = true;
}

static void recall(int dir)
{
    int n = sent_at + dir;
    if (n < -1 || n >= HISTORY || (n >= 0 && !sent[n]))
        return;
    sent_at = n;
    set_text(n < 0 ? "" : sent[n]);
}

// On an empty line there is nothing to move through, so earlier inputs come up
// until one is changed.
static void left_right(int dir)
{
    if (winding || !text[0])
    {
        if (!winding)
            sent_at = -1;
        recall(-dir);
        winding = true;
        return;
    }
    cursor = dir < 0 ? step_left(cursor) : step_right(cursor);
    refresh_chips();
    dirty_bot = true;
}

// ---------------------------------------------------------------- settings changed in the app

// Only what was toggled here goes into state.toml, so that edits to
// config.toml keep working for everything else.
enum { ST_THEME = 1, ST_FONT = 2, ST_SOUND = 4, ST_TIMES = 8, ST_JOINS = 16, ST_WIFI = 32, ST_WIDE = 64, ST_SIDE = 128, ST_NICKS = 256, ST_SCROLL = 512,
       ST_OPEN = 1024, ST_LED = 2048, ST_PREVIEW = 4096, ST_3D = 8192 };
static int changed;

static size_t quote(char *o, const char *s)
{
    char *p = o;
    *p++ = '"';
    for (; s && *s; s++)
    {
        if (*s == '"' || *s == '\\')
            *p++ = '\\';
        *p++ = *s;
    }
    *p++ = '"';
    *p = 0;
    return p - o;
}

static void save_state(int what)
{
    static char b[1100], q[2][200];
    const Config *c = &app.conf;
    int n = 0;
    changed |= what;
    n += sprintf(b + n, "# Written by " APP_NAME ". Overrides config.toml; delete to reset.\n");
    if (changed & ST_THEME)
    {
        quote(q[0], c->theme);
        n += sprintf(b + n, "theme = %s\n", q[0]);
    }
    n += sprintf(b + n, "[buffer]\n");
    if (changed & ST_FONT) n += sprintf(b + n, "font = \"%s\"\n", c->small_font ? "small" : "normal");
    if (changed & ST_TIMES) n += sprintf(b + n, "timestamps = %s\n", c->timestamps ? "true" : "false");
    if (changed & ST_JOINS) n += sprintf(b + n, "show_joins = %s\n", c->show_joins ? "true" : "false");
    if (changed & ST_SCROLL) n += sprintf(b + n, "scroll_topic = %s\n", c->scroll_topic ? "true" : "false");
    if (changed & ST_WIDE) n += sprintf(b + n, "wide = %s\n", c->wide ? "true" : "false");
    if (changed & ST_3D) n += sprintf(b + n, "interface_3d = %s\n", c->interface_3d ? "true" : "false");
    if (changed & ST_SIDE) n += sprintf(b + n, "sidebar = %s\n", c->sidebar ? "true" : "false");
    if (changed & ST_NICKS) n += sprintf(b + n, "nicklist = %s\n", c->nicklist ? "true" : "false");
    if (changed & ST_PREVIEW) n += sprintf(b + n, "[preview]\nimages = %s\n", c->previews ? "true" : "false");
    n += sprintf(b + n, "[notifications]\n");
    if (changed & ST_SOUND) n += sprintf(b + n, "sound = %s\n", c->sound ? "true" : "false");
    if (changed & ST_LED) n += sprintf(b + n, "led = \"%s\"\n", led_names[c->led]);
    if (changed & ST_OPEN) n += sprintf(b + n, "open_chat = %s\n", c->notify_open ? "true" : "false");
    if ((changed & ST_WIFI) && c->wifi_ssid)
    {
        quote(q[0], c->wifi_ssid);
        quote(q[1], c->wifi_password);
        n += sprintf(b + n, "[wifi]\nssid = %s\npassword = %s\n", q[0], q[1]);
    }
    storage_write("state.toml", b);
}

void ui_init(void)
{
    // Remember which settings an existing state.toml owns
    char *t = storage_read("state.toml");
    if (t)
    {
        if (strstr(t, "\ntheme =")) changed |= ST_THEME;
        if (strstr(t, "\nfont =")) changed |= ST_FONT;
        if (strstr(t, "\ntimestamps =")) changed |= ST_TIMES;
        if (strstr(t, "\nshow_joins =")) changed |= ST_JOINS;
        if (strstr(t, "\nscroll_topic =")) changed |= ST_SCROLL;
        if (strstr(t, "\nwide =")) changed |= ST_WIDE;
        if (strstr(t, "\ninterface_3d =")) changed |= ST_3D;
        if (strstr(t, "\nsidebar =")) changed |= ST_SIDE;
        if (strstr(t, "\nnicklist =")) changed |= ST_NICKS;
        if (strstr(t, "\nsound =")) changed |= ST_SOUND;
        if (strstr(t, "\nopen_chat =")) changed |= ST_OPEN;
        if (strstr(t, "\nled =")) changed |= ST_LED;
        if (strstr(t, "\nimages =")) changed |= ST_PREVIEW;
        if (strstr(t, "\n[wifi]")) changed |= ST_WIFI;
        free(t);
    }
    input_init();
}

// ---------------------------------------------------------------- sound

void ui_beep(void)
{
    if (app.conf.sound)
        beep_start();
}

bool plat_save(const char *name, const char *text) { return storage_write(name, text); }

static bool led_on;
static uint32_t led_until;              // 0: until the lid opens

static void light(int color, int ms)
{
    if (!color && !led_on)
        return;
    led_show(color);
    led_on = color;
    led_until = ms ? (plat_ticks_ms() + ms) | 1 : 0;
}

void plat_notify(void)
{
    ui_beep();
    if (lid_closed && app.conf.led)     // the speakers are off then
        light(app.conf.led, 0);
}

// ---------------------------------------------------------------- forms

static Field fields[10];
static int  nfields, field;
static char form_title[48], form_hint[120], form_error[64];
static void (*form_done)(void);
static char *edit_name;                 // server being replaced
static const char *form_ok = "Save";    // on the button
static Mode form_from;                  // where closing the form leads
static char saved_text[COMPOSE_MAX + 1];

static void form_field(const char *label, FieldType t, const char *v)
{
    Field *f = &fields[nfields++];
    f->label = label;
    f->type = t;
    str_copy(f->value, sizeof(f->value), v ? v : "");
}

static void form_load(void)
{
    set_text(fields[field].type == F_BOOL ? "" : fields[field].value);
    dirty_top = dirty_bot = true;
}

static void form_store(void)
{
    if (fields[field].type != F_BOOL)
        str_copy(fields[field].value, sizeof(fields[field].value), text);
}

static void form_open(const char *title, const char *hint, void (*done)(void))
{
    if (mode != MODE_FORM)
    {
        strcpy(saved_text, text);
        form_from = mode == MODE_LIST ? MODE_LIST : MODE_NORMAL;
    }
    str_copy(form_title, sizeof(form_title), title);
    str_copy(form_hint, sizeof(form_hint), hint);
    form_error[0] = 0;
    form_done = done;
    form_ok = "Save";
    field = 0;
    page = 0;
    caps = false;
    mode = MODE_FORM;
    form_load();
}

static void form_close(void)
{
    mode = form_from;
    memset(fields, 0, sizeof(fields));  // passwords
    nfields = 0;
    str_set(&edit_name, NULL);
    set_text(saved_text);
    dirty_top = dirty_bot = true;
}

static void form_move(int d)
{
    form_store();
    field = (field + d + nfields) % nfields;
    form_load();
}

static void form_toggle(void)
{
    if (fields[field].type == F_BOOL)
    {
        strcpy(fields[field].value, fields[field].value[0] == 'y' ? "no" : "yes");
        dirty_top = dirty_bot = true;
    }
}

static void form_submit(void)
{
    form_store();
    form_error[0] = 0;
    form_done();
    dirty_top = dirty_bot = true;
}

static bool yes(int i) { return fields[i].value[0] == 'y'; }

static bool rewrite_config(const char *remove, const ServerConf *add)
{
    char *old = storage_read("config.toml"), *a, *b;
    a = remove ? config_remove_server(old ? old : "", remove) : kf_strdup(old ? old : "");
    b = add ? config_append_server(a, add) : kf_strdup(a);
    bool ok = storage_write("config.toml", b);
    free(old);
    free(a);
    free(b);
    return ok;
}

static Server *root_of(Buffer *b)
{
    Server *s = b ? b->srv : NULL;
    return s && s->parent ? s->parent : s;
}

static void drop_server(const char *name)
{
    ServerConf *c = config_server(&app.conf, name, false);
    for (Server *s = app.servers; s; s = s->next)
        if (s->conf == c && !s->parent)
        {
            server_remove(s);
            break;
        }
    for (ServerConf **p = &app.conf.servers; *p; p = &(*p)->next)
        if (*p == c)
        {
            *p = c->next;
            serverconf_free(c);
            break;
        }
}

enum { FS_NAME, FS_HOST, FS_PORT, FS_TLS, FS_NICK, FS_USER, FS_PASS, FS_SASL, FS_CHAN };

static void server_done(void)
{
    const char *name = fields[FS_NAME].value;
    int port = atoi(fields[FS_PORT].value);
    int bad = !*name ? FS_NAME : !fields[FS_HOST].value[0] ? FS_HOST
            : port < 1 || port > 65535 ? FS_PORT : !fields[FS_NICK].value[0] ? FS_NICK : -1;
    if (bad >= 0)
    {
        snprintf(form_error, sizeof(form_error), "Please fill in: %s", fields[bad].label);
        field = bad;
        form_load();
        return;
    }
    if (config_server(&app.conf, name, false) && (!edit_name || strcmp(edit_name, name)))
    {
        str_copy(form_error, sizeof(form_error), "That name is already taken");
        field = FS_NAME;
        form_load();
        return;
    }
    // Settings this form does not show survive an edit
    ServerConf *old = edit_name ? config_server(&app.conf, edit_name, false) : NULL;
    char *on_connect = old && old->on_connect ? kf_strdup(old->on_connect) : NULL;
    char *realname = old && old->realname ? kf_strdup(old->realname) : NULL;
    bool invalid_ok = old && old->accept_invalid_certs, hist = !old || old->chathistory;
    bool autoconnect = !old || old->autoconnect;
    char remove[80] = "";
    if (edit_name)
    {
        str_copy(remove, sizeof(remove), edit_name);
        drop_server(edit_name);
    }

    ServerConf *c = config_server(&app.conf, name, true);
    c->port = port;
    c->use_tls = yes(FS_TLS);
    c->accept_invalid_certs = invalid_ok;
    c->chathistory = hist;
    c->autoconnect = autoconnect;
    c->on_connect = on_connect;
    c->realname = realname;
    str_set(&c->host, fields[FS_HOST].value);
    str_set(&c->nickname, fields[FS_NICK].value);
    const char *user = fields[FS_USER].value, *pass = fields[FS_PASS].value;
    if (*user)
        str_set(&c->username, user);
    if (*pass && yes(FS_SASL))
    {
        str_set(&c->sasl_user, *user ? user : c->nickname);
        str_set(&c->sasl_pass, pass);
    }
    else if (*pass)
        str_set(&c->password, pass);
    if (fields[FS_CHAN].value[0])
        str_set(&c->channels, fields[FS_CHAN].value);
    if (!rewrite_config(*remove ? remove : NULL, c))
        app_log(MSG_ERROR, "No writable SD card: this server is forgotten at power off");
    app_load_servers();
    for (Server *s = app.servers; s; s = s->next)
        if (s->conf == c)
            buffer_activate(s->buf);
    form_close();
    go_chat();
}

static void server_form(const ServerConf *c)
{
    char port[8];
    snprintf(port, sizeof(port), "%d", c ? c->port : 6697);
    nfields = 0;
    form_field("Name", F_TEXT, c ? c->name : "");
    form_field("Server", F_TEXT, c ? c->host : "");
    form_field("Port", F_NUMBER, port);
    form_field("Use TLS", F_BOOL, !c || c->use_tls ? "yes" : "no");
    form_field("Nickname", F_TEXT, c ? c->nickname : "");
    form_field("Username", F_TEXT, c ? (c->sasl_user ? c->sasl_user : c->username) : "");
    form_field("Password", F_SECRET, c ? (c->sasl_pass ? c->sasl_pass : c->password) : "");
    form_field("SASL login", F_BOOL, c && c->password && !c->sasl_pass ? "no" : "yes");
    form_field("Channels", F_TEXT, c ? c->channels : "");
    str_set(&edit_name, c ? c->name : NULL);
    form_open(c ? "Edit server" : "Add a server",
              "soju: your bouncer login. ZNC: user/network, SASL off.", server_done);
}

// ---------------------------------------------------------------- dialog

static char dlg_title[64], dlg_text[600], dlg_ok[16];
static void (*dlg_yes)(void), (*dlg_no)(void);
static const char *dlg_cancel;          // label; NULL: no way out but waiting
static uint32_t dlg_from;               // answers count from then on

static void dialog(const char *title, const char *body, const char *ok, void (*fyes)(void), void (*fno)(void))
{
    str_copy(dlg_title, sizeof(dlg_title), title);
    str_copy(dlg_text, sizeof(dlg_text), body);
    str_copy(dlg_ok, sizeof(dlg_ok), ok);
    dlg_yes = fyes;
    dlg_no = fno;
    dlg_cancel = "Cancel";
    dlg_from = plat_ticks_ms();
    mode = MODE_DIALOG;
    dirty_bot = true;
}

static void dialog_answer(bool ok)
{
    if ((ok ? !dlg_ok[0] : !dlg_cancel) || (int32_t)(plat_ticks_ms() - dlg_from) < 0)
        return;
    mode = MODE_NORMAL;
    dirty_top = dirty_bot = true;
    void (*f)(void) = ok ? dlg_yes : dlg_no;
    if (f)
        f();
}

// ---------------------------------------------------------------- picture

// The bottom screen looks like a dialog, the top one keeps the conversation until there is something to see
static PictureState pic_state;
static int pic_x, pic_y;                // stylus
static char pic_url[COMPOSE_MAX + 1];

// Choosing one from the SD card to share
static int gal_n, gal_at;               // gal_n: 0 unless choosing
static Http *sending;
static char send_note[140];             // why it did not work

static bool cam, cam_inside;            // cam: it is on
static int cam_flat = -1;               // -1: not asked for yet
static bool shot;                       // the picture shown was just taken
static CameraState cam_state;

static int credits;                     // the page, from 1. 0: something else is shown

static const char *const credit_pages[] = {
    "Kitten\nMuch loved, and much missed.\n\n\n"
    APP_NAME " " APP_VERSION "\nby littlejug7964 and Claude,\ntested by Kaiser Gummi\n\ngithub.com/littlejug7964/kingfisher",
    "With thanks to\n\n"
    "soju, the bouncer this was made for,\nby Simon Ser and contributors\n\n"
    "Halloy, whose ideas we follow\n"
#ifdef __3DS__
    "3dbrew.org, for how the 3DS works\n"
#endif
    "Ferra, for the default colours",
    "Inside this program\n\n"
#ifdef __3DS__
    "libctru (Zlib)\nMbed TLS (Apache-2.0)\nstb libraries by Sean Barrett (MIT)\n"
    "Iosevka by Belleve Invis (OFL 1.1)\n"
#else
    "BlocksDS, libnds, DSWiFi\n(Zlib, MIT and others)\nlwIP and picolibc (BSD)\nMbed TLS (Apache-2.0)\n"
#endif
    "Misc-fixed fonts (public domain)\nMozilla's certificates (MPL-2.0)",
#ifdef __3DS__
    "In the HOME Menu\n\nThe call of a common kingfisher,\nrecorded by Sebastien Wilmet (CC0),\nxeno-canto.org/761008",
#endif
};
#define CREDIT_PAGES (int)(sizeof(credit_pages) / sizeof(*credit_pages))

static void picture_say(const char *what)
{
    if (credits)
    {
        str_copy(dlg_text, sizeof(dlg_text), credit_pages[credits - 1]);
        str_copy(dlg_ok, sizeof(dlg_ok), credits < CREDIT_PAGES ? "More" : "Again");
        dirty_bot = true;
        return;
    }
    if (shot)
    {
        const char *host = share_host(app.active ? app.active->srv : NULL), *h = host ? strstr(host, "://") + 3 : "";
        snprintf(dlg_text, sizeof(dlg_text), "%s\nIt is on the SD card.\n\n%s\n\n%.*s%.*s", what, pic_url + 6, sending ? 0 : 99,
                 send_note[0] ? send_note : host ? "A: send to " : "To send photos, open a chat of a server that takes files.",
                 sending || send_note[0] ? 0 : (int)strcspn(h, "/"), h);
        utf8_sanitize(dlg_text);
        dirty_bot = true;
        return;
    }
    if (gal_n)
    {
        // Without "sdmc:/"
        const char *host = share_host(app.active ? app.active->srv : NULL), *h = host ? strstr(host, "://") + 3 : "";
        snprintf(dlg_text, sizeof(dlg_text), "%s\n%s%s\n\nPicture %d of %d\nLeft / Right: other pictures\nL / R: 10 further%s\n\n%.*s%.*s",
                 pic_url + 6, what, str_ieqn(pic_url + strlen(pic_url) - 4, ".bmp", 4) ? ", sent as PNG" : "", gal_at + 1, gal_n,
                 gallery_folders() > 1 ? "\nUp / Down: other folders" : "", sending ? 0 : 99, send_note[0] ? send_note : "A: send to ",
                 sending || send_note[0] ? 0 : (int)strcspn(h, "/"), h);
        utf8_sanitize(dlg_text);
        dirty_bot = true;
        return;
    }
    // A long address is cut, so that the state always fits
    snprintf(dlg_text, sizeof(dlg_text), "%s\n\n%.120s%s%s", what, pic_url, strlen(pic_url) > 120 ? "..." : "",
             pic_state != PICTURE_SHOWN ? "" : strstr(what, "in 3D") && !strstr(what, "other models")
             ? "\n\nLeft / Right: 3D focus (zoomed: move)\nL / R: zoom out / in\nX: save to the SD card"
             : "\n\nD-pad or stylus: move\nL / R: zoom out / in\nX: save to the SD card");
    utf8_sanitize(dlg_text);
    dirty_bot = true;
}

static void picture_show(const char *url)
{
    str_copy(pic_url, sizeof(pic_url), url);
    str_copy(dlg_title, sizeof(dlg_title), "Picture");
    dlg_ok[0] = 0;
    dlg_cancel = "Cancel";
    pic_state = PICTURE_LOADING;
    picture_say("Connecting...");
    picture_open(url);
    mode = MODE_PICTURE;
}

static void credits_show(void)
{
    credits = 1;
    picture_show(CREDITS);
    str_copy(dlg_title, sizeof(dlg_title), "Credits");
    dirty_top = true;
}

static void share_show(int at)
{
    gal_at = at < 0 ? gal_n - 1 : at >= gal_n ? 0 : at;
    send_note[0] = 0;
    picture_show(gallery_name(gal_at));
    str_copy(dlg_title, sizeof(dlg_title), "Share a picture");
    dirty_top = true;
}

#ifdef __3DS__
static void share_begin(void)
{
    gal_n = 0;
    if (!share_host(app.active ? app.active->srv : NULL))
        dialog("Share a picture", "This needs a server or bouncer that takes files. With soju, that is the file-upload setting. "
               "Open one of its chats first.", "", NULL, NULL);
    else if (!(gal_n = gallery_open()))
        dialog("Share a picture", "There are no pictures in the DCIM folder of the SD card.\n\nThe camera can keep them in the "
               "console's own memory. Its settings can change that, and copy those that are there.", "", NULL, NULL);
    else
        share_show(0);
    if (!gal_n)
        dlg_cancel = "Close";
}
#endif

static void camera_say(const char *why)
{
    str_copy(dlg_title, sizeof(dlg_title), "Camera");
    if (cam_state == CAMERA_FAILED)
        snprintf(dlg_text, sizeof(dlg_text), "%s", why ? why : "");
    else
        snprintf(dlg_text, sizeof(dlg_text), "%s\n\nA, L or R: take the photo\nY: %s camera\n%s",
                 cam_state == CAMERA_STARTING ? "Starting..." : cam_state == CAMERA_TAKING ? "Hold still, then it is saved..."
                 : cam_inside ? "Inner camera" : cam_flat ? "Outer camera" : "Outer cameras, in 3D",
                 cam_inside ? "outer" : "inner", cam_inside ? "" : cam_flat ? "X: turn 3D on" : "X: turn 3D off");
    str_copy(dlg_ok, sizeof(dlg_ok), cam_state == CAMERA_VIEW ? "Photo" : cam_state == CAMERA_FAILED ? "Try again" : "");
    dlg_cancel = cam_state == CAMERA_TAKING ? NULL : "Close";
    dirty_top = dirty_bot = true;
}

static void camera_show(void)
{
    if (cam_flat < 0)
        cam_flat = !camera_likes_3d();
    shot = false;
    send_note[0] = 0;
    picture_close();
    mode = MODE_PICTURE;
    cam = true;
    cam_state = CAMERA_STARTING;
    pic_state = PICTURE_SHOWN;          // so that nothing draws over it
    camera_open(cam_inside, !cam_flat);
    camera_say(NULL);
}

static void camera_frame(void)
{
    const char *why;
    bool redraw;
    CameraState now = camera_tick(&why, &redraw);
    dirty_top |= redraw;
    if (now == CAMERA_TAKEN)
    {
        cam = false;
        camera_close();
        shot = true;
        picture_show(camera_photo());
        str_copy(dlg_title, sizeof(dlg_title), "Your photo");
    }
    else if (now != cam_state)
    {
        cam_state = now;
        pic_state = now == CAMERA_FAILED ? PICTURE_FAILED : PICTURE_SHOWN;
        camera_say(why);
    }
}

static void share_go(void)
{
    const char *name = strrchr(pic_url, '/') + 1, *dot = strrchr(name, '.');
    int n;
    const u8 *file = picture_file(&n);
    if (!file || sending)
        return;
    // A 3D photo starts like any JPEG. Under that name everyone can see it, and we still find the second half
    char t[100];
    // And a BMP was made a PNG
    bool jpg = file[0] == 0xFF, png = file[0] == 0x89;
    snprintf(t, sizeof(t), "%.*s%s", (int)(dot - name) < 90 ? (int)(dot - name) : 90, name, jpg ? ".jpg" : png ? ".png" : dot);
    sending = share_send(app.active ? app.active->srv : NULL, t, jpg ? "image/jpeg" : file[0] == 'G' ? "image/gif" : "image/png", file, n);
    str_copy(send_note, sizeof(send_note), sending ? "" : "It could not be sent");
}

static void share_stop(void)
{
    http_free(sending);
    sending = NULL;
}

static void picture_leave(void)
{
    share_stop();
    credits = 0;
    if (gal_n)
        gallery_close();
    gal_n = 0;
    cam = shot = false;
    camera_close();
    picture_close();
    mode = MODE_NORMAL;
    dirty_top = dirty_bot = true;
}

static void picture_frame(void)
{
    if (cam)
    {
        camera_frame();
        return;
    }
    static char said[340];
    char t[340];
    bool redraw = false;
    if (sending)
    {
        const HttpInfo *i = http_poll(sending, NULL);
        int n;
        picture_file(&n);
        if (i->state == HTTP_DONE)
        {
            char *url = http_location(sending);
            bool ok = url && link_length(url) == (int)strlen(url) && strlen(url) < 400;
            if (ok)
            {
                picture_leave();
                go_chat();
                if (cursor && text[cursor - 1] != ' ')
                    insert(" ");
                insert(url);
            }
            else
                str_copy(send_note, sizeof(send_note), "The server gave no usable link");
            free(url);
            if (ok)
                return;
            share_stop();
        }
        else if (i->state == HTTP_FAILED)
        {
            snprintf(send_note, sizeof(send_note), "Not sent: %s", i->error);
            share_stop();
        }
    }
    PictureState now = picture_tick(t, sizeof(t), &redraw);
    dirty_top |= redraw;
    if (sending || send_note[0])
    {
        // What is said below the name changes with it
        int n;
        picture_file(&n);
        if (sending)
            snprintf(t, sizeof(t), "Sending: %d%%", n ? (int)((int64_t)http_poll(sending, NULL)->sent * 100 / n) : 0);
        else
            strcat(t, " ");
    }
    if (now == pic_state && !strcmp(t, said))
        return;
    dirty_top |= now != pic_state;
    pic_state = now;
    strcpy(said, t);
    dlg_cancel = sending || now == PICTURE_LOADING || now == PICTURE_DECODING ? "Cancel" : "Close";
    str_copy(dlg_ok, sizeof(dlg_ok), now != PICTURE_SHOWN || sending ? "" : shot ? (share_host(app.active ? app.active->srv : NULL) ? "Send" : "") : gal_n ? "Send" : "Zoom");
    if (shot && !strcmp(dlg_cancel, "Close"))
        dlg_cancel = "Camera";
    picture_say(t);
}

static void picture_buttons(u32 down, u32 rep, u32 held)
{
    if (credits)
    {
        int go = !!(down & (KEY_A | KEY_RIGHT)) - !!(down & KEY_LEFT);
        if (down & KEY_B)
            picture_leave();
        else if (go)
        {
            credits = (credits - 1 + go + CREDIT_PAGES) % CREDIT_PAGES + 1;
            picture_say("");
        }
        return;
    }
    if (cam)
    {
        if (cam_state == CAMERA_TAKING)
            return;
        if (down & KEY_B)
            picture_leave();
        else if (down & (KEY_Y | KEY_X) || (cam_state == CAMERA_FAILED && (down & KEY_A)))
        {
            if (down & KEY_Y)
                cam_inside = !cam_inside;
            else if ((down & KEY_X) && !cam_inside)
                cam_flat = !cam_flat;
            camera_show();
        }
        else if (down & (KEY_A | KEY_L | KEY_R))
            camera_shoot();
        return;
    }
    if (shot)
    {
        if ((down & KEY_B) && sending) share_stop();
        else if (down & KEY_B) camera_show();
        else if ((down & KEY_A) && dlg_ok[0]) share_go();
        return;
    }
    if (gal_n)
    {
        int go = !!(rep & KEY_RIGHT) - !!(rep & KEY_LEFT) + 10 * (!!(rep & KEY_R) - !!(rep & KEY_L));
        if ((down & KEY_B) && sending) share_stop();
        else if (down & KEY_B) picture_leave();
        else if ((down & (KEY_UP | KEY_DOWN)) && !sending) share_show(gallery_folder(gal_at, down & KEY_DOWN ? 1 : -1));
        else if (go && !sending) share_show(abs(go) > 1 && (gal_at + go < 0 || gal_at + go >= gal_n) ? (go < 0 ? 0 : gal_n - 1) : gal_at + go);
        else if (down & KEY_A) share_go();
        return;
    }
    int dx = !!(held & KEY_RIGHT) - !!(held & KEY_LEFT), dy = !!(held & KEY_DOWN) - !!(held & KEY_UP);
    if (down & KEY_B)
        picture_leave();
    else if (dx || dy)
        dirty_top |= picture_move(dx * 6, dy * 6);
    if (down & KEY_A) dirty_top |= picture_zoom(0);
    if (down & KEY_Y) dirty_top |= picture_behind();
    if (down & KEY_X) picture_save(pic_url);
    if (down & KEY_L) dirty_top |= picture_zoom(-1);
    if (down & KEY_R) dirty_top |= picture_zoom(1);
}

static void trust_yes(void)
{
    trust_add(trust_request.host, trust_request.port, trust_request.fingerprint);
    for (Server *s = app.servers; s; s = s->next)
        if (!strcmp(s->conf->host, trust_request.host) && s->conf->port == trust_request.port)
        {
            s->retries = 0;
            s->want = true;
            s->retry_at = plat_ticks_ms();
        }
    trust_request.pending = false;
}

static void trust_no(void)
{
    for (Server *s = app.servers; s; s = s->next)
        if (!strcmp(s->conf->host, trust_request.host) && s->conf->port == trust_request.port)
            s->want = false;
    trust_request.pending = false;
}

static void trust_ask(void)
{
    char t[480], fp[90];
    int o = 0;
    for (int i = 0; i < 64; i += 4)
        o += sprintf(fp + o, "%.4s%c", trust_request.fingerprint + i, (i / 4 + 1) % (COLS > 40 ? 8 : 4) == 0 ? '\n' : ' ');
    snprintf(t, sizeof(t), "%s:%d\nThis certificate was not accepted: %s.\n\nTrust it only if this SHA-256 fingerprint is right:\n%s",
             trust_request.host, trust_request.port, trust_request.reason, fp);
    dialog("Unknown certificate", t, "Trust it", trust_yes, trust_no);
}

// ---------------------------------------------------------------- files

static void file_yes(void) { dcc_answer(true); }
static void file_no(void) { dcc_answer(false); }

static void file_ask(void)
{
    char t[300], size[24];
    dcc_size(size, sizeof(size), dcc.size);
    dcc.asked = true;
    snprintf(t, sizeof(t), "%.30s wants to send you a file (%s):\n\n%s\n\nIt comes directly from %s, without encryption, and "
             "the sender sees your address. Only accept files you expect.", dcc.nick, size, dcc.name, dcc.host);
    dialog("Receive a file?", t, "Receive", file_yes, file_no);
    dlg_cancel = "Decline";
    dlg_from += 1000;                   // it comes unasked: the user may be busy typing
}

// ---------------------------------------------------------------- updates

static bool updating;

static void update_stop(void)
{
    updating = false;
    update_cancel();
}

static void update_begin(void)
{
    updating = true;
    update_download();
}

static void update_answer(void)
{
    char t[480];
    update.asked = false;
    if (update.state == UP_CURRENT)
        dialog("Updates", APP_NAME " " APP_VERSION " is the newest version.", "OK", NULL, NULL);
    else if (update.state == UP_FAILED)
    {
        snprintf(t, sizeof(t), "Could not look for updates: %s.", update.error);
        dialog("Updates", t, "OK", NULL, NULL);
    }
    else if (update.state == UP_AVAILABLE)
    {
        snprintf(t, sizeof(t), APP_NAME " %s is available, this is " APP_VERSION ".\n\n%s\n\n%s", update.version,
                 update.notes, update.can_install ? "Download and install it now?"
                 : "Get it from\ngithub.com/littlejug7964/kingfisher");
        dialog("Updates", t, update.can_install ? "Install" : "OK", update.can_install ? update_begin : NULL, NULL);
    }
}

// Runs every frame while a new version is being installed
static void update_frame(void)
{
    static int shown = -1;
    char t[300], title[40];
    if (!updating)
        return;
    snprintf(title, sizeof(title), "Updating to %s", update.version);
    if (update.state == UP_LOADING)
    {
        int percent = (int)((int64_t)update.got * 100 / update.size);
        if (percent == shown)
            return;
        shown = percent;
        snprintf(t, sizeof(t), "Downloading: %d%% of %d KB", percent, update.size / 1024);
        dialog(title, t, "", NULL, update_stop);
        return;
    }
    if (update.state == UP_LOADED && shown != -2)
    {
        // This has to be on screen before the console is busy for a while
        shown = -2;
        dialog(title, "Installing...\n\nPlease do not turn the console off.", "", NULL, NULL);
        dlg_cancel = NULL;
        return;
    }
    shown = -1;
    updating = false;
    const char *error = update.state == UP_LOADED ? plat_update_install() : update.error;
    update.state = UP_IDLE;
    if (error)
    {
        snprintf(t, sizeof(t), "The update did not work: %s.\n\nThis version is unchanged.", error);
        dialog("Updates", t, "OK", NULL, NULL);
        return;
    }
    snprintf(t, sizeof(t), APP_NAME " %s is installed. Quit and start it again to use it.", update.version);
    dialog("Updates", t, "Quit", plat_quit, NULL);
    dlg_cancel = "Later";
}

static char remove_name[80];
static void remove_yes(void)
{
    drop_server(remove_name);
    rewrite_config(remove_name, NULL);
}

// ---------------------------------------------------------------- lists

typedef struct { int scroll, sel; } List;
static List lists[4], wifi_list, chan_list;

static int list_count(void);
static void row_text(const Font *f, int x0, int y, int w, int h, int x, const char *s, Color c, int attr,
                     const char *right, Color rc);

#define INFO_H (LINE_H * 2 + 6)          // topic of the selected channel

static int list_rows(void) { return (BOT_H - TAB_H - FOOT_H - (mode == MODE_LIST ? INFO_H : 0)) / ROW_H; }

static List *cur_list(void) { return mode == MODE_LIST ? &chan_list : mode == MODE_WIFI ? &wifi_list : &lists[tab]; }

static void list_clamp(List *l, int n)
{
    if (l->sel >= n) l->sel = n - 1;
    if (l->sel < 0) l->sel = 0;
    int max = n - list_rows();
    if (l->scroll > max) l->scroll = max;
    if (l->scroll < 0) l->scroll = 0;
}

static void list_move(int d)
{
    List *l = cur_list();
    l->sel += d;
    list_clamp(l, list_count());
    if (l->sel < l->scroll) l->scroll = l->sel;
    if (l->sel >= l->scroll + list_rows()) l->scroll = l->sel - list_rows() + 1;
    dirty_bot = true;
}

static Buffer *nth_buffer(int n)
{
    Buffer *b = sidebar_next(NULL);
    while (b && n--)
        b = sidebar_next(b);
    return b;
}

static int buffer_index(Buffer *want)
{
    int i = 0;
    for (Buffer *b = sidebar_next(NULL); b; b = sidebar_next(b), i++)
        if (b == want)
            return i;
    return 0;
}

static void switch_buffer(Buffer *b)
{
    if (!b)
        return;
    buffer_activate(b);
    lists[TAB_USERS] = (List){0, 0};
    refresh_chips();
    dirty_top = dirty_bot = true;
}

// ---------------------------------------------------------------- menu

typedef enum
{
    M_ADD, M_EDIT, M_REMOVE, M_CONNECT,
#ifdef __NDS__
    M_WIFI,
#endif
#ifdef __3DS__
    M_CAMERA, M_SHARE, M_WIDE, M_3D, M_SIDE, M_NICKS, M_PREVIEW, M_LED,
#endif
    M_FONT, M_THEME, M_SOUND, M_OPEN, M_TIMES, M_JOINS, M_SCROLL,
    M_READALL, M_UPDATE, M_HELP, M_CREDITS, M_DIAG, M_COUNT
} MenuItem;

static void menu_label(int i, char *o, size_t n, const char **value)
{
    Server *r = root_of(app.active), *s = app.active ? app.active->srv : NULL;
    const Config *c = &app.conf;
    *value = "";
    switch (i)
    {
        case M_ADD: str_copy(o, n, "Add a server..."); break;
        case M_EDIT: snprintf(o, n, "Edit %s...", r ? r->conf->name : "server"); if (!r) *value = "-"; break;
        case M_REMOVE: snprintf(o, n, "Remove %s...", r ? r->conf->name : "server"); if (!r) *value = "-"; break;
        case M_CONNECT:
            snprintf(o, n, "%s %s", s && s->state != SRV_OFFLINE ? "Disconnect" : "Connect", s ? s->name : "");
            if (!s) *value = "-";
            break;
#ifdef __NDS__
        case M_WIFI: str_copy(o, n, "Wi-Fi networks..."); break;
#endif
#ifdef __3DS__
        case M_CAMERA: str_copy(o, n, "Take a photo..."); break;
        case M_SHARE: str_copy(o, n, "Share a picture..."); if (!share_host(s)) *value = "-"; break;
        case M_WIDE:
            str_copy(o, n, "800 pixel mode");
            *value = !ctr_can_wide ? "not on 2DS" : c->wide ? "on" : "off";
            break;
        case M_3D:
            str_copy(o, n, "3D interface");
            *value = !ctr_can_3d ? "not on 2DS" : c->interface_3d ? "on" : "off";
            break;
        case M_SIDE: str_copy(o, n, "Buffers on top screen"); *value = c->sidebar ? "on" : "off"; break;
        case M_NICKS: str_copy(o, n, "Users on top screen"); *value = c->nicklist ? "on" : "off"; break;
        case M_PREVIEW:
            str_copy(o, n, "Picture previews");
            *value = !c->previews ? "off" : c->preview_channels ? "in some chats" : "on";
            break;
        case M_LED: str_copy(o, n, "Light on mentions when closed"); *value = led_names[c->led]; break;
#endif
        case M_FONT: str_copy(o, n, "Text size"); *value = c->small_font ? "small" : "normal"; break;
        case M_THEME: str_copy(o, n, "Theme"); *value = c->theme; break;
        case M_SOUND: str_copy(o, n, "Sound on mentions"); *value = c->sound ? "on" : "off"; break;
        case M_OPEN: str_copy(o, n, "Also in the open chat"); *value = c->notify_open ? "on" : "off"; break;
        case M_TIMES: str_copy(o, n, "Timestamps"); *value = c->timestamps ? "on" : "off"; break;
        case M_SCROLL: str_copy(o, n, "Scroll long topics"); *value = c->scroll_topic ? "on" : "off"; break;
        case M_JOINS: str_copy(o, n, "Show joins and parts"); *value = c->show_joins ? "on" : "off"; break;
        case M_READALL: str_copy(o, n, "Mark everything as read"); break;
        case M_UPDATE:
            str_copy(o, n, "Updates");
            *value = update.state == UP_CHECKING ? "checking..." : update.state == UP_AVAILABLE ? update.version
                     : update.state == UP_CURRENT ? "up to date" : "";
            break;
        case M_HELP: str_copy(o, n, "Buttons and commands"); break;
        case M_CREDITS: str_copy(o, n, "Credits"); break;
        default: str_copy(o, n, "Diagnostics"); break;
    }
}

static const char help[] =
    "Up/Down: scroll the conversation\n"
    "L/R: previous/next buffer, Select: next unread\n"
    "X: buffers, Y: complete a name, Start: menu\n"
    "X, then Browse: find channels (Y searches)\n"
    "A: send, B: delete (with L: all of it),\n"
    "Left/Right: move the cursor,\n"
    "or on an empty line: what you sent before\n"
    "A on an empty line: pick names, text and links\n"
    "from the conversation with the D-pad\n"
#ifdef __3DS__
    "New 3DS: ZL users, ZR next unread, C-stick scrolls faster\n"
#endif
    "Close the lid: screens off, still connected";

#ifdef __3DS__
static void previews_yes(void)
{
    app.conf.previews = true;
    save_state(ST_PREVIEW);
}
#endif

static void menu_run(int i)
{
    Config *c = &app.conf;
    Server *r = root_of(app.active), *s = app.active ? app.active->srv : NULL;
    switch (i)
    {
        case M_ADD: server_form(NULL); return;
        case M_EDIT: if (r) server_form(r->conf); return;
        case M_REMOVE:
            if (r)
            {
                char t[200];
                str_copy(remove_name, sizeof(remove_name), r->conf->name);
                snprintf(t, sizeof(t), "%s and its login will be deleted from config.toml.", remove_name);
                dialog("Remove this server?", t, "Remove", remove_yes, NULL);
            }
            return;
        case M_CONNECT:
            if (s && s->state != SRV_OFFLINE) server_disconnect(s, NULL);
            else if (s) s->retries = 0, server_connect(s);
            break;
#ifdef __NDS__
        case M_WIFI: wifi_pick(); wifi_list = (List){0, 0}; mode = MODE_WIFI; break;
#endif
#ifdef __3DS__
        case M_CAMERA: camera_show(); return;
        case M_SHARE: share_begin(); return;
        case M_WIDE:
            if (ctr_can_wide)
            {
                c->wide = !c->wide;
                gfx_mode(c->wide);
                save_state(ST_WIDE);
            }
            break;
        case M_3D:
            if (!ctr_can_3d)
                break;
            c->interface_3d = !c->interface_3d;
            save_state(ST_3D);
            if (c->interface_3d && ctr_slider() <= 0)
            {
                dialog("3D interface", "It is on. Move the 3D slider up to see it.\n\nWith the slider down, the top screen "
                       "is as usual.", "", NULL, NULL);
                dlg_cancel = "Close";
            }
            break;
        case M_SIDE: c->sidebar = !c->sidebar; save_state(ST_SIDE); break;
        case M_NICKS: c->nicklist = !c->nicklist; save_state(ST_NICKS); break;
        case M_PREVIEW:
            if (!c->previews)
                dialog("Picture previews", "Pictures that people link to will load by themselves when they come on screen."
                       "\n\nWhoever keeps such a picture sees your IP address, so anyone who posts one can find it out. "
                       "config.toml can limit this to some channels.", "Turn on", previews_yes, NULL);
            else
            {
                c->previews = false;
                save_state(ST_PREVIEW);
            }
            break;
        case M_LED:
            if (!led_names[++c->led])
                c->led = 0;
            light(c->led, 4000);        // to see it
            save_state(ST_LED);
            break;
#endif
        case M_FONT: c->small_font = !c->small_font; save_state(ST_FONT); break;
        case M_THEME:
        {
            int n = 0;
            while (theme_names[n] && strcmp(theme_names[n], c->theme))
                n++;
            str_set(&c->theme, theme_names[n] && theme_names[n + 1] ? theme_names[n + 1] : theme_names[0]);
            theme_load();
            save_state(ST_THEME);
            break;
        }
        case M_SOUND: c->sound = !c->sound; save_state(ST_SOUND); ui_beep(); break;
        case M_OPEN: c->notify_open = !c->notify_open; save_state(ST_OPEN); break;
        case M_TIMES: c->timestamps = !c->timestamps; save_state(ST_TIMES); break;
        case M_SCROLL: c->scroll_topic = !c->scroll_topic; save_state(ST_SCROLL); break;
        case M_JOINS: c->show_joins = !c->show_joins; save_state(ST_JOINS); break;
        case M_READALL:
            for (Buffer *b = sidebar_next(NULL); b; b = sidebar_next(b))
                buffer_mark_read(b);
            break;
        case M_DIAG:
            storage_diagnose();
#ifdef __NDS__
            wifi_diagnose();
#endif
            switch_buffer(app.home);
            go_chat();
            break;
        case M_UPDATE:
            if (update.state == UP_AVAILABLE)
                update_answer();
            else
                update_check(true);
            break;
        case M_CREDITS: credits_show(); return;
        case M_HELP:
            buffer_add(app.active, MSG_INFO, 0, app_utc_ms(), "", "", help);
            app_input(app.active, "/help");
            go_chat();
            break;
    }
    dirty_top = dirty_bot = true;
}

#ifdef __NDS__
// ---------------------------------------------------------------- Wi-Fi picker

static Wifi_AccessPoint picked;

static void wifi_use(const char *name, const char *password)
{
    char n[33];
    str_copy(n, sizeof(n), name);
    str_set(&app.conf.wifi_ssid, n);
    str_set(&app.conf.wifi_password, password);
    save_state(ST_WIFI);
    wifi_join(&picked, n, password);
}

static bool wifi_ask_name;              // the form's first field is the name

static void wifi_form_done(void)
{
    char pw[70] = "", name[33];
    bool secured = picked.security_type != AP_SECURITY_OPEN, wep = picked.security_type == AP_SECURITY_WEP;
    str_copy(name, sizeof(name), wifi_ask_name ? fields[0].value : picked.ssid);
    if (!name[0])
    {
        str_copy(form_error, sizeof(form_error), "Please enter the network's name");
        field = 0;
        form_load();
        return;
    }
    if (secured)
    {
        str_copy(pw, sizeof(pw), fields[nfields - 1].value);
        int n = strlen(pw);
        if (wep ? n != 5 && n != 13 : n < 8 || n > 63)
        {
            str_copy(form_error, sizeof(form_error),
                     wep ? "WEP keys have 5 or 13 characters" : "WPA2 passwords have 8-63 characters");
            return;
        }
    }
    form_close();
    go_chat();
    wifi_use(name, pw);
    memset(pw, 0, sizeof(pw));
}

static void wifi_choose(int i)
{
    if (i >= Wifi_GetNumAP() || Wifi_GetAPData(i, &picked) != WIFI_RETURN_OK)
        return;
    if (!(picked.flags & WFLAG_APDATA_COMPATIBLE))
    {
        dialog("Not possible here", "This network uses security that this console, or DS mode, cannot do. "
               "A DS or DS Lite needs an open or WEP network; WPA2 needs a DSi or 3DS.", "OK", NULL, NULL);
        return;
    }
    mode = MODE_NORMAL;
    wifi_ask_name = wifi_ap_hidden(&picked);
    bool open = picked.security_type == AP_SECURITY_OPEN || (picked.flags & WFLAG_APDATA_CONFIG_IN_WFC);
    if (open && !wifi_ask_name)
    {
        wifi_use(picked.ssid, "");
        go_chat();
        return;
    }
    char title[48];
    nfields = 0;
    if (wifi_ask_name)
        form_field("Name", F_TEXT, "");
    if (!open)
        form_field("Password", F_SECRET, "");
    snprintf(title, sizeof(title), "Join %s", wifi_ask_name ? "a hidden network" : picked.ssid);
    form_open(title, wifi_ask_name ? "Exactly as set in the router, capitals included."
                                   : "Saved on the SD card in state.toml.", wifi_form_done);
}
#endif

// ---------------------------------------------------------------- channel list

static int chan_tapped;

static void chan_open(void)
{
    chan_tapped = -1;
    chan_list = (List){0, 0};
    mode = MODE_LIST;
    dirty_top = dirty_bot = true;
}

static void chan_search_done(void)
{
    char find[sizeof(chanlist.find)];
    str_copy(find, sizeof(find), fields[0].value);
    form_close();
    if (chanlist.srv)
        chanlist_ask(chanlist.srv, find);
    chan_open();
}

static void chan_search(void)
{
    if (!chanlist.srv)
        return;
    nfields = 0;
    form_field("Search", F_TEXT, chanlist.find);
    form_open("Search channels", "Part of a channel's name. Empty: all channels, busiest first.", chan_search_done);
    form_ok = "Search";
}

static void chan_join(void)
{
    if (chanlist.busy || !chanlist.srv || chan_list.sel >= chanlist.n)
        return;
    char t[100];
    snprintf(t, sizeof(t), "/join %s", chanlist.e[chan_list.sel]->name);
    Buffer *b = chanlist.srv->buf;
    mode = MODE_NORMAL;
    go_chat();
    app_input(b, t);
    dirty_top = true;
}

static void chan_row(int i, int y)
{
    const ChanEntry *c = chanlist.e[i];
    const Buffer *b = buffer_find(chanlist.srv, c->name);
    char n[16];
    snprintf(n, sizeof(n), "%d", c->users);
    row_text(font_ui, 0, y, BOT_W, ROW_H, 6, c->name, b && b->joined ? theme.accent : theme.text, 0, n, theme.dim);
}

static void chan_info(void)
{
    int y = BOT_H - FOOT_H - INFO_H;
    char t[200] = "", plain[200];
    Color c = theme.dim;
    gfx_fill(0, y, BOT_W, 1, theme.border);
    if (chanlist.error[0])
        str_copy(t, sizeof(t), chanlist.error), c = theme.error;
    else if (!chanlist.busy && chan_list.sel < chanlist.n)
    {
        const ChanEntry *e = chanlist.e[chan_list.sel];
        ui_plain(e->name + e->topic, plain, sizeof(plain));
        str_copy(t, sizeof(t), plain[0] ? plain : "No topic");
    }
    // Two lines: break the first at a space, the second is cut by gfx_text
    int cols = COLS - 1, i = 0, at = 0;
    uint32_t cp;
    for (int l, n = 0; n <= cols && (l = utf8_decode(t + i, &cp)) > 0; i += l, n++)
        if (cp == ' ' || n == cols)
            at = cp == ' ' || !at ? i : at;
    const char *rest = "";
    if (t[i])
    {
        rest = t + at + (t[at] == ' ');
        memmove(plain, rest, strlen(rest) + 1);
        rest = plain;
        t[at] = 0;
    }
    gfx_text(font_ui, 6, y + 4, BOT_W - 8, t, c, 0);
    gfx_text(font_ui, 6, y + 4 + LINE_H, BOT_W - 8, rest, c, 0);
}

static void chan_title(void)
{
    char t[100];
    const char *net = chanlist.srv ? chanlist.srv->name : "";
    if (chanlist.waiting)
    {
        int left = ((int32_t)(chanlist.at - plat_ticks_ms()) + 999) / 1000 + chanlist.nudges * 30;
        snprintf(t, sizeof(t), left > 0 ? "%s: asking in %d s" : "%s: asking...", net, left);
    }
    else if (chanlist.busy)
        snprintf(t, sizeof(t), "%s: loading... %d", net, chanlist.seen);
    else if (chanlist.find[0])
        snprintf(t, sizeof(t), "%s: %d with \"%s\"", net, chanlist.n, chanlist.find);
    else if (chanlist.cut)
        snprintf(t, sizeof(t), "%s: busiest %d", net, chanlist.n);
    else if (chanlist.over)
        snprintf(t, sizeof(t), "%s: over %d users", net, chanlist.over);
    else
        snprintf(t, sizeof(t), "%s: %d channels", net, chanlist.n);
    gfx_fill(0, 0, BOT_W, TAB_H, theme.surface);
    gfx_center(font_ui, 0, 3, BOT_W, t, theme.accent, AT_BOLD);
}

static int list_count(void)
{
    if (mode == MODE_LIST)
        return chanlist.busy ? 0 : chanlist.n;
#ifdef __NDS__
    if (mode == MODE_WIFI)
        return Wifi_GetNumAP();
#endif
    if (tab == TAB_BUFFERS)
    {
        int n = 0;
        for (Buffer *b = sidebar_next(NULL); b; b = sidebar_next(b))
            n++;
        return n;
    }
    if (tab == TAB_USERS)
        return app.active ? app.active->nmembers : 0;
    return tab == TAB_MENU ? M_COUNT : 0;
}

static void list_pick(int i)
{
    if (i < 0 || i >= list_count())
        return;
    cur_list()->sel = i;
    dirty_bot = true;
    if (mode == MODE_LIST)
    {
        // The first tap shows the topic, the second one joins
        if (chan_tapped == i)
            chan_join();
        chan_tapped = i;
        return;
    }
#ifdef __NDS__
    if (mode == MODE_WIFI)
    {
        wifi_choose(i);
        return;
    }
#endif
    if (tab == TAB_BUFFERS)
    {
        switch_buffer(nth_buffer(i));
        go_chat();
    }
    else if (tab == TAB_MENU)
        menu_run(i);
}

static void open_tab(Tab t)
{
    tab = tab == t ? TAB_CHAT : t;
    if (tab == TAB_BUFFERS)
    {
        lists[TAB_BUFFERS].sel = buffer_index(app.active);
        list_move(0);
    }
    dirty_bot = true;
}

// Footer buttons of the list tabs
static const char *const foot_buffers[] = {"Join", "Browse", "Message", "Close", NULL};
static const char *const foot_users[] = {"Mention", "Message", "Whois", NULL};
static const char *const foot_chan[] = {"Back", "Search", "Join", NULL};
static const char *const foot_wifi[] = {"Back", "Rescan", NULL};

static const char *const *footer(void)
{
    static const char *const none[] = {NULL};
    return mode == MODE_LIST ? foot_chan : mode == MODE_WIFI ? foot_wifi : tab == TAB_BUFFERS ? foot_buffers : tab == TAB_USERS ? foot_users : none;
}

static void footer_press(int i)
{
    char t[80];
    if (mode == MODE_LIST)
    {
        if (i == 0) mode = MODE_NORMAL, dirty_top = dirty_bot = true;
        else if (i == 1) chan_search();
        else chan_join();
        return;
    }
#ifdef __NDS__
    if (mode == MODE_WIFI)
    {
        if (i == 0)
        {
            mode = MODE_NORMAL;
            wifi_retry();
        }
        else
            wifi_pick();
        dirty_bot = true;
        return;
    }
#endif
    if (tab == TAB_BUFFERS)
    {
        // The highlighted one, which need not be the open one
        Buffer *b = nth_buffer(lists[TAB_BUFFERS].sel);
        if (!b)
            return;
        if (i == 3)
        {
            app_input(b, "/close");
            dirty_bot = true;
            return;
        }
        switch_buffer(b);
        if (i == 1)
        {
            // Not connected or no network: the answer is in the conversation
            go_chat();
            app_input(app.active, "/list");
        }
        else
        {
            go_chat();
            set_text(i ? "/query " : "/join #");
        }
    }
    else if (tab == TAB_USERS && app.active && lists[TAB_USERS].sel < app.active->nmembers)
    {
        const char *nick = app.active->members[lists[TAB_USERS].sel]->nick;
        snprintf(t, sizeof(t), i == 0 ? "%s: " : i == 1 ? "/query %s" : "/whois %s", nick);
        go_chat();
        if (i == 0)
        {
            if (cursor)
                t[strlen(t) - 2] = ' ', t[strlen(t) - 1] = 0;
            insert(t);
        }
        else
            app_input(app.active, t);
    }
}

// ---------------------------------------------------------------- keyboard

enum { K_SHIFT = 1, K_BACK, K_PAGE, K_ENTER };
#define CAPS_MS 1000            // Shift held this long: caps lock
typedef struct { s16 x, y, w; char ch; u8 special; } Key;
static Key keys[48];
static int nkeys, built_page = -1;
static bool wiped;

static void build_keys(void)
{
    static const char *const rows[3][3] = {
        {"qwertyuiop", "asdfghjkl'", "zxcvbnm"},
        {"QWERTYUIOP", "ASDFGHJKL\"", "ZXCVBNM"},
        {"!@#$%^&*()", "-_=+[]{}\\|", "~`;:\"<>"},
    };
    if (built_page == page)
        return;
    built_page = page;
    nkeys = 0;
    #define ADD(px, row, units10, c, sp) keys[nkeys++] = (Key){(px) * BOT_W / 100, KB_Y + (row) * KEY_H, \
        ((px) + (units10)) * BOT_W / 100 - (px) * BOT_W / 100, c, sp}
    for (int i = 0; i < 10; i++)
    {
        ADD(i * 10, 0, 10, "1234567890"[i], 0);
        ADD(i * 10, 1, 10, rows[page][0][i], 0);
        ADD(i * 10, 2, 10, rows[page][1][i], 0);
    }
    ADD(0, 3, 15, 0, K_SHIFT);
    for (int i = 0; i < 7; i++)
        ADD(15 + i * 10, 3, 10, rows[page][2][i], 0);
    ADD(85, 3, 15, 0, K_BACK);
    ADD(0, 4, 15, 0, K_PAGE);
    ADD(15, 4, 10, page == 2 ? '!' : '/', 0);
    ADD(25, 4, 10, page == 2 ? '&' : '#', 0);
    ADD(35, 4, 25, ' ', 0);
    ADD(60, 4, 10, page ? '?' : ',', 0);
    ADD(70, 4, 10, page ? '!' : '.', 0);
    ADD(80, 4, 20, 0, K_ENTER);
    #undef ADD
}

// Shift turns Del into Clear. Not with caps lock, where Del is needed too often
static bool clears(void) { return page == 1 && !caps && text[0]; }

static void enter_key(void)
{
    if (mode != MODE_FORM)
        send_line();
    else if (field == nfields - 1)
        form_submit();
    else
        form_move(1);
}

static void key_press(const Key *k)
{
    char s[2] = {k->ch, 0};
    switch (k->special)
    {
        case K_SHIFT:
            page = page == 1 ? 0 : 1;
            caps = false;
            shift_at = plat_ticks_ms();
            break;
        case K_PAGE: page = page == 2 ? caps : 2; break;
        case K_BACK:
            if (!clears())
                backspace();
            else
            {
                wipe();
                page = 0;
                wiped = true;           // this touch must not go on to delete
            }
            break;
        case K_ENTER: enter_key(); break;
        default:
            if (mode == MODE_FORM && fields[field].type == F_BOOL)
                form_toggle();
            else if (mode == MODE_FORM && fields[field].type == F_NUMBER && (k->ch < '0' || k->ch > '9'))
                break;
            else if (mode == MODE_FORM && strlen(text) >= sizeof(fields[0].value) - 1)
                break;
            else
                insert(s);
            if (page == 1 && !caps)
                page = 0;
    }
    dirty_bot = true;
}

// A raised key: lit top edge, a front that curves away below the label and a
// shadow under it. Held keys travel down onto their base.
static int draw_cap(int x, int y, int w, int h, Color c, bool down)
{
    const Color white = gfx_rgb(0xFFFFFF), black = gfx_rgb(0);
    int travel = down ? 2 : 0, base = 3 - travel, face = h - 3, flat = face - 5;
    // Must stand out from the gaps between keys, which are dark on dark themes
    bool dark = !theme.light;
    Color shade = gfx_mix(c, black, dark ? 6 : 4), low = gfx_mix(c, black, dark ? 2 : 1);
    y += travel;
    gfx_fill(x + 1, y, w - 2, 1, down ? low : gfx_mix(c, white, 3));
    gfx_fill(x, y + 1, w, flat, c);
    gfx_fill(x, y + 1 + flat, w, face - 1 - flat, low);
    gfx_fill(x, y + face, w, base - 1, shade);
    gfx_fill(x + 1, y + face + base - 1, w - 2, 1, shade);      // rounded corners
    return travel;
}

static void draw_key(int i)
{
    const Key *k = &keys[i];
    bool hot = i == pressed;
    Color bg = hot ? theme.accent : k->special || k->ch == ' ' ? theme.surface : theme.button;
    Color fg = hot ? theme.background : theme.text;
    if (k->special == K_ENTER && !hot && text[0])
        bg = theme.accent, fg = theme.background;
    if (k->special == K_SHIFT && page == 1)
        bg = theme.accent, fg = theme.background;
    bool down = hot || (k->special == K_SHIFT && page == 1);    // shift latches
    int sink = draw_cap(k->x + 1, k->y + 1, k->w - 2, KEY_H - 2, bg, down);
    char s[2] = {k->ch, 0};
    const char *l = k->special == K_SHIFT ? (page == 2 ? "abc" : caps ? "CAPS" : "Shift")
                  : k->special == K_PAGE ? (page == 2 ? "abc" : "?123")
                  : k->special == K_BACK ? (clears() ? "Clear" : "Del")
                  : k->special == K_ENTER ? (mode != MODE_FORM ? "Send" : field == nfields - 1 ? form_ok : "Next")
                  : s;
    gfx_center(font_ui, k->x, k->y + 1 + (KEY_H - 10 - FH + 3) / 2 + sink, k->w, l, fg, 0);
}

static int key_at(int x, int y)
{
    for (int i = 0; i < nkeys; i++)
        if (x >= keys[i].x && x < keys[i].x + keys[i].w && y >= keys[i].y && y < keys[i].y + KEY_H)
            return i;
    return -1;
}

// ---------------------------------------------------------------- drawing: bottom

static int form_chip_count(void) { return 4; }
static const char *form_chip(int i)
{
    const char *const c[] = {"Previous", "Next", form_ok, "Cancel"};
    return c[i];
}

static void draw_chips(void)
{
    int n = mode == MODE_FORM ? form_chip_count() : nchips;
    int y = TAB_H + 1;
    gfx_fill(0, y, BOT_W, CHIP_H, theme.background);
    if (!n)
    {
        char s[80] = "";
        Buffer *b = app.active;
        if (b && b->srv)
            snprintf(s, sizeof(s), "%s on %s", b->srv->nick, b->srv->name);
        else if (!app.conf.servers)
            str_copy(s, sizeof(s), "Start opens the menu to add a server");
        gfx_text(font_ui, 4, y + 2, BOT_W - 8, s, theme.dim, 0);
        return;
    }
    for (int i = 0; i < n; i++)
    {
        int x = i * BOT_W / n, w = BOT_W / n;
        gfx_fill(x + 1, y + 1, w - 2, CHIP_H - 2, theme.surface);
        const char *t = mode == MODE_FORM ? form_chip(i) : chips[i];
        gfx_center(font_ui, x + 3, y + 2, w - 6, t, i == 0 || mode == MODE_FORM ? theme.accent : theme.text, 0);
    }
}

static void draw_composer(void)
{
    int y = COMP_Y, h = KB_Y - y - 1;
    gfx_fill(0, y, BOT_W, h, theme.surface);
    gfx_frame(0, y, BOT_W, h, theme.border);
    static char shown[COMPOSE_MAX + 8];
    str_copy(shown, sizeof(shown), text);
    if (mode == MODE_FORM)
    {
        if (fields[field].type == F_BOOL)
        {
            gfx_text(font_ui, 5, y + 9, BOT_W - 10, yes(field) ? "yes   (tap any key to change)" : "no    (tap any key to change)",
                     theme.text, 0);
            return;
        }
        if (fields[field].type == F_SECRET)     // last character stays visible
            for (int i = 0; shown[i] && i < (int)strlen(text) - 1; i++)
                shown[i] = '*';
    }
    if (!text[0])
    {
        char p[80] = "";
        if (mode == MODE_FORM)
            str_copy(p, sizeof(p), fields[field].label);
        else if (app.active && app.active->type >= BUF_CHANNEL)
            snprintf(p, sizeof(p), "Message %s", app.active->name);
        else
            str_copy(p, sizeof(p), "/command");
        gfx_text(font_ui, 5, y + 3, BOT_W - 10, p, theme.dim, 0);
        gfx_fill(4, y + 3, 1, FH - 1, theme.accent);
        return;
    }
    // Two rows, following the cursor
    int cells = 0, at = 0, c = 0;
    uint32_t cp;
    for (const char *p = shown; *p; p += utf8_decode(p, &cp), cells++)
        if (p - shown == cursor)
            at = cells;
    if (cursor == (int)strlen(shown))
        at = cells;
    int first = at / COLS > 1 ? (at / COLS - 1) * COLS : 0;
    for (const char *p = shown; *p && c < first + COLS * 2; c++)
    {
        int n = utf8_decode(p, &cp);
        if (c >= first)
            gfx_glyph(font_ui, 5 + (c - first) % COLS * FW, y + 3 + (c - first) / COLS * LINE_H, cp, theme.text, 0);
        p += n;
    }
    gfx_fill(4 + (at - first) % COLS * FW, y + 3 + (at - first) / COLS * LINE_H, 1, FH - 1, theme.accent);
}

static void draw_tabs(void)
{
    static const char *const names[] = {"Chat", "Buffers", "Users", "Menu"};
    int unread = 0;
    bool hl = false;
    for (Buffer *b = sidebar_next(NULL); b; b = sidebar_next(b))
        if (b != app.active && b->type >= BUF_CHANNEL)
        {
            unread += b->unread || b->unread_hint;
            hl |= b->highlight;
        }
    gfx_fill(0, 0, BOT_W, TAB_H, theme.surface);
    for (int i = 0; i < 4; i++)
    {
        char t[20];
        str_copy(t, sizeof(t), names[i]);
        if (i == TAB_BUFFERS && unread)
            snprintf(t, sizeof(t), "Buffers %d", unread > 99 ? 99 : unread);
        bool on = (Tab)i == tab;
        if (on)
        {
            gfx_fill(i * BOT_W / 4, 0, BOT_W / 4, TAB_H, theme.background);
            gfx_fill(i * BOT_W / 4, 0, BOT_W / 4, 2, theme.accent);
        }
        gfx_center(font_ui, i * BOT_W / 4, 3, BOT_W / 4, t,
                   i == TAB_BUFFERS && hl ? theme.highlight : on ? theme.accent : theme.dim, 0);
    }
}

static void row_text(const Font *f, int x0, int y, int w, int h, int x, const char *s, Color c, int attr,
                     const char *right, Color rc)
{
    int rw = right && *right ? gfx_width(f, right) + 8 : 0;
    y += (h - FONT_H(f) + 1) / 2;
    gfx_text(f, x0 + x, y, w - 6 - x - rw, s, c, attr);
    if (rw)
        gfx_text(f, x0 + w - rw, y, rw, right, rc, 0);
}

void ui_buffer_row(const Font *f, int x0, int y, int w, int h, Buffer *b)
{
    char r[24] = "";
    Color c = theme.dim, rc = theme.dim;
    int x = 2 + FONT_W(f) * 2, attr = 0;
    if (b == app.active)
    {
        gfx_fill(x0, y, 3, h, theme.accent);
        c = theme.text;
    }
    if (b->type <= BUF_SERVER)
    {
        const Server *s = b->srv;
        x = 4 + (s && s->parent ? 4 : 0);
        attr = AT_BOLD;
        c = theme.accent;
        if (s && s->state != SRV_ONLINE)
        {
            str_copy(r, sizeof(r), s->state == SRV_OFFLINE ? "offline" : "...");
            c = theme.dim;
            rc = s->state == SRV_OFFLINE ? theme.error : theme.dim;
        }
        else if (s && s->upstream && strcmp(s->upstream, "connected"))
        {
            str_copy(r, sizeof(r), s->upstream);
            rc = theme.error;
        }
    }
    else
    {
        // Not when the server is away, which its own row says, nor in a narrow panel
        if (b->type == BUF_CHANNEL && !b->joined && b->srv->state == SRV_ONLINE && w >= FONT_W(f) * 24)
            str_copy(r, sizeof(r), "not joined");
        else if (b->unread)
            snprintf(r, sizeof(r), "%d", b->unread);
        else if (b->unread_hint)
            str_copy(r, sizeof(r), "\xE2\x80\xA2");
        if (b->unread || b->unread_hint)
            c = rc = b->highlight ? theme.highlight : theme.text;
    }
    row_text(f, x0, y, w, h, x, b->name, c, attr, r, rc);
}

static void draw_list(void)
{
    int n = list_count(), rows = list_rows();
    List *l = cur_list();
    list_clamp(l, n);
    gfx_fill(0, TAB_H, BOT_W, BOT_H - TAB_H, theme.background);
    if (!n)
        gfx_center(font_ui, 0, BOT_H * 5 / 12, BOT_W,
                   mode == MODE_LIST ? chanlist.waiting ? "Giving the network a moment" : chanlist.busy ? "This can take a while" : "No channels found"
                   : mode == MODE_WIFI ? "Searching..." : tab == TAB_USERS && app.active && app.active->type == BUF_CHANNEL
                   ? "Loading the user list..." : "Only channels have a user list", theme.dim, 0);
    if (mode == MODE_LIST)
        chan_info();
    Buffer *b = tab == TAB_BUFFERS ? nth_buffer(l->scroll) : NULL;
    for (int i = l->scroll; i < n && i < l->scroll + rows; i++)
    {
        int y = TAB_H + (i - l->scroll) * ROW_H;
        if (i == l->sel)
            gfx_fill(0, y, BOT_W, ROW_H, theme.surface);
        char t[80];
        const char *v;
        if (mode == MODE_LIST)
        {
            chan_row(i, y);
            continue;
        }
#ifdef __NDS__
        if (mode == MODE_WIFI)
        {
            Wifi_AccessPoint ap;
            if (Wifi_GetAPData(i, &ap) != WIFI_RETURN_OK)
                continue;
            snprintf(t, sizeof(t), "%s%s %.*s", Wifi_ApSecurityTypeString(ap.security_type),
                     ap.flags & WFLAG_APDATA_CONFIG_IN_WFC ? " saved" : "", wifi_ap_strength(&ap), "|||");
            row_text(font_ui, 0, y, BOT_W, ROW_H, 6, wifi_ap_hidden(&ap) ? "(hidden)" : ap.ssid,
                     ap.flags & WFLAG_APDATA_COMPATIBLE ? theme.text : theme.dim, 0, t, theme.dim);
        }
        else
#endif
        if (tab == TAB_BUFFERS)
        {
            ui_buffer_row(font_ui, 0, y, BOT_W, ROW_H, b);
            b = sidebar_next(b);
        }
        else if (tab == TAB_USERS)
        {
            Member *m = app.active->members[i];
            char p[2] = {m->prefix, 0};
            gfx_text(font_ui, 6, y + (ROW_H - FH + 1) / 2, FW, p, theme.accent, 0);
            row_text(font_ui, 0, y, BOT_W, ROW_H, 8 + FW, m->nick, m->away ? theme.dim : nick_color(m->nick), 0, m->away ? "away" : "", theme.dim);
        }
        else
        {
            menu_label(i, t, sizeof(t), &v);
            bool off = !strcmp(v, "-");
            row_text(font_ui, 0, y, BOT_W, ROW_H, 6, t, off ? theme.dim : theme.text, 0, off ? "" : v, theme.accent);
        }
    }
    if (n > rows)
    {
        int h = rows * ROW_H, bar = h * rows / n;
        gfx_fill(BOT_W - 2, TAB_H + (h - bar) * l->scroll / (n - rows), 2, bar < 4 ? 4 : bar, theme.border);
    }
    int nf = 0;
    const char *const *f = footer();
    while (f[nf])
        nf++;
    for (int i = 0; i < nf; i++)
    {
        int x = i * BOT_W / nf, w = BOT_W / nf;
        gfx_fill(x + 1, BOT_H - FOOT_H + 1, w - 2, FOOT_H - 2, theme.button);
        gfx_center(font_ui, x, BOT_H - FOOT_H + (FOOT_H - FH) / 2, w, f[i], theme.text, 0);
    }
    if (tab == TAB_MENU && mode == MODE_NORMAL)
        gfx_center(font_ui, 0, BOT_H - FOOT_H + (FOOT_H - FH) / 2, BOT_W, APP_NAME " " APP_VERSION, theme.dim, 0);
}

void ui_wrapped(const Font *f, int x, int y, int cols, const char *s, Color c)
{
    while (*s)
    {
        int n = 0, brk = 0;
        while (s[n] && s[n] != '\n' && n < cols)
        {
            if (s[n] == ' ')
                brk = n;
            n++;
        }
        if (s[n] && s[n] != '\n' && s[n] != ' ' && brk)
            n = brk;
        char line[128];
        snprintf(line, sizeof(line), "%.*s", n, s);
        gfx_text(f, x, y, cols * FONT_W(f), line, c, 0);
        y += FONT_H(f) + 1;
        s += n;
        if (*s == ' ' || *s == '\n')
            s++;
    }
}

static void draw_dialog(void)
{
    int y = BOT_H - 30, w = BOT_W / 2 - 10, x2 = BOT_W / 2 + 4, ty = y + (24 - FH) / 2;
    gfx_fill(0, 0, BOT_W, BOT_H, theme.background);
    gfx_fill(0, 0, BOT_W, TAB_H + 1, theme.surface);
    gfx_center(font_ui, 0, 3, BOT_W, dlg_title, theme.accent, AT_BOLD);
    ui_wrapped(font_ui, 6, TAB_H + 7, COLS - 1, dlg_text, theme.text);
    char t[24];
    if (dlg_cancel)
    {
        snprintf(t, sizeof(t), "B  %s", dlg_cancel);
        gfx_fill(6, y, w, 24, theme.button);
        gfx_center(font_ui, 6, ty, w, t, theme.text, 0);
    }
    if (dlg_ok[0])
    {
        snprintf(t, sizeof(t), "A  %s", dlg_ok);
        gfx_fill(x2, y, w, 24, theme.accent);
        gfx_center(font_ui, x2, ty, w, t, theme.background, 0);
    }
}

static void draw_bottom(void)
{
    gfx_target(1);
    if (mode == MODE_DIALOG || mode == MODE_PICTURE)
        draw_dialog();
    else if (mode == MODE_FORM || (mode == MODE_NORMAL && tab == TAB_CHAT))
    {
        gfx_fill(0, 0, BOT_W, BOT_H, theme.background);
        if (mode == MODE_FORM)
        {
            gfx_fill(0, 0, BOT_W, TAB_H, theme.surface);
            gfx_center(font_ui, 0, 3, BOT_W, fields[field].label, theme.accent, AT_BOLD);
        }
        else
            draw_tabs();
        draw_chips();
        draw_composer();
        build_keys();
        for (int i = 0; i < nkeys; i++)
            draw_key(i);
    }
    else
    {
        draw_list();
        if (mode == MODE_LIST)
            chan_title();
        else if (mode == MODE_WIFI)
        {
            gfx_fill(0, 0, BOT_W, TAB_H, theme.surface);
            gfx_center(font_ui, 0, 3, BOT_W, "Wi-Fi networks", theme.accent, AT_BOLD);
        }
        else
            draw_tabs();
    }
    gfx_present(1);
}

// ---------------------------------------------------------------- for the top screen

void ui_view(UiView *v)
{
    *v = (UiView){mode, fields, nfields, field, text, form_title, form_hint, form_error};
}

void ui_dirty(void) { dirty_top = dirty_bot = true; }

void ui_topic(const Buffer *b, char *out, size_t size) { ui_plain(b->topic ? b->topic : "", out, size); }

void ui_plain(const char *in, char *out, size_t size)
{
    // Formatting codes make no sense in one short line
    size_t o = 0;
    for (const char *p = in; *p && o < size - 1; p++)
    {
        if ((u8)*p == 3)
            while ((p[1] >= '0' && p[1] <= '9') || p[1] == ',')
                p++;
        else if ((u8)*p >= 32)
            out[o++] = *p;
    }
    out[o] = 0;
    utf8_sanitize(out);
}

bool ui_status(Buffer *b, char *t, size_t size, Color *c)
{
    bool bad = false;
    PartKind kind;
    bool more;
    *c = theme.dim;
    t[0] = 0;
    if (chat_selected(&kind, t, size, &more))
    {
        static const char *const use[] = {"A: mention  Y: chat", "A: copy text", "A: copy link", "A: open channel"};
        bool show = can_show(kind, t);
        snprintf(t, size, "%s%s%s  B: back", use[kind], show ? "  Y: show picture" : "", more ? "  Left/Right: more" : "");
        *c = theme.accent;
    }
    else if (link_text(t, size, &bad))
        *c = bad ? theme.error : theme.highlight;
    else if (b && b->srv && b->srv->state != SRV_ONLINE)
    {
        const char *d = "";
        Server *s = b->srv;
        NetState n = s->conn ? net_state(s->conn, &d) : NET_CLOSED;
        if (s->state == SRV_OFFLINE && s->want && s->parent && s->parent->state != SRV_ONLINE)
            str_copy(t, size, "Waiting for the bouncer");
        else if (s->state == SRV_OFFLINE && s->want && (int32_t)(s->retry_at - plat_ticks_ms()) > 0)
            snprintf(t, size, "Offline, next try in %ds", (int)(s->retry_at - plat_ticks_ms()) / 1000 + 1);
        else
            str_copy(t, size, s->state == SRV_OFFLINE ? (s->want ? "Waiting to connect" : "Offline")
                     : n == NET_SECURING ? "Setting up encryption, takes a moment" : n == NET_CONNECTING ? "Connecting" : "Logging in");
        *c = theme.highlight;
    }
    else if (dcc.state == DCC_RUNNING)
    {
        char of[24];
        dcc_size(of, sizeof(of), dcc.size ? dcc.size : dcc.got);
        *c = theme.accent;
        if (dcc.size)
            snprintf(t, size, "%.18s: %d%% of %s, %d KB/s", dcc.name, (int)(dcc.got * 100 / dcc.size), of, dcc.rate / 1024);
        else
            snprintf(t, size, "%.18s: %s, %d KB/s", dcc.name, dcc.got ? of : "0 KB", dcc.rate / 1024);
        utf8_sanitize(t);
    }
    else if (b && b->hist_req)
        str_copy(t, size, "Loading history");
    else if (b && b->typing[0][0] + b->typing[1][0] + b->typing[2][0])
    {
        int n = 0;
        for (int i = 0; i < 3; i++)
            if (b->typing[i][0])
                n += snprintf(t + n, size - n, "%s%s", n ? ", " : "", b->typing[i]);
        snprintf(t + n, size - n, strchr(t, ',') ? " are typing" : " is typing");
    }
    else if (b && b->srv && b->srv->away)
        str_copy(t, size, "You are marked as away");
    return t[0] != 0;
}

// ---------------------------------------------------------------- input

static int touch_x, touch_y, touch_y0, scroll0;
static bool dragging, touch_live;
static KeyState input;

static void touch_down(int x, int y)
{
    touch_live = true;
    dragging = false;
    touch_y0 = y;
    pressed = -1;
    wiped = false;
    pic_x = x;
    pic_y = y;
    if (mode == MODE_DIALOG || mode == MODE_PICTURE)
        return;
    bool board = mode == MODE_FORM || (mode == MODE_NORMAL && tab == TAB_CHAT);
    if (board && y >= KB_Y)
    {
        build_keys();
        pressed = key_at(x, y);
        select_end();
        if (pressed >= 0)
            key_press(&keys[pressed]);
        return;
    }
    if (mode == MODE_NORMAL && y < TAB_H)
    {
        open_tab((Tab)(x * 4 / BOT_W));
        touch_live = false;
        return;
    }
    if (!board)
        scroll0 = cur_list()->scroll;
}

static void touch_held(int x, int y)
{
    if (mode == MODE_PICTURE)
    {
        dragging |= abs(x - pic_x) + abs(y - pic_y) > 4;
        if (dragging && !gal_n && !credits && !cam && !shot)
        {
            dirty_top |= picture_move(pic_x - x, pic_y - y);
            pic_x = x;
            pic_y = y;
        }
        return;
    }
    if (pressed >= 0)
    {
        if (keys[pressed].special == K_BACK && !wiped && (input.repeat & KEY_TOUCH) && key_at(x, y) == pressed)
            backspace();
        if (keys[pressed].special == K_SHIFT && !caps && plat_ticks_ms() - shift_at >= CAPS_MS)
        {
            caps = true;
            page = 1;
            dirty_bot = true;
        }
        return;
    }
    if (mode == MODE_DIALOG || mode == MODE_FORM || (mode == MODE_NORMAL && tab == TAB_CHAT))
        return;
    if (abs(y - touch_y0) > 5)
        dragging = true;
    if (dragging)
    {
        List *l = cur_list();
        int s = scroll0 - (y - touch_y0) / ROW_H;
        if (s != l->scroll)
        {
            l->scroll = s;
            list_clamp(l, list_count());
            dirty_bot = true;
        }
    }
}

static void touch_up(int x, int y)
{
    if (pressed >= 0)
    {
        pressed = -1;
        dirty_bot = true;
        return;
    }
    if (dragging)
        return;
    if (mode == MODE_DIALOG)
    {
        if (y >= BOT_H - 32)
            dialog_answer(x >= BOT_W / 2);
        return;
    }
    if (mode == MODE_PICTURE)
    {
        if (y >= BOT_H - 32)
            picture_buttons(x >= BOT_W / 2 ? KEY_A : KEY_B, 0, 0);
        return;
    }
    bool listing = mode == MODE_WIFI || mode == MODE_LIST;
    if (mode == MODE_FORM || tab == TAB_CHAT)
    {
        if (!listing && y >= TAB_H && y < COMP_Y - 1)
        {
            int n = mode == MODE_FORM ? form_chip_count() : nchips;
            if (!n)
                return;
            int i = x * n / BOT_W;
            if (mode == MODE_NORMAL)
                complete(i);
            else if (i == 0) form_move(-1);
            else if (i == 1) form_move(1);
            else if (i == 2) form_submit();
            else form_close();
            return;
        }
        if (!listing)
        {
            if (y >= COMP_Y && y < KB_Y && (int)strlen(text) <= COLS * 2)
            {
                int cell = (x - 5 + FW / 2) / FW + (y >= COMP_Y + LINE_H + 2 ? COLS : 0), c = 0;
                while (cell-- > 0 && text[c])
                    c = step_right(c);
                cursor = c;
                winding = false;
                refresh_chips();
                dirty_bot = true;
            }
            return;
        }
    }
    if (y >= BOT_H - FOOT_H)
    {
        int n = 0;
        while (footer()[n])
            n++;
        if (n)
            footer_press(x * n / BOT_W);
        return;
    }
    if (y >= TAB_H && (y - TAB_H) / ROW_H < list_rows())
        list_pick(cur_list()->scroll + (y - TAB_H) / ROW_H);
}

static void buttons(u32 down, u32 rep, u32 held)
{
    if (mode == MODE_DIALOG)
    {
        if (down & KEY_A) dialog_answer(true);
        else if (down & KEY_B) dialog_answer(false);
        return;
    }
    if (mode == MODE_PICTURE)
    {
        picture_buttons(down, rep, held);
        return;
    }
    if (mode == MODE_FORM)
    {
        if (rep & KEY_UP) form_move(-1);
        if (rep & KEY_DOWN) form_move(1);
        if (rep & KEY_LEFT) cursor = step_left(cursor), dirty_bot = true;
        if (rep & KEY_RIGHT) cursor = step_right(cursor), dirty_bot = true;
        if (down & KEY_A) { if (fields[field].type == F_BOOL) form_toggle(); else enter_key(); }
        else if (rep & KEY_B) backspace();
        else if (down & KEY_START) form_submit();
        else if (down & KEY_SELECT) form_close();
        return;
    }
    bool list = mode == MODE_WIFI || mode == MODE_LIST || tab != TAB_CHAT;
    if (mode == MODE_NORMAL)
    {
        // L acts at once, like R. If it turns out to be held for Up or Down, go back.
        static Buffer *l_from;
        if (down & KEY_L)
        {
            l_from = app.active;
            switch_buffer(buffer_step(-1, false));
        }
        if ((held & KEY_L) && ((rep & (KEY_UP | KEY_DOWN)) || (down & KEY_B)))
        {
            for (Buffer *b = sidebar_next(NULL); b; b = sidebar_next(b))
                if (b == l_from)
                    switch_buffer(b);
            l_from = NULL;
            go_chat();
            if (down & KEY_B)
            {
                wipe();
                input.repeating &= ~KEY_B;
            }
            else
                recall(rep & KEY_UP ? 1 : -1);
            return;
        }
        if (down & KEY_R) switch_buffer(buffer_step(1, false));
        if (down & KEY_SELECT) switch_buffer(buffer_step(1, true));
#ifdef __3DS__
        if (down & KEY_ZL) open_tab(TAB_USERS);
        if (down & KEY_ZR) switch_buffer(buffer_step(1, true));
        if (rep & KEY_CSTICK_UP) dirty_top |= chat_scroll(12);
        if (rep & KEY_CSTICK_DOWN) dirty_top |= chat_scroll(-12);
#endif
        if (down & KEY_X) open_tab(TAB_BUFFERS);
        if (down & KEY_START) open_tab(TAB_MENU);
    }
    if (list)
    {
        select_end();
        if (rep & KEY_UP) list_move(-1);
        if (rep & KEY_DOWN) list_move(1);
        if (rep & KEY_LEFT) list_move(-list_rows());
        if (rep & KEY_RIGHT) list_move(list_rows());
        if (down & KEY_A)
        {
            if (mode == MODE_LIST) chan_join();
            else if (mode == MODE_NORMAL && tab == TAB_USERS) footer_press(0);
            else list_pick(cur_list()->sel);
        }
        else if (down & KEY_B)
        {
            if (mode != MODE_NORMAL) footer_press(0);
            else go_chat();
        }
        else if ((down & KEY_Y) && mode == MODE_LIST) chan_search();
        return;
    }
    if (chat_selecting())
    {
        if (rep & KEY_UP) chat_select_message(-1);
        if (rep & KEY_DOWN) chat_select_message(1);
        if (rep & KEY_LEFT) chat_select_part(-1);
        if (rep & KEY_RIGHT) chat_select_part(1);
        dirty_top |= (rep & (KEY_UP | KEY_DOWN | KEY_LEFT | KEY_RIGHT)) != 0;
        if (down & KEY_A) select_use(false);
        else if (down & KEY_Y) select_use(true);
        else if (down & KEY_B) select_end();
        return;
    }
    int page_lines = app.conf.small_font ? 4 : 3;
    if (rep & KEY_UP) dirty_top |= chat_scroll(page_lines);
    if (rep & KEY_DOWN) dirty_top |= chat_scroll(-page_lines);
    if (rep & KEY_LEFT) left_right(-1);
    if (rep & KEY_RIGHT) left_right(1);
    if (down & KEY_A)
    {
        if (text[0]) send_line();
        else dirty_top |= chat_select();
    }
    if (rep & KEY_B) backspace();
    if (down & KEY_Y)
    {
        if (nchips) complete(0);
        else if (!text[0]) open_tab(TAB_USERS);
    }
}

void ui_frame(void)
{
    frame++;
    Input in;
    beep_tick();
    input_read(&in);
    keys_update(&input, in.held, plat_ticks_ms());
    u32 down = input.down, held = input.held;

    // Lid closed: dark but online, mentions still beep
    bool closed = in.closed;
    if (closed != lid_closed)
    {
        lid_closed = closed;
        app.visible = !closed;
        screens_on(!closed);
        light(0, 0);
        if (!closed && app.active)
            app.read_due = plat_ticks_ms() + 1500;
        camera_pause(closed);
        dirty_top = dirty_bot = true;
    }
    if (closed)
        return;
    if (led_until && (int32_t)(plat_ticks_ms() - led_until) >= 0)
        light(0, 0);

    if (held & KEY_TOUCH)
    {
        // The stylus can land elsewhere faster than a release is noticed
        bool jumped = (input.back & KEY_TOUCH) && abs(in.x - touch_x) + abs(in.y - touch_y) > 8;
        if (((down & KEY_TOUCH) || jumped) && touch_live)
            touch_up(touch_x, touch_y);
        if (in.held & KEY_TOUCH)
        {
            touch_x = in.x;
            touch_y = in.y;
        }
        if ((down & KEY_TOUCH) || jumped)
            touch_down(touch_x, touch_y);
        else if (touch_live)
            touch_held(touch_x, touch_y);
    }
    else if ((input.up & KEY_TOUCH) && touch_live)
    {
        touch_live = false;
        touch_up(touch_x, touch_y);
    }
    Tab was_tab = tab;
    int was_mode = mode;
    bool was_selecting = chat_selecting();
    buttons(down, input.repeat, held);
    if (tab != was_tab || (int)mode != was_mode || was_selecting != chat_selecting())
        input.repeating &= ~KEY_B;      // it went back; it must not go on to erase text

    if (trust_request.pending && mode == MODE_NORMAL)
        trust_ask();
    if (dcc.state == DCC_OFFERED && !dcc.asked && mode == MODE_NORMAL)
        file_ask();
    update_frame();
    if (mode == MODE_PICTURE)
        picture_frame();
    else
        dirty_top |= preview_tick();
    if (update.asked && update.state != UP_CHECKING && mode == MODE_NORMAL)
        update_answer();
    if (chanlist.show && mode == MODE_NORMAL)
    {
        chanlist.show = false;
        chan_open();
    }
    bool photo = mode == MODE_PICTURE && pic_state == PICTURE_SHOWN;    // covers all that changes by itself
    if (seen_revision != app.revision || frame % 60 == 0)
    {
        seen_revision = app.revision;
        dirty_top |= !photo;
        if (tab != TAB_CHAT || mode == MODE_WIFI || mode == MODE_LIST || seen_revision)
            dirty_bot = true;
    }
    if (frame % 600 == 1)
        dirty_top |= header_battery() && !photo;
    if (dirty_top)
    {
        dirty_top = false;
        ui_draw_top();
    }
    else if (mode != MODE_FORM && !photo)
    {
        header_tick();
        preview_animate();
    }
    if (dirty_bot)
    {
        dirty_bot = false;
        draw_bottom();
    }
}
