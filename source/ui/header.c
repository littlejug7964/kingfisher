// SPDX-License-Identifier: MIT
// Header of the top screen: name, topic, battery, clock. The same on every console.
#include "ui.h"
#include <string.h>

#define PAUSE_MS 2500           // rest at both ends of a long topic
#define CHARS_PER_SECOND 6

static const Font *font;
static int width, height, scale;

static char topic[512];
static uint32_t topic_since;    // when it came on screen
static int topic_over;          // pixels that do not fit; 0: nothing moves
static int topic_shift;

static int battery = -1;
static bool charging;

static void draw_battery(int x, int y)
{
    // 11 x 8 with the contact at the right; wide mode pixels are half as wide
    int s = scale;
    Color c = charging ? theme.highlight : battery <= 1 ? theme.error : theme.dim;
    gfx_fill(x, y, 10 * s, 1, c);
    gfx_fill(x, y + 7, 10 * s, 1, c);
    gfx_fill(x, y, s, 8, c);
    gfx_fill(x + 9 * s, y, s, 8, c);
    gfx_fill(x + 10 * s, y + 2, s, 4, c);
    if (charging)
    {
        // A small bolt
        gfx_fill(x + 5 * s, y + 1, s, 2, c);
        gfx_fill(x + 3 * s, y + 3, 4 * s, 2, c);
        gfx_fill(x + 4 * s, y + 5, s, 2, c);
    }
    else
        gfx_fill(x + s, y + 1, battery * 2 * s, 6, c);
}

void header_draw(const Font *f, int w, int h, int s)
{
    font = f, width = w, height = h, scale = s;
    const Buffer *b = app.active;
    int fw = FONT_W(f), ty = 2;
    char t[sizeof(topic)] = "";
    ms_to_hm(plat_now_ms(), t);
    int clock_x = w - 4 * s - fw * 5, x1 = clock_x - fw;
    int battery_x = x1 - 11 * s;
    if (battery >= 0)
        x1 = battery_x - fw;

    int x0 = 4 * s;
    if (b)
    {
        int name = gfx_width(f, b->name), most = w > 256 ? w / 3 : w / 2;
        x0 += (name < most ? name : most / fw * fw) + fw;
    }

    gfx_fill(0, 0, w, h, theme.surface);
    gfx_depth(DEPTH_HEADER);
    char clock[8];
    str_copy(clock, sizeof(clock), t);
    t[0] = 0;
    if (b && b->topic)
        ui_topic(b, t, sizeof(t));
    else if (b && b->type >= BUF_CHANNEL)
        str_copy(t, sizeof(t), b->srv->name);
    if (strcmp(t, topic))
    {
        str_copy(topic, sizeof(topic), t);
        topic_since = plat_ticks_ms();
    }
    int over = gfx_width(f, topic) - (x1 - x0);
    topic_over = app.conf.scroll_topic && over > 0 ? over : 0;
    topic_shift = bounce(plat_ticks_ms() - topic_since, topic_over, CHARS_PER_SECOND * fw, PAUSE_MS);
    if (!topic_over)
        gfx_text(f, x0, ty, x1 - x0, topic, theme.dim, 0);
    else
    {
        // Letters may stick out at both ends; what is drawn next covers them
        int x = x0 - topic_shift;
        uint32_t cp;
        for (int l, i = 0; (l = utf8_decode(topic + i, &cp)) > 0 && x < x1; i += l, x += fw)
            if (x > x0 - fw)
                gfx_glyph(f, x, ty, cp, theme.dim, 0);
        gfx_fill(0, 0, x0, h, theme.surface);
        gfx_fill(x1, 0, w - x1, h, theme.surface);
    }
    if (b)
        gfx_text(f, 4 * s, ty, x0 - fw - 4 * s, b->name, theme.text, AT_BOLD);
    if (battery >= 0)
        draw_battery(battery_x, (h - 8) / 2);
    gfx_text(f, clock_x, ty, fw * 5, clock, theme.dim, 0);
    gfx_depth(DEPTH_TEXT);
}

void header_tick(void)
{
    if (!topic_over || bounce(plat_ticks_ms() - topic_since, topic_over, CHARS_PER_SECOND * FONT_W(font), PAUSE_MS)
                       == topic_shift)
        return;
    gfx_target(0);
    header_draw(font, width, height, scale);
    gfx_present_rows(0, height);
}

bool header_battery(void)
{
    bool now_charging = false;
    int now = battery_bars(&now_charging);
    if (now == battery && now_charging == charging)
        return false;
    battery = now;
    charging = now_charging;
    return true;
}
