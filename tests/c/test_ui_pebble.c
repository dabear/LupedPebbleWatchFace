// ui_pebble.c's display-list and clip-layer logic, on the host against
// tests/c/pebble_stub/pebble.h: transactions draw in screen coordinates inside
// their clip, in order, once; system redraws draw nothing; empty or off-screen
// transactions never stall the pool; overflowing it fails the frame (the face
// retries) and recovers once the queued frames are on screen.
#include <assert.h>
#include <pebble.h>

#include "ui.h"

void ui_pebble_init(Layer *root);
void ui_pebble_deinit(void);

int stub_log_count;

// ---- stub SDK ----------------------------------------------------------------

struct StubFont {
  int unused;
};
static struct StubFont s_font;

struct StubLayer {
  GRect frame, bounds;
  bool hidden;
  LayerUpdateProc proc;
  Layer *children[16];
  int child_count;
  char data[16];
};

struct StubContext {
  GPoint offset;
  GRect clip;
};

static char s_log[16384];
static size_t s_log_len;

static void logf_(const char *fmt, int a, int b, int c, int d, GRect clip) {
  s_log_len += (size_t)snprintf(s_log + s_log_len, sizeof(s_log) - s_log_len, fmt, a, b, c, d);
  s_log_len += (size_t)snprintf(s_log + s_log_len, sizeof(s_log) - s_log_len, " clip %d %d %d %d;", clip.origin.x,
                                clip.origin.y, clip.size.w, clip.size.h);
}

GFont fonts_get_system_font(const char *key) {
  (void)key;
  return &s_font;
}

GSize graphics_text_layout_get_content_size(const char *text, GFont font, GRect box, GTextOverflowMode overflow,
                                            GTextAlignment alignment) {
  (void)font, (void)box, (void)overflow, (void)alignment;
  return (GSize){(int16_t)(strlen(text) * 10), 22};  // cap offset 22 * 22 / 100 = 4
}

void grect_clip(GRect *rect, const GRect *clipper) {
  int x0 = rect->origin.x > clipper->origin.x ? rect->origin.x : clipper->origin.x;
  int y0 = rect->origin.y > clipper->origin.y ? rect->origin.y : clipper->origin.y;
  int x1 = rect->origin.x + rect->size.w, cx1 = clipper->origin.x + clipper->size.w;
  int y1 = rect->origin.y + rect->size.h, cy1 = clipper->origin.y + clipper->size.h;
  if (cx1 < x1) x1 = cx1;
  if (cy1 < y1) y1 = cy1;
  *rect = GRect(x0, y0, x1 > x0 ? x1 - x0 : 0, y1 > y0 ? y1 - y0 : 0);
}

Layer *layer_create_with_data(GRect frame, size_t data_size) {
  assert(data_size <= 16);
  Layer *layer = calloc(1, sizeof(Layer));
  layer->frame = frame;
  layer->bounds = GRect(0, 0, frame.size.w, frame.size.h);
  return layer;
}
void *layer_get_data(const Layer *layer) { return (void *)layer->data; }
void layer_set_update_proc(Layer *layer, LayerUpdateProc proc) { layer->proc = proc; }
void layer_set_hidden(Layer *layer, bool hidden) { layer->hidden = hidden; }
void layer_add_child(Layer *parent, Layer *child) { parent->children[parent->child_count++] = child; }
void layer_set_frame(Layer *layer, GRect frame) { layer->frame = frame; }
void layer_set_bounds(Layer *layer, GRect bounds) { layer->bounds = bounds; }
GRect layer_get_bounds(const Layer *layer) { return layer->bounds; }
void layer_mark_dirty(Layer *layer) { (void)layer; }
void layer_destroy(Layer *layer) { free(layer); }

void graphics_context_set_text_color(GContext *ctx, GColor color) { (void)ctx, (void)color; }
void graphics_context_set_stroke_color(GContext *ctx, GColor color) { (void)ctx, (void)color; }
void graphics_context_set_stroke_width(GContext *ctx, uint8_t width) { (void)ctx, (void)width; }
void graphics_context_set_fill_color(GContext *ctx, GColor color) { (void)ctx, (void)color; }

