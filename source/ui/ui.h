// SPDX-License-Identifier: MIT
// What the shared interface code needs from a console, and offers to it.
#pragma once
#include "../core/core.h"
#ifdef __3DS__
#include "../ctr/platform.h"
#else
#include "../nds/platform.h"
#endif

// ---------------------------------------------------------------- drawing (gfx.c of each console)

typedef u16 Color;              // native pixel format of the console
typedef struct Font Font;       // starts with FontHead
typedef struct { uint8_t w, h; uint16_t count; } FontHead;
#define FONT_W(f) (((const FontHead *)(f))->w)
#define FONT_H(f) (((const FontHead *)(f))->h)

extern const Font *font_ui;             // bottom screen, menus
extern const Font *font_tiny;           // status line
const Font *gfx_chat_font(bool small);  // conversation text

typedef struct
{
    Color background, surface, text, dim, accent, highlight, error, border;
    Color button, timestamp, action, url;
    Color tint;                 // background of highlighted lines
    Color nicks[12];
    bool  light;
} Theme;
extern Theme theme;
extern const char *const theme_names[];
void theme_load(void);

enum { AT_BOLD = 1, AT_UNDERLINE = 2, AT_REVERSE = 4 };

void  gfx_init(void);
void  gfx_target(int screen);           // 0 top, 1 bottom
void  gfx_present(int screen);
void  gfx_present_rows(int screen, int rows);   // only the first rows, right after gfx_present or later
Color gfx_rgb(uint32_t rgb24);
Color gfx_mix(Color a, Color b, int eighths);   // a, moved towards b
void  gfx_fill(int x, int y, int w, int h, Color c);

// The 3D interface of the 3DS: what is drawn next stands this far in front of the screen, or behind it if negative.
// In pixels between the eyes with the slider all the way up. Ignored elsewhere; gfx_target() resets it
enum { DEPTH_PANEL = -6, DEPTH_TEXT = 0, DEPTH_PREVIEW = 3, DEPTH_HEADER = 4, DEPTH_MENTION = 6, DEPTH_PICKED = 8 };
void  gfx_depth(int depth);
void  gfx_glyph(const Font *f, int x, int y, uint32_t cp, Color c, int attr);

// ---------------------------------------------------------------- theme.c

void gfx_frame(int x, int y, int w, int h, Color c);
int  gfx_text(const Font *f, int x, int y, int maxw, const char *s, Color c, int attr); // width used
int  gfx_width(const Font *f, const char *s);
void gfx_center(const Font *f, int x, int y, int w, const char *s, Color c, int attr);
Color nick_color(const char *nick);

// ---------------------------------------------------------------- chat.c

void chat_draw(int x0, int y0, int x1, int y1);     // active buffer into the current target
bool chat_scroll(int lines);                        // true when anything moved

// One part of one message can be picked: it is marked, and stays so until it is gone or another buffer opens
typedef enum { PART_NICK, PART_TEXT, PART_LINK, PART_CHANNEL } PartKind;
bool chat_select(void);                             // the lowest message in view. false: there is none
void chat_select_message(int dir);                  // -1 older, 1 newer
void chat_select_part(int dir);                     // within the message
void chat_select_end(void);
bool chat_selecting(void);
bool chat_selected(PartKind *kind, char *out, size_t size, bool *more);     // more: than one part

// ---------------------------------------------------------------- header.c

void header_draw(const Font *f, int w, int h, int s);   // s: pixels per normal pixel, 2 in wide mode
void header_tick(void);                 // every frame while the header is visible: moves long topics
bool header_battery(void);              // asks the console; true when the header needs a redraw

// ---------------------------------------------------------------- input, sound, lid (input.c of each console)

typedef struct
{
    u32  held;                          // KEY_* bits, KEY_TOUCH included; ui.c does the rest
    int  x, y;                          // valid while KEY_TOUCH is held
    bool closed;                        // lid
} Input;

void input_init(void);
void input_read(Input *in);
void screens_on(bool on);
void beep_start(void);
void beep_tick(void);                   // once per frame
void led_show(int color);               // pulses in one of led_names; 0: off. Only the 3DS
int  battery_bars(bool *charging);      // 0-4, or -1: nothing worth showing

// ---------------------------------------------------------------- network link

bool link_text(char *out, size_t size, bool *bad);  // true: something to say, i.e. not online

// ---------------------------------------------------------------- storage

