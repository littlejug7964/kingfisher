// SPDX-License-Identifier: MIT
// Turns messages into styled, word-wrapped lines.
#include "ui.h"
#include <stdio.h>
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

// What the buttons can pick out of the message in cells[]
typedef struct { PartKind kind; int from, to; const char *s; int len; } Part;
#define MAX_PARTS 12
static Part parts[MAX_PARTS];
static int  nparts;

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

static void part(PartKind kind, int from, const char *s, int len)
{
    if (nparts < MAX_PARTS)
        parts[nparts++] = (Part){kind, from, ncells, s, len};
}

static int digits(const char **s)
{
    int v = -1;
    for (int i = 0; i < 2 && **s >= '0' && **s <= '9'; i++, (*s)++)
        v = (v < 0 ? 0 : v) * 10 + **s - '0';
    return v;
}

// Understands the usual formatting control codes
static void styled(const char *s, Color base, bool channels)
{
    Color color = base;
    int attr = 0;
    bool word = true;
    const char *end = NULL, *at = NULL;     // of the link or channel being drawn
    PartKind kind = PART_LINK;
    int from = 0;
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
        if (word && !end)
        {
            int n = link_length(s);
            kind = PART_LINK;
            if (!n && channels)
            {
                n = channel_length(s);
                kind = PART_CHANNEL;
            }
            at = s;
            from = ncells;
            end = n ? s + n : NULL;
        }
        bool url = end && kind == PART_LINK;
        word = ch == ' ' || ch == '\n' || ch == '(' || ch == '<';
        s += utf8_decode(s, &cp);
        cell(cp, url ? theme.url : color, attr | (url ? AT_UNDERLINE : 0));
        if (end && s >= end)
        {
            part(kind, from, at, end - at);
            end = NULL;
        }
    }
}

static void name_end(void)
{
    if (nparts && parts[0].kind == PART_NICK)
        parts[0].to = ncells;
}

