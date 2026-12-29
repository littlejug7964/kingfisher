// SPDX-License-Identifier: MIT
// Both screens are composed row by row in RAM, then turned on their side for
// the framebuffers, which run in columns from the bottom left corner.
#include "../ui/ui.h"
#include "screen.h"
#include <string.h>
#include "font5x8_bin.h"
#include "font6x12_bin.h"
#include "font8x13_bin.h"
#include "wide10x13_bin.h"
#include "wide8x10_bin.h"
#include "wide9x12_bin.h"

struct Font { uint8_t w, h; uint16_t count; uint16_t cps[]; };

#define FONT(x) ((const Font *)x##_bin)
const Font *font_ui, *font_tiny, *font_panel;
int  top_w = 400;

static bool stereo;             // left eye in columns 0 to 399, right eye in 400 to 799

static Color fb_top[240][800], fb_bot[240][320];
static Color *cur;
static int stride, cur_w;

const Font *gfx_chat_font(bool small)
{
    return top_w == 800 ? (small ? FONT(wide8x10) : FONT(wide10x13)) : small ? FONT(font5x8) : FONT(font6x12);
}

void gfx_mode(bool wide)
{
    stereo = false;
    gfxSetWide(wide);
    top_w = wide ? 800 : 400;
    font_panel = wide ? FONT(wide9x12) : FONT(font6x12);
    font_tiny = wide ? FONT(wide8x10) : FONT(font5x8);
}

void gfx_stereo(bool on)
{
    if (on == stereo)
        return;
    stereo = on;
    // Both use the memory of the second eye, so it is one or the other
    if (on)
        gfxSet3D(true);
    else
        gfxSetWide(top_w == 800);
}

void gfx_init(void)
{
    gfxInit(GSP_RGB565_OES, GSP_RGB565_OES, false);
    font_ui = FONT(font8x13);
    gfx_mode(ctr_can_wide && app.conf.wide);
    gfx_target(0);
}

void gfx_target(int s)
{
    cur = s ? fb_bot[0] : fb_top[0];
    stride = s ? 320 : 800;
    cur_w = s ? 320 : stereo ? 800 : top_w;
}

static void turn(u16 *out, const Color *in, int w, int st)
{
    // In blocks of columns, to stay friends with the small cache
    for (int x0 = 0; x0 < w; x0 += 16)
        for (int y = 0; y < 240; y++)
        {
            const Color *p = in + y * st + x0;
            u16 *q = out + x0 * 240 + 239 - y;
            for (int i = 0; i < 16; i++, q += 240)
                *q = p[i];
        }
    GSPGPU_FlushDataCache(out, w * 240 * 2);
}

void gfx_present(int s)
{
    u16 *out = (u16 *)gfxGetFramebuffer(s ? GFX_BOTTOM : GFX_TOP, GFX_LEFT, NULL, NULL);
    bool both = !s && stereo;
    turn(out, s ? fb_bot[0] : fb_top[0], s ? 320 : both ? 400 : top_w, s ? 320 : 800);
    if (both)
        turn((u16 *)gfxGetFramebuffer(GFX_TOP, GFX_RIGHT, NULL, NULL), fb_top[0] + 400, 400, 800);
    // Shown from the next refresh on; also what makes a changed width take effect
    gfxScreenSwapBuffers(s ? GFX_BOTTOM : GFX_TOP, both);
}

static void present_part(int s, int x0, int y0, int w, int h)
{
    // Straight into the picture on display. The hidden one is older, and the
    // next gfx_present() replaces it completely.
    gfxScreen_t screen = s ? GFX_BOTTOM : GFX_TOP;
    gfxSetDoubleBuffering(screen, false);
    u16 *out = (u16 *)gfxGetFramebuffer(screen, GFX_LEFT, NULL, NULL);
    gfxSetDoubleBuffering(screen, true);
    const Color *in = s ? fb_bot[0] : fb_top[0];
    int st = s ? 320 : 800;
    for (int x = x0; x < x0 + w; x++)
        for (int y = y0; y < y0 + h; y++)
            out[x * 240 + 239 - y] = in[y * st + x];
    GSPGPU_FlushDataCache(out + x0 * 240, w * 240 * 2);
}

