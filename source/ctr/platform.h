// SPDX-License-Identifier: MIT
#pragma once
#include <3ds.h>

#define BOT_W   320             // touch screen
#define BOT_H   240
#define TAB_H   20
#define ROW_H   18
#define FOOT_H  24
#define KB_Y    73
#define KEY_H   33

// main.c
extern bool ctr_new;            // New 3DS / New 2DS XL
extern bool ctr_can_wide;       // everything but the original 2DS
extern bool ctr_can_3d;         // neither 2DS

float ctr_slider(void);         // for 3D, 0 to 1