static void build(const Msg *m)
{
    char t[8];
    ncells = nparts = 0;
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
    // The text comes before the links in it; where it ends is known later
    bool said = m->type <= MSG_NOTICE;
    if (said && *m->nick && !(m->flags & MF_OWN))
        part(PART_NICK, ncells + (m->type == MSG_ACTION ? 2 : m->type == MSG_NOTICE), m->nick, strlen(m->nick));
    if (m->type != MSG_EVENT)
        part(PART_TEXT, ncells, m->text, strlen(m->text));
    switch (m->type)
    {
        case MSG_CHAT:
            plain(m->nick, m->flags & MF_OWN ? theme.accent : nick_color(m->nick), AT_BOLD);
            name_end();
            cell(' ', 0, 0);
            styled(m->text, theme.text, true);
            break;
        case MSG_ACTION:
            plain("* ", theme.action, 0);
            plain(m->nick, theme.action, AT_BOLD);
            name_end();
            cell(' ', 0, 0);
            styled(m->text, theme.action, true);
            break;
        case MSG_NOTICE:
            if (*m->nick)
            {
                cell('-', theme.dim, 0);
                plain(m->nick, nick_color(m->nick), AT_BOLD);
                name_end();
                plain("- ", theme.dim, 0);
            }
            styled(m->text, theme.text, true);
            break;
        case MSG_ERROR:
            styled(m->text, theme.error, false);
            break;
        case MSG_EVENT:
            styled(m->text, theme.dim, false);
            break;
        default:
            styled(m->text, m->type == MSG_INFO ? theme.dim : theme.text, true);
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

// The first link to a picture that someone wrote, or NULL
static const Part *picture_part(void)
{
    bool said = false;
    for (int i = 0; i < nparts; i++)
    {
        said |= parts[i].kind == PART_TEXT;
        if (said && parts[i].kind == PART_LINK && link_is_picture(parts[i].s, parts[i].len))
            return &parts[i];
    }
    return NULL;
}

static int msg_lines(Msg *m)
{
    if (m->lines_key != layout_key())
    {
        build(m);
        m->lines = wrap(cols());
        m->flags &= ~MF_PICTURE;
        if (picture_part())
            m->flags |= MF_PICTURE;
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

static int line_height(void) { return FONT_H(font()) + (app.conf.small_font ? 1 : 0); }

// The text, and below it the preview
static int preview_lines(const Buffer *b, const Msg *m)
{
    return (m->flags & MF_PICTURE) && m->type <= MSG_NOTICE && buffer_previews(b) ? preview_rows(line_height()) : 0;
}

static int msg_rows(const Buffer *b, Msg *m)
{
    int n = msg_lines(m);               // finds out about the preview, too
    return n + preview_lines(b, m);
}

static int height(Buffer *b, int i) { return msg_rows(b, b->msgs[i]) + has_date(b, i) + has_divider(b, i); }

// ---------------------------------------------------------------- picking a part of a message

static Buffer *sel_buf;                 // NULL: nothing is picked
static const Msg *sel_msg;              // may be gone; only compared until found in sel_buf
static int sel_part;
static int rows;                        // on the screen at the last draw

static int sel_index(void)
{
    if (sel_buf && sel_buf == app.active)
        for (int i = sel_buf->nmsgs - 1; i >= 0; i--)
            if (sel_buf->msgs[i] == sel_msg)
                return i;
    sel_buf = NULL;
    return -1;
}

bool chat_selecting(void) { return sel_index() >= 0; }
void chat_select_end(void) { sel_buf = NULL; }

static void scroll_to(Buffer *b, int to)
{
    if (b->scroll && to <= 0)
        app.read_due = plat_ticks_ms() + 500;
    b->scroll = to < 0 ? 0 : to;
}

// The nearest message from i on with something to pick, or -1. Adds up the lines passed.
static int pickable(Buffer *b, int i, int dir, int *below)
{
    for (; i >= 0 && i < b->nmsgs; i += dir)
    {
        if (dir > 0)
            *below -= height(b, i);
        build(b->msgs[i]);
        if (nparts)
            return i;
        if (dir < 0)
            *below += height(b, i);
    }
    return -1;
}

static void pick(Buffer *b, int i, int below, bool from_top)
{
    int n = msg_rows(b, b->msgs[i]), see = n < rows ? n : rows, low = from_top ? below + n - see : below;
    build(b->msgs[i]);
    sel_buf = b;
    sel_msg = b->msgs[i];
    sel_part = nparts > 1 && parts[1].kind == PART_TEXT;
    if (b->scroll > low)
        scroll_to(b, low);
    else if (b->scroll + rows < low + see)
        scroll_to(b, low + see - rows);
}

bool chat_select(void)
{
    Buffer *b = app.active;
    if (!b)
        return false;
    int below = 0, i = b->nmsgs - 1;
    while (i >= 0 && below + msg_rows(b, b->msgs[i]) <= b->scroll)
        below += height(b, i--);
    i = pickable(b, i, -1, &below);
    if (i < 0)
        return false;
    pick(b, i, below, false);
    return true;
}

void chat_select_message(int dir)
{
    int i = sel_index(), below = 0;
    if (i < 0)
        return;
    Buffer *b = sel_buf;
    for (int k = b->nmsgs - 1; k > i; k--)
        below += height(b, k);
    // The rest of a long message first
    int over = below + msg_rows(b, b->msgs[i]) - b->scroll - rows, under = b->scroll - below;
    if (dir < 0 && over > 0)
        scroll_to(b, b->scroll + (over < rows ? over : rows - 1));
    else if (dir > 0 && under > 0)
        scroll_to(b, b->scroll - (under < rows ? under : rows - 1));
    else
    {
        if (dir < 0)
            below += height(b, i);
        i = pickable(b, i + dir, dir, &below);
        if (i >= 0)
            pick(b, i, below, dir > 0);
        else
            chat_scroll(-dir * 3);
    }
}

void chat_select_part(int dir)
{
    int i = sel_index(), below = 0, line = 0;
    if (i < 0)
        return;
    Buffer *b = sel_buf;
    build(b->msgs[i]);
    if (sel_part + dir < 0 || sel_part + dir >= nparts)
        return;
    sel_part += dir;
    int n = wrap(cols());
    while (line < n - 1 && starts[line + 1] <= parts[sel_part].from)
        line++;
    for (int k = b->nmsgs - 1; k > i; k--)
        below += height(b, k);
    below += preview_lines(b, b->msgs[i]) + n - 1 - line;
    if (below < b->scroll)
        scroll_to(b, below);
    else if (below >= b->scroll + rows)
        scroll_to(b, below - rows + 1);
}

bool chat_selected(PartKind *kind, char *out, size_t size, bool *more)
{
    int i = sel_index();
    if (i < 0)
        return false;
    build(sel_buf->msgs[i]);
    if (sel_part >= nparts)             // deleted meanwhile
    {
        sel_buf = NULL;
        return false;
    }
    const Part *p = &parts[sel_part];
    *kind = p->kind;
    *more = nparts > 1;
    snprintf(out, size, "%.*s", p->len, p->s);
    return true;
}

// ---------------------------------------------------------------- drawing

// Keeps the view still when messages arrive while scrolled up or picking
static void hold_position(Buffer *b)
{
    static Buffer *last_buf;
    static Msg *last_msg;
    Msg *now = b->nmsgs ? b->msgs[b->nmsgs - 1] : NULL;
    if (b == last_buf && now != last_msg && (b->scroll > 0 || chat_selecting()))
    {
        int add = 0, i = b->nmsgs - 1;
        for (; i >= 0 && b->msgs[i] != last_msg; i--)
            add += msg_rows(b, b->msgs[i]);
        if (i >= 0)
            b->scroll += add;
    }
    last_buf = b;
    last_msg = now;
}

static int max_scroll;                  // from the last draw

static void draw(int x0, int y0, int x1, int y1)
{
    left = x0;
    width = x1 - x0;
    const Font *f = font();
    Buffer *b = app.active;
    int lh = line_height(), total = 0;
    rows = (y1 - y0) / lh;
    gfx_fill(left, y0, width, y1 - y0, theme.background);
    if (!b)
        return;
    hold_position(b);

    // Clamp the scroll position first; stops as soon as enough is known
    int need = b->scroll + rows;
    for (int i = b->nmsgs - 1; i >= 0 && total < need; i--)
        total += height(b, i);
    max_scroll = total < need ? (total > rows ? total - rows : 0) : 1 << 20;
    if (b->scroll > max_scroll)
        b->scroll = max_scroll;

    int y = y1, skip = b->scroll, chosen = sel_index();
    for (int i = b->nmsgs - 1; i >= 0 && y > y0; i--)
    {
        Msg *m = b->msgs[i];
        int n = msg_rows(b, m), extra = has_date(b, i) + has_divider(b, i);
        if (skip >= n + extra)
        {
            skip -= n + extra;
            continue;
        }
        build(m);
        n = wrap(cols());
        bool hl = (m->flags & MF_HIGHLIGHT) != 0;
        if (i == chosen && sel_part < nparts && parts[sel_part].kind != PART_TEXT)
            for (int k = parts[sel_part].from; k < parts[sel_part].to; k++)
                cells[k].attr |= AT_REVERSE;
        int depth = i == chosen ? DEPTH_PICKED : hl ? DEPTH_MENTION : DEPTH_TEXT;
        gfx_depth(depth);
        int under = preview_lines(b, m), hidden = skip < under ? skip : under;
        skip -= hidden;
        if (under > hidden)
        {
            const Part *p = picture_part();
            int low = y, top = y - (under - hidden) * lh;
            y = top;
            top = top < y0 ? y0 : top;
            Color back = i == chosen ? theme.border : hl ? theme.tint : theme.background;
            if (hl || i == chosen)
            {
                gfx_fill(left, top, width, low - top, back);
                gfx_fill(left, top, 2, low - top, i == chosen ? theme.accent : theme.highlight);
            }
            gfx_depth(depth + DEPTH_PREVIEW);
            bool drawn = p && preview_draw(p->s, p->len, left + 3 + INDENT * FONT_W(f), y, top, low, back);
            gfx_depth(depth);
            if (!drawn)
            {
                m->flags &= ~MF_PICTURE;        // the link has to do
                ui_dirty();
            }
        }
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
            if (i == chosen)
            {
                gfx_fill(left, y, width, lh, theme.border);
                gfx_fill(left, y, 2, lh, theme.accent);
            }
            else if (hl)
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
        gfx_depth(DEPTH_TEXT);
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

void chat_draw(int x0, int y0, int x1, int y1)
{
    draw(x0, y0, x1, y1);
    gfx_depth(DEPTH_TEXT);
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
