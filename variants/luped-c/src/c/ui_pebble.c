// ui.h on the watch, with the firmware calls Poco makes (poco-pebble.c,
// commodettoPocoBlit-pebble.c), so the pixels are the JavaScript build's.
//
// Poco draws into the app framebuffer as soon as the script calls it, clipped
// to the begin() rectangle, and the framebuffer keeps everything else. A native
// app draws only inside layer update procs, so each begin()…end() transaction
// is recorded as a display list and replayed by one of a pool of child layers
// whose frame is the transaction's rectangle: the layer clips it as Poco's
// clip box did, and pixels outside every transaction keep their last frame
// (the window has no background fill).
#include <pebble.h>

#include "ui.h"

#define UI_TRANSACTIONS 8
#define UI_COMMANDS 320
#define UI_TEXT_BYTES 1536

typedef enum { OP_TEXT, OP_LINE, OP_CIRCLE, OP_RECT } Op;

typedef struct {
  uint8_t op, font;
  GColor8 color;
  int16_t a, b, c, d, e, f;
  uint16_t text;
} Command;

typedef struct {
  GRect rect;
  uint16_t first, count;
  uint16_t text;  // s_text_used when it began, to roll back
  bool pending;
} Transaction;

static Layer *s_layers[UI_TRANSACTIONS];
static Transaction s_transactions[UI_TRANSACTIONS];
static int s_transaction_count;
static Command *s_commands;
static int s_command_count;
static char *s_text;
static int s_text_used;
static bool s_open, s_failed, s_overflow, s_lost;
static Transaction *s_current;
static GSize s_size;
static GFont s_fonts[UI_FONT_COUNT];
static int16_t s_cap_offsets[UI_FONT_COUNT];

static const char *const FONT_KEYS[UI_FONT_COUNT] = {
    [UI_FONT_GOTHIC_BOLD_18] = FONT_KEY_GOTHIC_18_BOLD,
    [UI_FONT_GOTHIC_REGULAR_14] = FONT_KEY_GOTHIC_14,
    [UI_FONT_GOTHIC_REGULAR_18] = FONT_KEY_GOTHIC_18,
    [UI_FONT_GOTHIC_BOLD_24] = FONT_KEY_GOTHIC_24_BOLD,
    [UI_FONT_BITHAM_BLACK_30] = FONT_KEY_BITHAM_30_BLACK,
    [UI_FONT_BITHAM_BOLD_42] = FONT_KEY_BITHAM_42_BOLD,
    [UI_FONT_BITHAM_MEDIUM_42] = FONT_KEY_BITHAM_42_MEDIUM_NUMBERS,
    [UI_FONT_ROBOTO_BOLD_49] = FONT_KEY_ROBOTO_BOLD_SUBSET_49,
};

static GFont font_for(UiFont font) {
  if (!s_fonts[font]) {
    s_fonts[font] = fonts_get_system_font(FONT_KEYS[font]);
    // fonts_get_font_cap_offset (not in the SDK): max_height * 22 / 100, and
    // a single line's laid-out height is max_height.
    GSize line = graphics_text_layout_get_content_size("0", s_fonts[font], GRect(0, 0, 10000, 1000),
                                                       GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft);
    s_cap_offsets[font] = (int16_t)(line.h * 22 / 100);
  }
  return s_fonts[font];
}

int ui_width(void) { return s_size.w; }
int ui_height(void) { return s_size.h; }
bool ui_round(void) { return PBL_IF_ROUND_ELSE(true, false); }
bool ui_take_lost(void) {
  bool lost = s_lost;
  s_lost = false;
  return lost;
}

bool ui_failed(void) {
  bool failed = s_failed;
  s_failed = false;
  return failed;
}

static GColor8 color8(UiColor c) { return GColorFromRGB((c >> 16) & 255, (c >> 8) & 255, c & 255); }

// xsmcToInteger: truncation toward zero.
static int16_t to_int(double v) {
  if (v != v) return 0;
  if (v > 32767) return 32767;
  if (v < -32768) return -32768;
  return (int16_t)(int32_t)v;
}

static bool all_drawn(void) {
  for (int i = 0; i < s_transaction_count; i++)
    if (s_transactions[i].pending) return false;
  return true;
}

