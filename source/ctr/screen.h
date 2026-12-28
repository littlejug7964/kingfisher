// SPDX-License-Identifier: MIT
#pragma once
#include "../ui/ui.h"

extern int top_w;               // 400 or 800
extern const Font *font_panel;  // side panels and header of the top screen
void gfx_mode(bool wide);
void gfx_photo_row(int x, int y, int w, const u8 *rgb);   // 3 bytes per pixel
