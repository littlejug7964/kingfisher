// SPDX-License-Identifier: MIT
// The 3DS top screen: buffer list, conversation and user list side by side.
#include "screen.h"
#include <stdio.h>
#include <string.h>

#define TOP_H   16
#define STAT_H  12

static void draw_form(const UiView *v)
{
    int s = top_w / 400, fw = FONT_W(font_panel), lab = 4 * s + fw * 12;
    gfx_fill(0, 0, top_w, 240, theme.background);
    gfx_fill(0, 0, top_w, TOP_H, theme.surface);
    gfx_depth(DEPTH_HEADER);
    gfx_center(font_panel, 0, 2, top_w, v->form_title, theme.accent, AT_BOLD);
    for (int i = 0; i < v->nfields; i++)
    {
        int y = 24 + i * 17;
        const Field *f = &v->fields[i];
        char t[200];
        str_copy(t, sizeof(t), i == v->field && f->type != F_BOOL ? v->text : f->value);
        if (f->type == F_SECRET)
            memset(t, '*', strlen(t));
        gfx_depth(i == v->field ? DEPTH_MENTION : DEPTH_TEXT);
        if (i == v->field)
        {
            gfx_fill(0, y - 2, top_w, 17, theme.surface);
            gfx_fill(0, y - 2, 3 * s, 17, theme.accent);
        }
        gfx_text(font_panel, 8 * s, y, lab, f->label, i == v->field ? theme.accent : theme.dim, 0);
        gfx_text(font_panel, 8 * s + lab, y, top_w - lab - 12 * s, t, theme.text, 0);
    }
    gfx_depth(DEPTH_TEXT);
    if (v->form_error[0])
        gfx_center(font_panel, 0, 190, top_w, v->form_error, theme.error, 0);
    ui_wrapped(font_panel, 8 * s, 208, (top_w - 16 * s) / fw, v->form_hint, theme.dim);
}

static void draw_sidebar(int x0, int w, int y0, int y1)
{
    int rh = FONT_H(font_panel) + 1, rows = (y1 - y0) / rh, n = 0, at = 0;
    gfx_fill(x0, y0, w, y1 - y0, theme.background);
    for (Buffer *b = sidebar_next(NULL); b; b = sidebar_next(b), n++)
        if (b == app.active)
            at = n;
    // Keep the open buffer in the middle once the list is longer than the screen
    int first = at - rows / 2;
    if (first > n - rows) first = n - rows;
    if (first < 0) first = 0;
    int i = 0;
    for (Buffer *b = sidebar_next(NULL); b && i < first + rows; b = sidebar_next(b), i++)
        if (i >= first)
        {
            int y = y0 + (i - first) * rh;
            if (b == app.active)
                gfx_fill(x0, y, w, rh, theme.surface);
            gfx_depth(b == app.active ? DEPTH_TEXT : DEPTH_PANEL);
            ui_buffer_row(font_panel, x0, y, w, rh, b);
            gfx_depth(DEPTH_TEXT);
        }
}

static void draw_users(int x0, int w, int y0, int y1, const Buffer *b)
{
    int rh = FONT_H(font_panel) + 1, rows = (y1 - y0) / rh, fw = FONT_W(font_panel);
    gfx_fill(x0, y0, w, y1 - y0, theme.background);
    gfx_depth(DEPTH_PANEL);
    for (int i = 0; i < b->nmembers && i < rows; i++)
    {
        const Member *m = b->members[i];
        int y = y0 + i * rh;
        char t[48];
        if (i == rows - 1 && b->nmembers > rows)
        {
            snprintf(t, sizeof(t), "+%d more", b->nmembers - i);
            gfx_text(font_panel, x0 + fw, y, w - fw, t, theme.dim, 0);
            break;
        }
        t[0] = m->prefix;
        t[1] = 0;
        gfx_text(font_panel, x0 + fw / 2, y, fw, t, theme.accent, 0);
        gfx_text(font_panel, x0 + fw * 3 / 2, y, w - fw * 3 / 2, m->nick, m->away ? theme.dim : nick_color(m->nick), 0);
    }
    gfx_depth(DEPTH_TEXT);
}

void ui_draw_top(void)
{
    UiView v;
    ui_view(&v);
    preview_begin();
    if (v.mode == MODE_PICTURE)
    {
        gfx_interface(true);            // all 800 pixels for them
        if (camera_draw() || picture_draw())
        {
            gfx_present(0);
            return;
        }
    }
    gfx_interface(false);
    gfx_target(0);
    if (v.mode == MODE_FORM)
    {
        draw_form(&v);
        gfx_present(0);
        return;
    }
    Buffer *b = app.active;
    char t[300];
    int s = top_w / 400, fw = FONT_W(font_panel), line = s, y0 = TOP_H + 1, y1 = 240 - STAT_H;
    gfx_fill(0, 0, top_w, 240, theme.background);

    // Panels only where they leave the conversation at least 40 columns
    int side = app.conf.sidebar ? fw * 18 : 0, users = fw * 14, chat_fw = FONT_W(gfx_chat_font(app.conf.small_font));
    if (!app.conf.nicklist || !b || b->type != BUF_CHANNEL || !b->nmembers
        || top_w - side - users - line * 2 < chat_fw * 40)
        users = 0;

    header_draw(font_panel, top_w, TOP_H, s);

    if (side)
    {
        draw_sidebar(0, side, y0, y1);
        gfx_fill(side, y0 - 1, line, y1 - y0 + 1, theme.border);
        side += line;
    }
    if (users)
    {
        draw_users(top_w - users, users, y0, y1, b);
        users += line;
        gfx_fill(top_w - users, y0 - 1, line, y1 - y0 + 1, theme.border);
    }
    chat_draw(side, y0, top_w - users, y1 - 1);

    // Status line
    gfx_fill(0, y1, top_w, STAT_H, theme.surface);
    gfx_depth(DEPTH_HEADER);
    int ty = y1 + (STAT_H - FONT_H(font_tiny)) / 2, rw = 0;
    if (b && b->scroll)
    {
        snprintf(t, sizeof(t), "%d below", b->scroll);
        rw = gfx_width(font_tiny, t) + 4 * s;
        gfx_text(font_tiny, top_w - rw, ty, rw, t, theme.accent, 0);
    }
    Color c;
    if (ui_status(b, t, sizeof(t), &c))
        gfx_text(font_tiny, 4 * s, ty, top_w - 8 * s - rw, t, c, 0);
    else if (b && b->srv)
    {
        snprintf(t, sizeof(t), "%s on %s", b->srv->nick, b->srv->name);
        gfx_text(font_tiny, 4 * s, ty, top_w - 8 * s - rw, t, theme.dim, 0);
    }
    gfx_present(0);
}
