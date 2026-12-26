// SPDX-License-Identifier: MIT
// Turns messages into styled, word-wrapped lines.
#include "ui.h"
#include <string.h>

typedef struct { u16 cp; Color color; u8 attr; } Cell;

#define MAX_CELLS 4200
#define MAX_LINES 200
#define INDENT    2

static Cell cells[MAX_CELLS];
static int  ncells;
static u16  starts[MAX_LINES + 1];

// Tuned to stay readable
static const uint32_t mirc[16] = {
    0xF8F8F8, 0x404040, 0x5878E0, 0x48A850, 0xE84848, 0xA06040, 0xB058C0, 0xE89030,
    0xE8D848, 0x78D860, 0x40B0B0, 0x68E0E8, 0x7898F8, 0xE880D0, 0x808080, 0xB8B8B8};

static const Font *font(void) { return gfx_chat_font(app.conf.small_font); }
static int left, width;                 // of the area last drawn, in pixels

static void cell(uint32_t cp, Color color, int attr)
{
    if (ncells < MAX_CELLS)
        cells[ncells++] = (Cell){cp > 0xFFFF ? 0xFFFF : cp, color, attr};
}

static void plain(const char *s, Color color, int attr)
{
    uint32_t cp;
    for (int n; (n = utf8_decode(s, &cp)) > 0; s += n)
        cell(cp, color, attr);
}

static bool starts_url(const char *s)
{
    static const char *const p[] = {"http://", "https://", "irc://", "ircs://", "gemini://", "www."};
    for (size_t i = 0; i < sizeof(p) / sizeof(*p); i++)
        if (str_ieqn(s, p[i], strlen(p[i])))
            return true;
    return false;
}

static int digits(const char **s)
{
    int v = -1;
    for (int i = 0; i < 2 && **s >= '0' && **s <= '9'; i++, (*s)++)
        v = (v < 0 ? 0 : v) * 10 + **s - '0';
    return v;
}

// Understands the usual formatting control codes
static void styled(const char *s, Color base)
{
    Color color = base;
    int attr = 0;
    bool url = false, word = true;
    uint32_t cp;
    while (*s)
    {
        unsigned char ch = *s;
        if (ch < 32 && ch != '\n')
        {
            s++;
            switch (ch)
            {
                case 0x02: attr ^= AT_BOLD; break;
                case 0x1D: case 0x1F: attr ^= AT_UNDERLINE; break;
                case 0x16: attr ^= AT_REVERSE; break;
                case 0x0F: attr = 0; color = base; break;
                case 0x03:
                {
                    int fg = digits(&s);
                    if (fg >= 0 && *s == ',' && s[1] >= '0' && s[1] <= '9')
                    {
                        s++;
                        digits(&s);     // backgrounds would clash with the theme
                    }
                    color = fg < 0 || fg > 15 ? base : fg == 14 ? theme.dim : gfx_rgb(mirc[fg]);
                    break;
                }
                case 0x04:
                    for (int i = 0; i < 6 && ((*s >= '0' && *s <= '9') || ((*s | 32) >= 'a' && (*s | 32) <= 'f')); i++)
                        s++;
                    break;
            }
            continue;
        }
        if (word && starts_url(s))
            url = true;
        if (ch == ' ' || ch == '\n')
            url = false;
        word = ch == ' ' || ch == '\n' || ch == '(' || ch == '<';
        s += utf8_decode(s, &cp);
        cell(cp, url ? theme.url : color, attr | (url ? AT_UNDERLINE : 0));
    }
}

static void build(const Msg *m)
{
    char t[8];
    ncells = 0;
    if (app.conf.timestamps && m->type != MSG_EVENT)
    {
        ms_to_hm(m->time + (int64_t)app.tz_offset_min * 60000, t);
        plain(t, theme.timestamp, 0);
        cell(' ', 0, 0);
    }
    if (m->flags & MF_REDACTED)
    {
        plain(m->nick, nick_color(m->nick), AT_BOLD);
        plain(" (message deleted)", theme.dim, 0);
        return;
    }
    switch (m->type)
    {
        case MSG_CHAT:
            plain(m->nick, m->flags & MF_OWN ? theme.accent : nick_color(m->nick), AT_BOLD);
            cell(' ', 0, 0);
            styled(m->text, theme.text);
            break;
        case MSG_ACTION:
            plain("* ", theme.action, 0);
            plain(m->nick, theme.action, AT_BOLD);
            cell(' ', 0, 0);
            styled(m->text, theme.action);
            break;
        case MSG_NOTICE:
            if (*m->nick)
            {
                cell('-', theme.dim, 0);
                plain(m->nick, nick_color(m->nick), AT_BOLD);
                plain("- ", theme.dim, 0);
            }
            styled(m->text, theme.text);
            break;
        case MSG_ERROR:
            styled(m->text, theme.error);
            break;
        case MSG_EVENT:
            styled(m->text, theme.dim);
            break;
        default:
            styled(m->text, m->type == MSG_INFO ? theme.dim : theme.text);
            break;
    }
    if (m->reacts)
    {
        plain("  [", theme.dim, 0);
        plain(m->reacts, theme.accent, 0);
        plain("]", theme.dim, 0);
    }
}