void gfx_present_rows(int s, int rows) { present_part(s, 0, 0, s ? 320 : top_w, rows); }
void gfx_present_part(int x, int y, int w, int h) { present_part(0, x, y, x + w > top_w ? top_w - x : w, h); }

Color gfx_rgb(uint32_t c) { return RGB8_to_565((c >> 16 & 255), (c >> 8 & 255), (c & 255)); }

static inline Color blend(Color a, Color b, u32 n)      // n: 0-32
{
    // Spread the three fields apart so that one multiplication does them all
    u32 x = (a | (u32)a << 16) & 0x07E0F81F, y = (b | (u32)b << 16) & 0x07E0F81F;
    x = (x + ((y - x) * n >> 5)) & 0x07E0F81F;
    return x | x >> 16;
}

Color gfx_mix(Color a, Color b, int n) { return blend(a, b, n * 4); }

void gfx_fill(int x, int y, int w, int h, Color c)
{
    if (x < 0) w += x, x = 0;
    if (y < 0) h += y, y = 0;
    if (x + w > cur_w) w = cur_w - x;
    if (y + h > 240) h = 240 - y;
    for (; w > 0 && h > 0; h--, y++)
        for (Color *p = cur + y * stride + x, *e = p + w; p < e;)
            *p++ = c;
}

Color gfx_dither(int x, int y, int r, int g, int b)
{
    // 5 or 6 bits per colour would leave bands in the sky; a fine pattern hides them
    static const u8 pattern[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
    int d = pattern[y & 3][x & 3];
    r += d / 2, g += d / 4, b += d / 2;
    return RGB8_to_565(r > 255 ? 255 : r, g > 255 ? 255 : g, b > 255 ? 255 : b);
}

void gfx_photo_row(int x, int y, int w, const u8 *rgb)
{
    Color *p = cur + y * stride + x;
    for (int i = 0; i < w; i++, rgb += 3)
        p[i] = gfx_dither(x + i, y, rgb[0], rgb[1], rgb[2]);
}

void gfx_dots(int x, int y, int w, const Color *dots)
{
    if (x + w > cur_w)
        w = cur_w - x;
    if (w > 0)
        memcpy(cur + y * stride + x, dots, w * sizeof(Color));
}

static const u8 *glyph(const Font *f, uint32_t cp)
{
    int lo = 0, hi = f->count - 1, size = (f->w + 1) / 2 * f->h;
    if (cp >= 32 && cp < 127 && f->cps[cp - 32] == cp)
        lo = hi = cp - 32;
    while (lo <= hi)
    {
        int mid = (lo + hi) / 2;
        if (f->cps[mid] == cp)
            return (const u8 *)&f->cps[f->count] + mid * size;
        if (f->cps[mid] < cp)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return NULL;
}

void gfx_glyph(const Font *f, int x, int y, uint32_t cp, Color c, int attr)
{
    static const u8 level[16] = {0, 2, 4, 6, 9, 11, 13, 15, 17, 19, 21, 23, 26, 28, 30, 32};
    int w = f->w, h = f->h, pitch = (w + 1) / 2;
    if (x < 0 || x + w > cur_w || y < 0 || y + h > 240)
        return;
    if (attr & AT_REVERSE)
    {
        gfx_fill(x, y, w, h, c);
        c = theme.background;
    }
    const u8 *g = glyph(f, cp);
    if (!g)
    {
        if (cp != ' ')
        {
            gfx_fill(x + 1, y + 2, w - 2, 1, c);
            gfx_fill(x + 1, y + h - 3, w - 2, 1, c);
            gfx_fill(x + 1, y + 2, 1, h - 4, c);
            gfx_fill(x + w - 2, y + 2, 1, h - 4, c);
        }
        return;
    }
    Color *row = cur + y * stride + x;
    for (int r = 0; r < h; r++, row += stride, g += pitch)
    {
        int before = 0;
        for (int i = 0; i < w; i++)
        {
            int v = g[i >> 1] >> (i & 1) * 4 & 15, own = v;
            if (w <= 6)
                before /= 2;            // narrow letters would run together
            if ((attr & AT_BOLD) && before > v)
                v = before;
            before = own;
            if (v == 15)
                row[i] = c;
            else if (v)
                row[i] = blend(row[i], c, level[v]);
        }
    }
    if (attr & AT_UNDERLINE)
        gfx_fill(x, y + h - 1, w, 1, c);
}
