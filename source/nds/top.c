// SPDX-License-Identifier: MIT
// The DS top screen: one conversation, edge to edge.
#include "../ui/ui.h"
#include <stdio.h>
#include <string.h>
#include "cat-ds_bin.h"

#define TOP_H   15
#define STAT_H  10

static void draw_form(const UiView *v)
{
    gfx_fill(0, 0, 256, 192, theme.background);
    gfx_fill(0, 0, 256, TOP_H, theme.surface);
    gfx_center(font_ui, 0, 2, 256, v->form_title, theme.accent, AT_BOLD);
    for (int i = 0; i < v->nfields; i++)
    {
        int y = 19 + i * 15;
        const Field *f = &v->fields[i];
        char t[200];
        str_copy(t, sizeof(t), i == v->field && f->type != F_BOOL ? v->text : f->value);
        if (f->type == F_SECRET)
            memset(t, '*', strlen(t));
        if (i == v->field)
        {
            gfx_fill(0, y - 1, 256, 15, theme.surface);
            gfx_fill(0, y - 1, 2, 15, theme.accent);
        }
        gfx_text(font_ui, 6, y + 1, 72, f->label, i == v->field ? theme.accent : theme.dim, 0);
        gfx_text(font_ui, 78, y + 1, 174, t, theme.text, 0);
    }
    if (v->form_error[0])
        gfx_center(font_ui, 0, 154, 256, v->form_error, theme.error, 0);
    ui_wrapped(font_ui, 6, 167, 41, v->form_hint, theme.dim);
}

// Too little memory for pictures here
int preview_rows(int line) { (void)line; return 0; }
bool preview_draw(const char *url, int len, int x, int y, int y0, int y1, Color back)
{
    (void)url; (void)len; (void)x; (void)y; (void)y0; (void)y1; (void)back;
    return false;
}
void preview_animate(void) {}
bool preview_tick(void) { return false; }

bool picture_can(void) { return false; }
// But one is always here: width, height, 256 colours, one byte per pixel
static bool cat;
void picture_open(const char *url) { cat = !strcmp(url, CREDITS); }
void picture_close(void) { cat = false; }

static void draw_cat(void)
{
    const u16 *p = (const u16 *)cat_ds_bin;
    int w = p[0], h = p[1];
    const u16 *colors = p + 2;
    const u8 *dot = (const u8 *)(colors + 256);
    gfx_fill(0, 0, 256, 192, theme.background);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            gfx_fill((256 - w) / 2 + x, 14 + y, 1, 1, colors[*dot++]);
    gfx_center(font_ui, 0, 14 + h + 10, 256, "Kitten", theme.text, AT_BOLD);
}

PictureState picture_tick(char *text, size_t size, bool *redraw) { (void)size; (void)redraw; *text = 0; return cat ? PICTURE_SHOWN : PICTURE_NONE; }
bool picture_behind(void) { return false; }
bool camera_likes_3d(void) { return false; }
void camera_open(bool inside, bool in_3d) { (void)inside; (void)in_3d; }
void camera_close(void) {}
void camera_pause(bool pause) { (void)pause; }
void camera_shoot(void) {}
CameraState camera_tick(const char **why, bool *redraw) { *why = NULL; *redraw = false; return CAMERA_OFF; }
const char *camera_photo(void) { return ""; }
void picture_save(const char *url) { (void)url; }
const u8 *picture_file(int *size) { *size = 0; return NULL; }
int gallery_open(void) { return 0; }
const char *gallery_name(int i) { (void)i; return ""; }
int gallery_folders(void) { return 0; }
int gallery_folder(int at, int go) { (void)go; return at; }
void gallery_close(void) {}
bool picture_move(int dx, int dy) { (void)dx; (void)dy; return false; }
bool picture_zoom(int dir) { (void)dir; return false; }

void ui_draw_top(void)
{
    UiView v;
    ui_view(&v);
    gfx_target(0);
    if (v.mode == MODE_FORM)
    {
        draw_form(&v);
        gfx_present(0);
        return;
    }
    if (v.mode == MODE_PICTURE && cat)
    {
        draw_cat();
        gfx_present(0);
        return;
    }
    Buffer *b = app.active;
    char t[120];
    gfx_fill(0, 0, 256, 192, theme.background);
    header_draw(font_ui, 256, TOP_H, 1);
    chat_draw(0, TOP_H + 1, 256, 192 - STAT_H - 1);

    int y = 192 - STAT_H, right = 0;
    gfx_fill(0, y, 256, STAT_H, theme.surface);
    if (b && b->scroll)
    {
        char r[24];
        snprintf(r, sizeof(r), "%d below", b->scroll);
        right = gfx_width(font_tiny, r) + 4;
        gfx_text(font_tiny, 256 - right, y + 1, right, r, theme.accent, 0);
    }
    Color c;
    if (ui_status(b, t, sizeof(t), &c))
        gfx_text(font_tiny, 4, y + 1, 248 - right, t, c, 0);
    gfx_present(0);
}
