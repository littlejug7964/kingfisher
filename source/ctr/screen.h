// SPDX-License-Identifier: MIT
#pragma once
#include "../ui/ui.h"

extern int top_w;               // 400 or 800
extern const Font *font_panel;  // side panels and header of the top screen
void gfx_mode(bool wide);
void gfx_present_part(int x, int y, int w, int h);          // of the top screen, like gfx_present_rows()
void gfx_dots(int x, int y, int w, const Color *dots);      // one row
Color gfx_dither(int x, int y, int r, int g, int b);        // 0-255; x, y: where it will be
void gfx_photo_row(int x, int y, int w, const u8 *rgb);   // 3 bytes per pixel
