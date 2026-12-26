// SPDX-License-Identifier: MIT
// Text helpers and colour themes, the same on every console.
#include "ui.h"
#include <string.h>

void gfx_frame(int x, int y, int w, int h, Color c)
{
    gfx_fill(x, y, w, 1, c);
    gfx_fill(x, y + h - 1, w, 1, c);
    gfx_fill(x, y, 1, h, c);
    gfx_fill(x + w - 1, y, 1, h, c);
}

int gfx_width(const Font *f, const char *s)
{
    int n = 0;
    uint32_t cp;
    for (int l; (l = utf8_decode(s, &cp)) > 0; s += l)
        n++;
    return n * FONT_W(f);
}

int gfx_text(const Font *f, int x, int y, int maxw, const char *s, Color c, int attr)
{
    int x0 = x, cells = maxw / FONT_W(f), need = gfx_width(f, s) / FONT_W(f);
    uint32_t cp;
    for (int l, i = 0; (l = utf8_decode(s, &cp)) > 0 && i < cells; s += l, i++)
    {
        if (i == cells - 1 && need > cells)
            cp = 0x2026;                // …
        gfx_glyph(f, x, y, cp, c, attr);
        x += FONT_W(f);
    }
    return x - x0;
}

void gfx_center(const Font *f, int x, int y, int w, const char *s, Color c, int attr)
{
    int tw = gfx_width(f, s);
    gfx_text(f, x + (tw < w ? (w - tw) / 2 : 0), y, w, s, c, attr);
}

// ---------------------------------------------------------------- themes

Theme theme;
const char *const theme_names[] = {"ferra", "midnight", "paper", NULL};

// Order follows theme_keys in core/config.c
static const uint32_t palettes[][12] = {
    // Halloy's default look: the colours of the Ferra theme
    {0x2B292D, 0x383539, 0xFECDB2, 0x8A7F83, 0xFFA07A, 0xF5D76E, 0xE06B75, 0x4D424B, 0x4D424B, 0x8A7F83, 0xF6B6C9, 0xB1B695},
    {0x0E1420, 0x1A2333, 0xD8E1F0, 0x6F7F99, 0x6CB6FF, 0xFFD479, 0xFF7B86, 0x2B3850, 0x273449, 0x6F7F99, 0xC9A7FF, 0x7FE0C3},
    {0xF7F3EA, 0xE9E2D3, 0x2E2A25, 0x857C6E, 0xA8431F, 0x9A6A00, 0xB3261E, 0xCFC5B1, 0xD9D0BE, 0x857C6E, 0x7A3E8E, 0x1F6F78},
};
static const uint32_t nicks_dark[12] = {
    0xF5A97F, 0xA6DA95, 0x8AADF4, 0xEED49F, 0xF5BDE6, 0x8BD5CA, 0xED8796, 0xC6A0F6, 0x91D7E3, 0xD1B36A, 0xB1B695, 0xFFA07A};
static const uint32_t nicks_light[12] = {
    0xA8431F, 0x2F6B2F, 0x2F4F9E, 0x8A5A00, 0x9C2F7A, 0x1F6F68, 0xA3262A, 0x6A3FA0, 0x1D6A8A, 0x6E5B12, 0x4F6420, 0x8E3B55};

void theme_load(void)
{
    int n = 0;
    for (int i = 0; theme_names[i]; i++)
        if (app.conf.theme && !strcmp(theme_names[i], app.conf.theme))
            n = i;
    uint32_t c[12];
    Color *out = &theme.background;
    for (int i = 0; i < 12; i++)
    {
        c[i] = app.conf.colors[i] ? app.conf.colors[i] & 0xFFFFFF : palettes[n][i];
        out[i] = gfx_rgb(c[i]);
    }
    bool light = theme.light = (c[0] >> 16 & 255) + (c[0] >> 8 & 255) + (c[0] & 255) > 384;
    for (int i = 0; i < 12; i++)
        theme.nicks[i] = gfx_rgb(light ? nicks_light[i] : nicks_dark[i]);
    // 4/5 background + 1/5 highlight
    uint32_t t = 0;
    for (int sh = 0; sh < 24; sh += 8)
        t |= ((c[0] >> sh & 255) * 4 + (c[5] >> sh & 255)) / 5 << sh;
    theme.tint = gfx_rgb(t);
}

Color nick_color(const char *nick) { return theme.nicks[str_hash(nick) % 12]; }
