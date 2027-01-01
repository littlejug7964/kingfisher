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
static bool layers;             // and everything is drawn into both, moved by its depth
static int eyes = 1, asked, depth;      // of the current target. depth: asked for, with the slider, in pixels between the eyes
static int slider;              // 0 to 8

static Color fb_top[240][800], fb_bot[240][320];
static Color *cur;
static int stride, cur_w;

const Font *gfx_chat_font(bool small)
{
    return top_w == 800 ? (small ? FONT(wide8x10) : FONT(wide10x13)) : small ? FONT(font5x8) : FONT(font6x12);
}

void gfx_mode(bool wide)
{
    stereo = layers = false;
    gfxSetWide(wide);
    top_w = wide ? 800 : 400;
    font_panel = wide ? FONT(wide9x12) : FONT(font6x12);
    font_tiny = wide ? FONT(wide8x10) : FONT(font5x8);
}

void gfx_stereo(bool on)
{
    layers = false;
    if (on == stereo)
        return;
    stereo = on;
    // Both use the memory of the second eye, so it is one or the other
    if (on)
        gfxSet3D(true);
    else
        gfxSetWide(top_w == 800);
}

void gfx_interface(bool flat)
{
    bool deep = !flat && slider && ctr_can_3d && app.conf.interface_3d, wide = !deep && ctr_can_wide && app.conf.wide;
    if (wide != (top_w == 800))
        gfx_mode(wide);
    gfx_stereo(deep);
    layers = deep;
}

void gfx_slider_tick(void)
{
    // It trembles a little, so a step takes more than half of one
    float now = ctr_slider() * 8, off = now - slider;
    if ((off > -0.7f && off < 0.7f) && !(slider && now < 0.3f))
        return;
    slider = now < 0.3f ? 0 : now < 1 ? 1 : now > 8 ? 8 : (int)(now + 0.5f);
    if (app.conf.interface_3d)
        ui_dirty();
}

void gfx_depth(int d)
{
    asked = d;
    depth = eyes < 2 ? 0 : (d * slider + (d < 0 ? -4 : 4)) / 8;
}

int gfx_depth_now(void) { return asked; }

// Where to draw for the left (0) and the right eye. In front of the screen the left one sees it further right
static inline Color *eye(int e) { return cur + e * 400; }
static inline int moved(int e) { return e ? depth / 2 - depth : depth / 2; }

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
    cur_w = s ? 320 : stereo && !layers ? 800 : top_w;
    eyes = !s && layers ? 2 : 1;
    gfx_depth(0);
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

static void put_part(gfxScreen_t screen, gfx3dSide_t side, const Color *in, int st, int x0, int y0, int w, int h)
{
    // Straight into the picture on display. The hidden one is older, and the
    // next gfx_present() replaces it completely.
    gfxSetDoubleBuffering(screen, false);
    u16 *out = (u16 *)gfxGetFramebuffer(screen, side, NULL, NULL);
    gfxSetDoubleBuffering(screen, true);
    for (int x = x0; x < x0 + w; x++)
        for (int y = y0; y < y0 + h; y++)
            out[x * 240 + 239 - y] = in[y * st + x];
    GSPGPU_FlushDataCache(out + x0 * 240, w * 240 * 2);
}

static void present_part(int s, int x, int y, int w, int h)
{
    if (s)
        put_part(GFX_BOTTOM, GFX_LEFT, fb_bot[0], 320, x, y, w, h);
    else
        put_part(GFX_TOP, GFX_LEFT, fb_top[0], 800, x, y, w, h);
    if (!s && layers)
        put_part(GFX_TOP, GFX_RIGHT, fb_top[0] + 400, 800, x, y, w, h);
}

void gfx_present_rows(int s, int rows) { present_part(s, 0, 0, s ? 320 : top_w, rows); }
void gfx_present_part(int x, int y, int w, int h)
{
    // It may be further left or right for each eye
    int more = depth < 0 ? -depth : depth, x1 = x + w + more;
    x = x > more ? x - more : 0;
    present_part(0, x, y, (x1 > top_w ? top_w : x1) - x, h);
}

Color gfx_rgb(uint32_t c) { return RGB8_to_565((c >> 16 & 255), (c >> 8 & 255), (c & 255)); }

static inline Color blend(Color a, Color b, u32 n)      // n: 0-32
{
    // Spread the three fields apart so that one multiplication does them all
    u32 x = (a | (u32)a << 16) & 0x07E0F81F, y = (b | (u32)b << 16) & 0x07E0F81F;
    x = (x + ((y - x) * n >> 5)) & 0x07E0F81F;
    return x | x >> 16;
}

Color gfx_mix(Color a, Color b, int n) { return blend(a, b, n * 4); }

static void fill(Color *to, int x, int y, int w, int h, Color c)
{
    if (x < 0) w += x, x = 0;
    if (y < 0) h += y, y = 0;
    if (x + w > cur_w) w = cur_w - x;
    if (y + h > 240) h = 240 - y;
    for (; w > 0 && h > 0; h--, y++)
        for (Color *p = to + y * stride + x, *e = p + w; p < e;)
            *p++ = c;
}

void gfx_fill(int x, int y, int w, int h, Color c)
{
    for (int e = 0; e < eyes; e++)
        fill(eye(e), x + moved(e), y, w, h, c);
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
    for (int e = 0; e < eyes; e++)
    {
        int at = x + moved(e), skip = at < 0 ? -at : 0, n = at + w > cur_w ? cur_w - at : w;
        if (n > skip)
            memcpy(eye(e) + y * stride + at + skip, dots + skip, (n - skip) * sizeof(Color));
    }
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

static void draw_glyph(Color *to, const Font *f, const u8 *g, int x, int y, uint32_t cp, Color c, int attr)
{
    static const u8 level[16] = {0, 2, 4, 6, 9, 11, 13, 15, 17, 19, 21, 23, 26, 28, 30, 32};
    int w = f->w, h = f->h, pitch = (w + 1) / 2;
    int x0 = x < 0 ? -x : 0, x1 = x + w > cur_w ? cur_w - x : w;        // its depth may move it over the edge
    if (attr & AT_REVERSE)
    {
        fill(to, x, y, w, h, c);
        c = theme.background;
    }
    if (!g)
    {
        if (cp != ' ')
        {
            fill(to, x + 1, y + 2, w - 2, 1, c);
            fill(to, x + 1, y + h - 3, w - 2, 1, c);
            fill(to, x + 1, y + 2, 1, h - 4, c);
            fill(to, x + w - 2, y + 2, 1, h - 4, c);
        }
        return;
    }
    Color *row = to + y * stride + x;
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
            if (i < x0 || i >= x1)
                continue;
            if (v == 15)
                row[i] = c;
            else if (v)
                row[i] = blend(row[i], c, level[v]);
        }
    }
    if (attr & AT_UNDERLINE)
        fill(to, x, y + h - 1, w, 1, c);
}

void gfx_glyph(const Font *f, int x, int y, uint32_t cp, Color c, int attr)
{
    if (x < 0 || x + f->w > cur_w || y < 0 || y + f->h > 240)
        return;
    const u8 *g = glyph(f, cp);
    for (int e = 0; e < eyes; e++)
        draw_glyph(eye(e), f, g, x + moved(e), y, cp, c, attr);
}
