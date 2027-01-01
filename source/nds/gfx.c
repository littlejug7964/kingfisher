// SPDX-License-Identifier: MIT
// Both screens are plain 16-bit bitmaps composed in main RAM.
#include "../ui/ui.h"
#include <string.h>
#include "font5x8_bin.h"
#include "font6x12_bin.h"

struct Font { uint8_t w, h; uint16_t count; uint16_t cps[]; };

const Font *font_ui = (const Font *)font6x12_bin;
const Font *font_tiny = (const Font *)font5x8_bin;
const Font *gfx_chat_font(bool small) { return small ? font_tiny : font_ui; }

static u16 fb[2][SCREEN_HEIGHT][SCREEN_WIDTH] ALIGN(32);
static u16 (*cur)[SCREEN_WIDTH];
static u16 *vram[2];

void gfx_init(void)
{
    videoSetMode(MODE_5_2D);
    videoSetModeSub(MODE_5_2D);
    vramSetBankA(VRAM_A_MAIN_BG);
    vramSetBankC(VRAM_C_SUB_BG);
    vram[0] = bgGetGfxPtr(bgInit(3, BgType_Bmp16, BgSize_B16_256x256, 0, 0));
    vram[1] = bgGetGfxPtr(bgInitSub(3, BgType_Bmp16, BgSize_B16_256x256, 0, 0));
    lcdMainOnTop();
    cur = fb[0];
}

void gfx_target(int s) { cur = fb[s]; }
void gfx_depth(int depth) { (void)depth; }

void gfx_present(int s)
{
    DC_FlushRange(fb[s], sizeof(fb[s]));
    dmaCopyWords(3, fb[s], vram[s], sizeof(fb[s]));
}

void gfx_present_rows(int s, int rows)
{
    DC_FlushRange(fb[s], rows * SCREEN_WIDTH * 2);
    dmaCopyWords(3, fb[s], vram[s], rows * SCREEN_WIDTH * 2);
}

void gfx_fill(int x, int y, int w, int h, u16 c)
{
    if (x < 0) w += x, x = 0;
    if (y < 0) h += y, y = 0;
    if (x + w > SCREEN_WIDTH) w = SCREEN_WIDTH - x;
    if (y + h > SCREEN_HEIGHT) h = SCREEN_HEIGHT - y;
    for (; w > 0 && h > 0; h--, y++)
        for (u16 *p = &cur[y][x], *e = p + w; p < e;)
            *p++ = c;
}

u16 gfx_mix(u16 a, u16 b, int n)
{
    u16 out = BIT(15);
    for (int sh = 0; sh < 15; sh += 5)
        out |= (((a >> sh & 31) * (8 - n) + (b >> sh & 31) * n + 4) / 8) << sh;
    return out;
}

static const u8 *glyph_rows(const Font *f, uint32_t cp)
{
    int lo = 0, hi = f->count - 1;
    if (cp >= 32 && cp < 127 && f->cps[cp - 32] == cp)
        lo = hi = cp - 32;
    while (lo <= hi)
    {
        int mid = (lo + hi) / 2;
        if (f->cps[mid] == cp)
            return (const u8 *)&f->cps[f->count] + mid * f->h;
        if (f->cps[mid] < cp)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return NULL;
}

void gfx_glyph(const Font *f, int x, int y, uint32_t cp, u16 c, int attr)
{
    int w = f->w, h = f->h;
    if (x < 0 || x + w > SCREEN_WIDTH || y < 0 || y + h > SCREEN_HEIGHT)
        return;
    if (attr & AT_REVERSE)
    {
        gfx_fill(x, y, w, h, c);
        c = theme.background;
    }
    const u8 *g = glyph_rows(f, cp);
    if (!g)
    {
        if (cp != ' ')
            gfx_frame(x + 1, y + 2, w - 2, h - 4, c);
        return;
    }
    for (int r = 0; r < h; r++)
    {
        unsigned bits = g[r];
        if (attr & AT_BOLD)
            bits |= bits >> 1;
        u16 *p = &cur[y + r][x];
        for (int i = 0; i < w; i++, p++)
            if (bits & (0x80 >> i))
                *p = c;
    }
    if (attr & AT_UNDERLINE)
        gfx_fill(x, y + h - 1, w, 1, c);
}

Color gfx_rgb(uint32_t c)
{
    return BIT(15) | (c >> 19 & 31) | (c >> 11 & 31) << 5 | (c >> 3 & 31) << 10;
}
