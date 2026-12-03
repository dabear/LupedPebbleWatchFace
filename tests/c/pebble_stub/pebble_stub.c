// The stub SDK's state, for tests: stub_render_pass() runs a PebbleOS render
// pass over stub_root's children; stub_log records what it drew in screen
// coordinates, stub_texts the strings drawn ("a|b|").
#include <assert.h>
#include <pebble.h>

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

char stub_log[16384];
static size_t s_log_len;
char stub_texts[4096];
static size_t s_texts_len;

static void logf_(const char *fmt, int a, int b, int c, int d, GRect clip) {
  s_log_len += (size_t)snprintf(stub_log + s_log_len, sizeof(stub_log) - s_log_len, fmt, a, b, c, d);
  s_log_len += (size_t)snprintf(stub_log + s_log_len, sizeof(stub_log) - s_log_len, " clip %d %d %d %d;", clip.origin.x,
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
  (void)font, (void)overflow, (void)alignment, (void)attributes;
  s_texts_len += (size_t)snprintf(stub_texts + s_texts_len, sizeof(stub_texts) - s_texts_len, "%s|", text);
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

Layer *stub_root(int width, int height) {
  memset(&s_root, 0, sizeof(s_root));
  s_root.bounds = GRect(0, 0, width, height);
  return &s_root;
}

void stub_render_pass(void) {
  s_log_len = 0;
  stub_log[0] = 0;
  s_texts_len = 0;
  stub_texts[0] = 0;
  for (int i = 0; i < s_root.child_count; i++) {
    Layer *layer = s_root.children[i];
    if (layer->hidden || layer->frame.size.w <= 0 || layer->frame.size.h <= 0) continue;
    GContext ctx = {
        GPoint(layer->frame.origin.x + layer->bounds.origin.x, layer->frame.origin.y + layer->bounds.origin.y),
        layer->frame};
    layer->proc(layer, &ctx);
  }
}

