// SPDX-License-Identifier: MIT
#pragma once
#include "../ui/ui.h"

extern int top_w;               // 400 or 800
extern const Font *font_panel;  // side panels and header of the top screen
void gfx_mode(bool wide);
void gfx_stereo(bool on);       // 3D: two pictures of 400 pixels side by side. Call gfx_target(0) after it
void gfx_interface(bool flat);  // back from that, as the settings and the slider want it. Call gfx_target(0) after it
void gfx_slider_tick(void);     // every frame
int  gfx_depth_now(void);
void gfx_present_part(int x, int y, int w, int h);          // of the top screen, like gfx_present_rows()
void gfx_dots(int x, int y, int w, const Color *dots);      // one row
Color gfx_dither(int x, int y, int r, int g, int b);        // 0-255; x, y: where it will be
void gfx_photo_row(int x, int y, int w, const u8 *rgb);   // 3 bytes per pixel