void graphics_draw_text(GContext *ctx, const char *text, GFont font, GRect box, GTextOverflowMode overflow,
                        GTextAlignment alignment, void *attributes) {
  (void)text, (void)font, (void)overflow, (void)alignment, (void)attributes;
  logf_("text %d %d %d %d", ctx->offset.x + box.origin.x, ctx->offset.y + box.origin.y, box.size.w, box.size.h,
        ctx->clip);
}
void graphics_draw_line(GContext *ctx, GPoint p0, GPoint p1) {
  logf_("line %d %d %d %d", ctx->offset.x + p0.x, ctx->offset.y + p0.y, ctx->offset.x + p1.x, ctx->offset.y + p1.y,
        ctx->clip);
}
void graphics_fill_radial(GContext *ctx, GRect rect, GOvalScaleMode mode, uint16_t inset, int32_t from, int32_t to) {
  (void)mode, (void)inset, (void)from, (void)to;
  logf_("radial %d %d %d %d", ctx->offset.x + rect.origin.x, ctx->offset.y + rect.origin.y, rect.size.w, rect.size.h,
        ctx->clip);
}
void graphics_fill_rect(GContext *ctx, GRect rect, uint16_t radius, GCornerMask corners) {
  (void)radius, (void)corners;
  logf_("rect %d %d %d %d", ctx->offset.x + rect.origin.x, ctx->offset.y + rect.origin.y, rect.size.w, rect.size.h,
        ctx->clip);
}

// A render pass as PebbleOS runs it: children in order, hidden ones and empty
// frames skipped, the drawing box at frame + bounds origin, clipped to the frame.
static Layer s_root;
static void render_pass(void) {
  s_log_len = 0;
  s_log[0] = 0;
  for (int i = 0; i < s_root.child_count; i++) {
    Layer *layer = s_root.children[i];
    if (layer->hidden || layer->frame.size.w <= 0 || layer->frame.size.h <= 0) continue;
    GContext ctx = {
        GPoint(layer->frame.origin.x + layer->bounds.origin.x, layer->frame.origin.y + layer->bounds.origin.y),
        layer->frame};
    layer->proc(layer, &ctx);
  }
}

#define EXPECT_LOG(expected)                                                         \
  do {                                                                               \
    if (strcmp(s_log, expected) != 0) {                                              \
      fprintf(stderr, "line %d:\n  got      %s\n  expected %s\n", __LINE__, s_log, expected); \
      exit(1);                                                                       \
    }                                                                                \
  } while (0)