// Fills starts[]; returns the number of lines
static int wrap(int cols)
{
    int n = 0, i = 0;
    starts[n++] = 0;
    while (i < ncells && n < MAX_LINES)
    {
        int width = n == 1 ? cols : cols - INDENT, end = i + width, brk = -1, j = i;
        for (; j < ncells && j < end; j++)
        {
            if (cells[j].cp == '\n')
                break;
            if (cells[j].cp == ' ')
                brk = j;
        }
        if (j >= ncells)
            break;
        if (cells[j].cp == '\n' || cells[j].cp == ' ')
            i = j + 1;
        else if (brk > i + width / 3)
            i = brk + 1;
        else
            i = j;                      // a long word or URL is cut
        starts[n++] = i;
    }
    starts[n] = ncells;
    return n;
}

static int cols(void) { return (width - 4) / FONT_W(font()); }

static u8 layout_key(void)
{
    return cols() << 1 | app.conf.timestamps;       // 100 columns at most
}

static int msg_lines(Msg *m)
{
    if (m->lines_key != layout_key())
    {
        build(m);
        m->lines = wrap(cols());
        m->lines_key = layout_key();
    }
    return m->lines;
}

static int64_t local_day(int64_t t) { return (t + (int64_t)app.tz_offset_min * 60000) / 86400000; }

static bool has_date(const Buffer *b, int i)
{
    return b->type >= BUF_CHANNEL && (i == 0 || local_day(b->msgs[i]->time) != local_day(b->msgs[i - 1]->time));
}

static bool has_divider(const Buffer *b, int i)
{
    return b->divider && b->msgs[i]->time > b->divider && (i > 0 && b->msgs[i - 1]->time <= b->divider);
}

static void rule(int y, const char *label, Color color)
{
    const Font *f = font();
    int w = gfx_width(f, label), x = (width - w) / 2, mid = y + FONT_H(f) / 2;
    gfx_fill(left + 4, mid, x - 8, 1, color);
    gfx_fill(left + x + w + 4, mid, width - x - w - 8, 1, color);
    gfx_text(f, left + x, y, w, label, color, 0);
}

// Keeps the view still when messages arrive while scrolled up
static void hold_position(Buffer *b)
{
    static Buffer *last_buf;
    static Msg *last_msg;
    Msg *now = b->nmsgs ? b->msgs[b->nmsgs - 1] : NULL;
    if (b == last_buf && now != last_msg && b->scroll > 0)
    {
        int add = 0, i = b->nmsgs - 1;
        for (; i >= 0 && b->msgs[i] != last_msg; i--)
            add += msg_lines(b->msgs[i]);
        if (i >= 0)
            b->scroll += add;
    }
    last_buf = b;
    last_msg = now;
}

static int max_scroll;                  // from the last draw

void chat_draw(int x0, int y0, int x1, int y1)
{
    left = x0;
    width = x1 - x0;
    const Font *f = font();
    Buffer *b = app.active;
    int lh = FONT_H(f) + (app.conf.small_font ? 1 : 0), rows = (y1 - y0) / lh, total = 0;
    gfx_fill(left, y0, width, y1 - y0, theme.background);
    if (!b)
        return;
    hold_position(b);

    // Clamp the scroll position first; stops as soon as enough is known
    int need = b->scroll + rows;
    for (int i = b->nmsgs - 1; i >= 0 && total < need; i--)
        total += msg_lines(b->msgs[i]) + has_date(b, i) + has_divider(b, i);
    max_scroll = total < need ? (total > rows ? total - rows : 0) : 1 << 20;
    if (b->scroll > max_scroll)
        b->scroll = max_scroll;

    int y = y1, skip = b->scroll;
    for (int i = b->nmsgs - 1; i >= 0 && y > y0; i--)
    {
        Msg *m = b->msgs[i];
        int n = msg_lines(m), extra = has_date(b, i) + has_divider(b, i);
        if (skip >= n + extra)
        {
            skip -= n + extra;
            continue;
        }
        build(m);
        n = wrap(cols());
        bool hl = (m->flags & MF_HIGHLIGHT) != 0;
        for (int l = n - 1; l >= 0; l--)
        {
            if (skip > 0)
            {
                skip--;
                continue;
            }
            y -= lh;
            if (y < y0)
                return;
            if (hl)
            {
                gfx_fill(left, y, width, lh, theme.tint);
                gfx_fill(left, y, 2, lh, theme.highlight);
            }
            int x = left + 3 + (l ? INDENT * FONT_W(f) : 0);
            for (int k = starts[l]; k < starts[l + 1]; k++, x += FONT_W(f))
                if (cells[k].cp != ' ' && cells[k].cp != '\n')
                    gfx_glyph(f, x, y, cells[k].cp, cells[k].color, cells[k].attr);
                else if ((cells[k].attr & (AT_REVERSE | AT_UNDERLINE)) && cells[k].cp == ' ')
                    gfx_glyph(f, x, y, ' ', cells[k].color, cells[k].attr);
        }
        if (has_date(b, i))
        {
            if (skip > 0)
                skip--;
            else
            {
                char d[16];
                y -= lh;
                if (y < y0)
                    return;
                ms_to_date(m->time + (int64_t)app.tz_offset_min * 60000, d);
                rule(y, d, theme.dim);
            }
        }
        if (has_divider(b, i))
        {
            if (skip > 0)
                skip--;
            else
            {
                y -= lh;
                if (y < y0)
                    return;
                rule(y, "new", theme.accent);
            }
        }
    }
}

bool chat_scroll(int lines)
{
    Buffer *b = app.active;
    if (!b)
        return false;
    int old = b->scroll, want = old + lines;
    if (want < 0)
        want = 0;
    if (lines > 0 && want >= max_scroll)
    {
        want = max_scroll;
        buffer_load_older(b);
    }
    b->scroll = want;
    if (old && !want)
        app.read_due = plat_ticks_ms() + 500;
    return want != old;
}