static void begin_rect(GRect rect, bool full) {
  // begin() with no arguments starts a frame that repaints the whole screen
  // (face() fills it first), so frames queued but not yet drawn are superseded:
  // dropping them keeps bursts (resize animation, launch) from filling the pool.
  if (!s_open && full) {
    for (int i = 0; i < s_transaction_count; i++) {
      s_transactions[i].pending = false;
      if (s_layers[i]) layer_set_hidden(s_layers[i], true);
    }
  }
  if (!s_open && all_drawn()) {
    // Everything recorded so far is on screen: start over.
    s_transaction_count = 0;
    s_command_count = 0;
    s_text_used = 0;
  }
  s_open = true;
  s_overflow = false;
  if (s_transaction_count == UI_TRANSACTIONS) {
    // Every layer holds a frame not yet drawn: the window isn't rendering
    // (a pop-up covers it). Drop them all, fail this one, and let the face
    // repaint the whole screen, which then fits.
    for (int i = 0; i < s_transaction_count; i++) {
      s_transactions[i].pending = false;
      if (s_layers[i]) layer_set_hidden(s_layers[i], true);
    }
    s_transaction_count = 0;
    s_command_count = 0;
    s_text_used = 0;
    s_lost = true;
    s_overflow = true;
    s_current = NULL;
    return;
  }
  // Only the part on screen is drawn (and a layer with an empty frame may
  // never run its update proc, which would keep it pending for good).
  grect_clip(&rect, &GRect(0, 0, s_size.w, s_size.h));
  s_current = &s_transactions[s_transaction_count++];
  s_current->rect = rect;
  s_current->first = (uint16_t)s_command_count;
  s_current->text = (uint16_t)s_text_used;
  s_current->count = 0;
  s_current->pending = false;
}

void ui_begin_full(void) { begin_rect(GRect(0, 0, s_size.w, s_size.h), true); }

void ui_begin(double x, double y, double w, double h) { begin_rect(GRect(to_int(x), to_int(y), to_int(w), to_int(h)), false); }

void ui_end(void) {
  s_open = false;
  if (s_overflow || !s_current) {
    // Poco throws when its display list is full; the face retries in 1 s.
    APP_LOG(APP_LOG_LEVEL_WARNING, "Display list full: %d transactions, %d commands, %d text bytes",
            s_transaction_count, s_command_count, s_text_used);
    s_failed = true;
    if (s_current) {
      s_command_count = s_current->first;
      s_text_used = s_current->text;
      s_transaction_count--;
    }
    s_current = NULL;
    return;
  }
  if (s_current->rect.size.w <= 0 || s_current->rect.size.h <= 0) {
    // Nothing of it is on screen: drop it rather than leave it pending.
    s_command_count = s_current->first;
    s_text_used = s_current->text;
    s_transaction_count--;
    s_current = NULL;
    return;
  }
  int index = (int)(s_current - s_transactions);
  Layer *layer = s_layers[index];
  if (!layer) {
    // No memory for this layer at start: the frame can't be shown.
    s_failed = true;
    s_command_count = s_current->first;
    s_text_used = s_current->text;
    s_transaction_count--;
    s_current = NULL;
    return;
  }
  GRect r = s_current->rect;
  layer_set_frame(layer, r);
  // Draw in screen coordinates: the drawing box starts at the screen's origin.
  layer_set_bounds(layer, GRect(-r.origin.x, -r.origin.y, s_size.w, s_size.h));
  layer_set_hidden(layer, false);
  s_current->pending = true;
  s_current = NULL;
  layer_mark_dirty(layer);
}

static Command *add(Op op) {
  if (!s_current || !s_commands || s_command_count == UI_COMMANDS) {
    s_overflow = true;
    return NULL;
  }
  Command *c = &s_commands[s_command_count++];
  s_current->count++;
  c->op = op;
  return c;
}

double ui_text_width(const char *text, UiFont font) {
  GSize size = graphics_text_layout_get_content_size(text, font_for(font), GRect(0, 0, 10000, 100),
                                                     GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft);
  return size.w;
}

void ui_draw_text(const char *text, UiFont font, UiColor color, double x, double y) {
  size_t len = strlen(text);
  if (!s_text || s_text_used + (int)len + 1 > UI_TEXT_BYTES) {
    s_overflow = true;
    return;
  }
  Command *c = add(OP_TEXT);
  if (!c) return;
  font_for(font);
  c->font = font;
  c->color = color8(color);
  c->a = to_int(x);
  c->b = to_int(y);
  c->text = (uint16_t)s_text_used;
  memcpy(s_text + s_text_used, text, len + 1);
  s_text_used += (int)len + 1;
}