bool  storage_init(void);               // false: nothing can be saved
const char *storage_error(void);        // why, in words
void  storage_diagnose(void);
char *storage_read(const char *name);   // malloc'd, or NULL
bool  storage_write(const char *name, const char *text);
const char *storage_dir(void);

// ---------------------------------------------------------------- start.c, in this order

bool app_load_config(void);             // false: no card
void app_welcome(bool card);
void app_start_network(void);
void app_clock_tick(void);              // every frame

// ---------------------------------------------------------------- ui.c

typedef enum { TAB_CHAT, TAB_BUFFERS, TAB_USERS, TAB_MENU } Tab;
typedef enum { MODE_NORMAL, MODE_FORM, MODE_WIFI, MODE_DIALOG, MODE_LIST, MODE_PICTURE } Mode;
typedef enum { F_TEXT, F_SECRET, F_BOOL, F_NUMBER } FieldType;
typedef struct { const char *label; FieldType type; char value[200]; } Field;

typedef struct                          // for top.c of each console
{
    Mode mode;
    const Field *fields;
    int  nfields, field;
    const char *text;                   // composer, or the field being edited
    const char *form_title, *form_hint, *form_error;
} UiView;

void ui_init(void);
void ui_frame(void);                    // input + drawing, once per vblank
void ui_view(UiView *v);
void ui_dirty(void);
void ui_draw_top(void);                 // top.c
// Status line text; false when there is nothing to say
bool ui_status(Buffer *b, char *out, size_t size, Color *c);
void ui_topic(const Buffer *b, char *out, size_t size);     // without formatting codes
void ui_plain(const char *in, char *out, size_t size);  // without formatting codes
void ui_wrapped(const Font *f, int x, int y, int cols, const char *s, Color c);
void ui_buffer_row(const Font *f, int x0, int y, int w, int h, Buffer *b);
void ui_beep(void);

// ---------------------------------------------------------------- previews in the conversation (3DS: preview.c)

int  preview_rows(int line);            // lines of this height that one takes. 0: this console has none
// Its place starts at x, y, but only y0 to y1 may be drawn on; back shows through its holes. false: there is nothing to show, now or later
bool preview_draw(const char *url, int len, int x, int y, int y0, int y1, Color back);
bool preview_tick(void);                // every frame; loads what is on screen. true: draw the conversation again
void preview_animate(void);             // every frame in which nothing else was drawn
void preview_begin(void);               // before the top screen is drawn, whatever is on it

// ---------------------------------------------------------------- pictures from the web (3DS: picture.c)

typedef enum { PICTURE_NONE, PICTURE_LOADING, PICTURE_DECODING, PICTURE_SHOWN, PICTURE_FAILED } PictureState;
bool picture_can(void);                 // false: this console has no memory for it, the rest does nothing
// Or the path of a file, from "sdmc:/" on, or CREDITS for the photo on that page (on every console)
#define CREDITS "credits"
void picture_open(const char *url);
void picture_close(void);
PictureState picture_tick(char *text, size_t size, bool *redraw);   // every frame while open; text: what to say about it
bool picture_move(int dx, int dy);      // in pixels of the normal top screen. true: draw again
bool picture_zoom(int dir);             // 1 in, -1 out, 0 the next step
bool picture_behind(void);              // another colour behind a transparent one
void picture_save(const char *url);     // to the SD card, once. The address only gives the name
const u8 *picture_file(int *size);      // to share it: without the number of the console. NULL: none is shown
int  gallery_open(void);                // looks for pictures on the SD card, returns how many
const char *gallery_name(int i);
int  gallery_folders(void);
int  gallery_folder(int at, int go);     // where the next (1) or previous (-1) folder starts        // with its folder, newest first
void gallery_close(void);

// ---------------------------------------------------------------- taking photos (3DS: camera.c)

typedef enum { CAMERA_OFF, CAMERA_STARTING, CAMERA_VIEW, CAMERA_TAKING, CAMERA_TAKEN, CAMERA_FAILED } CameraState;
bool camera_likes_3d(void);             // photos are in 3D unless turned off: this console can show them
void camera_open(bool inside, bool in_3d);      // in_3d: with both outer cameras
void camera_close(void);
void camera_pause(bool pause);          // while the lid is closed or the HOME Menu is open
void camera_shoot(void);
CameraState camera_tick(const char **why, bool *redraw);        // every frame while open; why: it failed
const char *camera_photo(void);         // where it was saved, once taken
bool camera_draw(void);                 // like picture_draw()
bool picture_draw(void);                // on the whole top screen; false while there is nothing to show
