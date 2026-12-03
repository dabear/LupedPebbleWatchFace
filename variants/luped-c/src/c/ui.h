#pragma once
// The drawing primitives the face uses: the C counterparts of Poco's calls in
// main.js.in. The watch implements them in ui_pebble.c with the firmware calls
// Poco makes (poco-pebble.c); the host test runner records them in the
// goldens' format. Coordinates are doubles because the JavaScript passes
// fractional values (Poco truncates them, as the watch implementation does).
#include <stdbool.h>
#include <stdint.h>

typedef uint32_t UiColor;  // 0xRRGGBB, as makeColor(r, g, b)

typedef enum {
  UI_FONT_GOTHIC_BOLD_18,
  UI_FONT_GOTHIC_REGULAR_14,
  UI_FONT_GOTHIC_REGULAR_18,
  UI_FONT_GOTHIC_BOLD_24,
  UI_FONT_BITHAM_BLACK_30,
  UI_FONT_BITHAM_BOLD_42,
  UI_FONT_BITHAM_MEDIUM_42,
  UI_FONT_ROBOTO_BOLD_49,
  UI_FONT_COUNT
} UiFont;

int ui_width(void);
int ui_height(void);
bool ui_round(void);

// begin() with no arguments: the whole screen.
void ui_begin_full(void);
void ui_begin(double x, double y, double w, double h);
void ui_end(void);
// True when a transaction could not be recorded (the watch's display list is
// full): the face treats it as Poco's exceptions, and retries.
bool ui_failed(void);
// True (once) when queued frames that were never on screen had to be dropped
// to make room (the window covered by a pop-up doesn't render): the face then
// repaints everything instead of patching.
bool ui_take_lost(void);

double ui_text_width(const char *text, UiFont font);
void ui_draw_text(const char *text, UiFont font, UiColor color, double x, double y);
void ui_draw_line(double x0, double y0, double x1, double y1, UiColor color, double width);
void ui_draw_circle(UiColor color, double x, double y, double r, double from, double to);
void ui_fill_rect(UiColor color, double x, double y, double w, double h);