void ui_draw_line(double x0, double y0, double x1, double y1, UiColor color, double width) {
  Command *c = add(OP_LINE);
  if (!c) return;
  c->color = color8(color);
  c->a = to_int(x0);
  c->b = to_int(y0);
  c->c = to_int(x1);
  c->d = to_int(y1);
  c->e = to_int(width);
}

void ui_draw_circle(UiColor color, double x, double y, double r, double from, double to) {
  Command *c = add(OP_CIRCLE);
  if (!c) return;
  c->color = color8(color);
  c->a = to_int(x);
  c->b = to_int(y);
  c->c = to_int(r);
  c->d = to_int(from);
  c->e = to_int(to);
}

void ui_fill_rect(UiColor color, double x, double y, double w, double h) {
  Command *c = add(OP_RECT);
  if (!c) return;
  c->color = color8(color);
  c->a = to_int(x);
  c->b = to_int(y);
  c->c = to_int(w);
  c->d = to_int(h);
}

static void replay(GContext *ctx, const Command *c) {
  switch (c->op) {
    case OP_TEXT: {
      GFont font = s_fonts[c->font];
      // y + yOrigin - cap offset + 1 (the leading modFindPebbleFont adds).
      GRect box = GRect(c->a, c->b - s_cap_offsets[c->font] + 1, 10000, 127);
      graphics_context_set_text_color(ctx, c->color);
      graphics_draw_text(ctx, s_text + c->text, font, box, GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft,
                         NULL);
      break;
    }
    case OP_LINE:
      graphics_context_set_stroke_color(ctx, c->color);
      graphics_context_set_stroke_width(ctx, (uint8_t)c->e);
      graphics_draw_line(ctx, GPoint(c->a, c->b), GPoint(c->c, c->d));
      break;
    case OP_CIRCLE: {
      int radius = c->c;
      GRect r = GRect(c->a - radius, c->b - radius, radius << 1, radius << 1);
      int32_t inset = r.size.h > r.size.w ? r.size.h : r.size.w;
      if (inset < 0) inset = -inset;
      graphics_context_set_fill_color(ctx, c->color);
      graphics_fill_radial(ctx, r, GOvalScaleModeFillCircle, (uint16_t)inset, DEG_TO_TRIGANGLE(c->d),
                           DEG_TO_TRIGANGLE(c->e));
      break;
    }
    case OP_RECT:
      graphics_context_set_fill_color(ctx, c->color);
      graphics_fill_rect(ctx, GRect(c->a, c->b, (uint16_t)c->c, (uint16_t)c->d), 0, GCornerNone);
      break;
  }
}

static void update_proc(Layer *layer, GContext *ctx) {
  int index = *(int *)layer_get_data(layer);
  if (index >= s_transaction_count) return;
  Transaction *t = &s_transactions[index];
  // A redraw the system asked for (no new transaction): keep the framebuffer.
  if (!t->pending) return;
  for (int i = 0; i < t->count; i++) replay(ctx, &s_commands[t->first + i]);
  t->pending = false;
}

void ui_pebble_init(Layer *root) {
  // On the heap: the app image's static size is capped at 64 KB.
  s_commands = malloc(sizeof(Command) * UI_COMMANDS);
  s_text = malloc(UI_TEXT_BYTES);
  s_size = layer_get_bounds(root).size;
  for (int i = 0; i < UI_TRANSACTIONS; i++) {
    s_layers[i] = layer_create_with_data(GRect(0, 0, 0, 0), sizeof(int));
    if (!s_layers[i]) continue;  // ui_end then fails the transactions it would hold
    *(int *)layer_get_data(s_layers[i]) = i;
    layer_set_update_proc(s_layers[i], update_proc);
    layer_set_hidden(s_layers[i], true);
    layer_add_child(root, s_layers[i]);
  }
}

void ui_pebble_deinit(void) {
  for (int i = 0; i < UI_TRANSACTIONS; i++)
    if (s_layers[i]) layer_destroy(s_layers[i]);
  free(s_commands);
  free(s_text);
}