int main(void) {
  s_root.bounds = GRect(0, 0, 200, 228);
  ui_pebble_init(&s_root);

  // A whole frame: screen coordinates, text box at y - cap offset + 1.
  ui_begin_full();
  ui_fill_rect(0xeaf7ed, 0, 0, 200, 228);
  ui_draw_text("12:00", UI_FONT_BITHAM_BLACK_30, 0xffffff, 10.9, 50.5);
  ui_end();
  assert(!ui_failed());
  render_pass();
  EXPECT_LOG("rect 0 0 200 228 clip 0 0 200 228;text 10 47 10000 127 clip 0 0 200 228;");

  // A system redraw with nothing new draws nothing (the framebuffer keeps it).
  render_pass();
  EXPECT_LOG("");

  // A partial transaction draws at its screen place, clipped to its rectangle.
  ui_begin(155, 4, 45, 24);
  ui_fill_rect(0xeaf7ed, 155, 4, 45, 24);
  ui_draw_circle(0x00aa00, 164, 16, 6, 0, 360);
  ui_end();
  render_pass();
  EXPECT_LOG("rect 155 4 45 24 clip 155 4 45 24;radial 158 10 12 12 clip 155 4 45 24;");

  // Two transactions before a pass: both, in order.
  ui_begin(0, 198, 58, 30);
  ui_fill_rect(0x051a24, 0, 198, 58, 30);
  ui_end();
  ui_begin(57, 198, 86, 30);
  ui_draw_line(60, 200, 70, 210, 0xffffff, 2);
  ui_end();
  render_pass();
  EXPECT_LOG("rect 0 198 58 30 clip 0 198 58 30;line 60 200 70 210 clip 57 198 86 30;");

  // Off-screen parts are clipped away; empty and off-screen transactions are
  // dropped instead of staying pending (which would block every later frame).
  for (int cycle = 0; cycle < 20; cycle++) {
    ui_begin(10, 10, 0, 5);
    ui_fill_rect(0, 10, 10, 0, 5);
    ui_end();
    ui_begin(-50, -50, 20, 20);
    ui_fill_rect(0, -50, -50, 20, 20);
    ui_end();
    ui_begin(190, 220, 30, 30);
    ui_fill_rect(0, 190, 220, 30, 30);
    ui_end();
    assert(!ui_failed());
    render_pass();
    EXPECT_LOG("rect 190 220 30 30 clip 190 220 10 8;");
  }

  // More transactions than layers before a pass: the extra frame fails (the
  // face retries it), the queued ones still draw, and the next frame works.
  for (int i = 0; i < 8; i++) {
    ui_begin(i * 10, 0, 10, 10);
    ui_fill_rect(0, i * 10, 0, 10, 10);
    ui_end();
    assert(!ui_failed());
  }
  ui_begin(100, 0, 10, 10);
  ui_fill_rect(0, 100, 0, 10, 10);
  ui_end();
  assert(ui_failed());
  render_pass();
  assert(strstr(s_log, "rect 70 0 10 10") && !strstr(s_log, "rect 100 0"));
  ui_begin_full();
  ui_fill_rect(0, 0, 0, 1, 1);
  ui_end();
  assert(!ui_failed());
  render_pass();
  EXPECT_LOG("rect 0 0 1 1 clip 0 0 200 228;");

  // A full frame supersedes queued frames not yet drawn (a resize burst):
  // many full frames before one pass never overflow, and only the last draws.
  for (int i = 0; i < 20; i++) {
    ui_begin(0, 198, 10, 10);
    ui_fill_rect(0, 0, 198, 10, 10);
    ui_end();
    ui_begin_full();
    ui_fill_rect(0, i, 0, 1, 1);
    ui_end();
    assert(!ui_failed());
  }
  render_pass();
  EXPECT_LOG("rect 19 0 1 1 clip 0 0 200 228;");

  // Too many commands for one frame: it fails and leaves nothing half-drawn.
  int before = stub_log_count;
  ui_begin_full();
  for (int i = 0; i < 400; i++) ui_fill_rect(0, i % 200, 0, 1, 1);
  ui_end();
  assert(ui_failed());
  assert(stub_log_count == before + 1);
  render_pass();
  EXPECT_LOG("");
  ui_begin(0, 0, 5, 5);
  ui_fill_rect(0, 0, 0, 5, 5);
  ui_end();
  assert(!ui_failed());
  render_pass();
  EXPECT_LOG("rect 0 0 5 5 clip 0 0 5 5;");

  // A failed frame gives back its text bytes too: with a frame still queued,
  // a failed text-heavy frame must not leave the next one without room.
  {
    char line[1001];
    memset(line, 'x', 1000);
    line[1000] = 0;
    ui_begin(0, 0, 5, 5);
    ui_fill_rect(0, 0, 0, 5, 5);
    ui_end();
    ui_begin(0, 10, 5, 5);
    ui_draw_text(line, UI_FONT_GOTHIC_REGULAR_14, 0, 0, 10);
    for (int i = 0; i < 400; i++) ui_fill_rect(0, 0, 10, 1, 1);
    ui_end();
    assert(ui_failed());
    ui_begin(0, 20, 5, 5);
    ui_draw_text(line, UI_FONT_GOTHIC_REGULAR_14, 0, 0, 20);
    ui_end();
    assert(!ui_failed());
    render_pass();
  }

  ui_pebble_deinit();
  puts("ui_pebble: display list and clip layers OK");
  return 0;
}
