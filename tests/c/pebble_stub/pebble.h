#pragma once
// The few SDK declarations ui_pebble.c uses, for test_ui_pebble.c on the host:
// layers keep their frame, bounds, hidden flag and update proc, and the
// graphics calls record what they would draw in screen coordinates.
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  int16_t x, y;
} GPoint;
typedef struct {
  int16_t w, h;
} GSize;
typedef struct {
  GPoint origin;
  GSize size;
} GRect;
typedef union {
  uint8_t argb;
} GColor8;
typedef GColor8 GColor;
typedef struct StubFont *GFont;
typedef struct StubContext GContext;
typedef struct StubLayer Layer;
typedef void (*LayerUpdateProc)(Layer *layer, GContext *ctx);
typedef enum { GTextOverflowModeTrailingEllipsis } GTextOverflowMode;
typedef enum { GTextAlignmentLeft } GTextAlignment;
typedef enum { GOvalScaleModeFillCircle } GOvalScaleMode;
typedef enum { GCornerNone } GCornerMask;

#define GRect(x, y, w, h) ((GRect){{(x), (y)}, {(w), (h)}})
#define GPoint(x, y) ((GPoint){(x), (y)})
#define GColorFromRGB(r, g, b) ((GColor8){.argb = (uint8_t)(0xc0 | (((r) >> 6) << 4) | (((g) >> 6) << 2) | ((b) >> 6))})
#define TRIG_MAX_ANGLE 0x10000
#define DEG_TO_TRIGANGLE(angle) (((angle) * TRIG_MAX_ANGLE) / 360)
#define PBL_IF_ROUND_ELSE(a, b) (b)
#define APP_LOG(level, ...) (stub_log_count++)
#define APP_LOG_LEVEL_WARNING 1
#define APP_LOG_LEVEL_INFO 2

#define FONT_KEY_GOTHIC_18_BOLD "GOTHIC_18_BOLD"
#define FONT_KEY_GOTHIC_14 "GOTHIC_14"
#define FONT_KEY_GOTHIC_18 "GOTHIC_18"
#define FONT_KEY_GOTHIC_24_BOLD "GOTHIC_24_BOLD"
#define FONT_KEY_BITHAM_30_BLACK "BITHAM_30_BLACK"
#define FONT_KEY_BITHAM_42_BOLD "BITHAM_42_BOLD"
#define FONT_KEY_BITHAM_42_MEDIUM_NUMBERS "BITHAM_42_MEDIUM_NUMBERS"
#define FONT_KEY_ROBOTO_BOLD_SUBSET_49 "ROBOTO_BOLD_SUBSET_49"

extern int stub_log_count;

GFont fonts_get_system_font(const char *key);
GSize graphics_text_layout_get_content_size(const char *text, GFont font, GRect box, GTextOverflowMode overflow,
                                            GTextAlignment alignment);
void grect_clip(GRect *rect, const GRect *clipper);

Layer *layer_create_with_data(GRect frame, size_t data_size);
void *layer_get_data(const Layer *layer);
void layer_set_update_proc(Layer *layer, LayerUpdateProc proc);
void layer_set_hidden(Layer *layer, bool hidden);
void layer_add_child(Layer *parent, Layer *child);
void layer_set_frame(Layer *layer, GRect frame);
void layer_set_bounds(Layer *layer, GRect bounds);
GRect layer_get_bounds(const Layer *layer);
void layer_mark_dirty(Layer *layer);
void layer_destroy(Layer *layer);

void graphics_context_set_text_color(GContext *ctx, GColor color);
void graphics_context_set_stroke_color(GContext *ctx, GColor color);
void graphics_context_set_stroke_width(GContext *ctx, uint8_t width);
void graphics_context_set_fill_color(GContext *ctx, GColor color);
void graphics_draw_text(GContext *ctx, const char *text, GFont font, GRect box, GTextOverflowMode overflow,
                        GTextAlignment alignment, void *attributes);
void graphics_draw_line(GContext *ctx, GPoint p0, GPoint p1);
void graphics_fill_radial(GContext *ctx, GRect rect, GOvalScaleMode mode, uint16_t inset, int32_t from, int32_t to);
void graphics_fill_rect(GContext *ctx, GRect rect, uint16_t radius, GCornerMask corners);

// Test hooks (pebble_stub.c).
extern char stub_log[16384];
extern char stub_texts[4096];
Layer *stub_root(int width, int height);  // the window's root layer, emptied
void stub_render_pass(void);
