// The Luped watchface's drawing: main.js.in's layout methods (face,
// fullScreenFace, roundFullScreenFace, graph, drawVariantRing, drawCgmStatus,
// footer, the cover screens, drawMinuteNow). Arithmetic is kept in doubles and
// in the JavaScript's order so every primitive gets the same arguments.
#include <math.h>
#include <string.h>

#include "config.h"
#include "face.h"
#include "jsnum.h"
#include "strbuf.h"

#define F (&g_face)

// Colours (makeColor in the constructor).
#define C_INK CONFIG_COLOR_INK
#define C_RING_BORDER CONFIG_COLOR_RING_BORDER
#define C_CRIMSON CONFIG_COLOR_ACCENT
#define C_GRAPH CONFIG_COLOR_GRAPH
#define C_PANEL CONFIG_COLOR_PANEL
#define C_PALE CONFIG_COLOR_PALE
#define C_WHITE 0xffffffu
#define C_BLUETOOTH 0x0080ffu
#define C_LOW CONFIG_COLOR_LOW
#define C_HIGH CONFIG_COLOR_HIGH
#define C_WARNING 0xaa0000u
#define C_DIM 0xaaaaaau
static const UiColor LOOP_COLORS[3] = {0x00aa00u, 0xffaa00u, 0xff0000u};

// Fonts (the constructor's this.fonts).
#define FONT_GLUCOSE UI_FONT_BITHAM_MEDIUM_42
#define FONT_DELTA UI_FONT_GOTHIC_BOLD_24
#define FONT_LABEL UI_FONT_GOTHIC_REGULAR_18
#define FONT_STATUS UI_FONT_GOTHIC_REGULAR_14
#define FONT_FOOTER UI_FONT_BITHAM_BLACK_30
#define FONT_FULL_GLUCOSE UI_FONT_BITHAM_BOLD_42
#define FONT_LARGE_GLUCOSE UI_FONT_ROBOTO_BOLD_49

#define LARGE_GLUCOSE_SHIFT 8
#define LARGE_ARROW_SHIFT 4

static const char *const DAYS[7] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};

// Trend-arrow strokes: [sx, sy, bx, by, tx, ty, headRadius].
typedef struct {
  int count;
  int8_t strokes[2][7];
} ArrowGlyph;
static const ArrowGlyph ARROW_GLYPHS[7] = {
    [DIR_DOUBLE_UP] = {2, {{-6, 13, -6, -4, -6, -14, 6}, {6, 13, 6, -4, 6, -14, 6}}},
    [DIR_SINGLE_UP] = {1, {{0, 15, 0, -3, 0, -16, 9}}},
    [DIR_FORTY_FIVE_UP] = {1, {{-12, 12, 2, -2, 13, -13, 8}}},
    [DIR_FLAT] = {1, {{-15, 0, 3, 0, 16, 0, 9}}},
    [DIR_FORTY_FIVE_DOWN] = {1, {{-12, -12, 2, 2, 13, 13, 8}}},
    [DIR_SINGLE_DOWN] = {1, {{0, -15, 0, 3, 0, 16, 9}}},
    [DIR_DOUBLE_DOWN] = {2, {{-6, -13, -6, 4, -6, 14, 6}, {6, -13, 6, 4, 6, 14, 6}}},
};

// JavaScript's `v >> 1` on the small integers it is used with.
static double shr1(double v) { return (double)(((int32_t)v) >> 1); }

// text(value, font, color, x, y, centered)
static void text(const char *s, UiFont font, UiColor color, double x, double y, bool centered) {
  double left = centered ? x - shr1(ui_text_width(s, font)) : x;
  ui_draw_text(s, font, color, left, y);
}

static void clock_text(int64_t ms, char *out, size_t cap) {
  PlatTime t;
  plat_local_time(ms, &t);
  StrBuf sb;
  sb_init(&sb, out, cap);
  sb_pad2(&sb, t.hour);
  sb_char(&sb, ':');
  sb_pad2(&sb, t.minute);
}

static void date_text(int64_t ms, char *out, size_t cap) {
  PlatTime t;
  plat_local_time(ms, &t);
  StrBuf sb;
  sb_init(&sb, out, cap);
  sb_str(&sb, DAYS[t.wday]);
  sb_char(&sb, ' ');
  sb_int(&sb, t.mday);
}

static void battery_text(char *out, size_t cap) {
  StrBuf sb;
  sb_init(&sb, out, cap);
  sb_int(&sb, F->state.battery);
  sb_char(&sb, '%');
}

// Luped has no thresholds: the host's active alert colours the glucose.
static UiColor glucose_color(void) {
  double n = val_to_number(&F->state.host_alert_state);
  double alert = fabs(isnan(n) || n == 0 ? 0 : n);
  return alert == 1 || alert == 2 ? C_LOW : alert == 3 ? C_HIGH : C_CRIMSON;
}

static void glucose_text(char *out, size_t cap) {
  StrBuf sb;
  sb_init(&sb, out, cap);
  if (F->stale)
    sb_str(&sb, "ERR");
  else if (val_nullish(&F->state.glucose))
    sb_str(&sb, "--");
  else if (F->state.mmol)
    sb_fixed(&sb, val_to_number(&F->state.glucose), 1);
  else
    val_to_string(&F->state.glucose, out, cap);
}

// The Large Glucose font, or fullGlucose when the text has more than digits.
static UiFont large_glucose_font(void) {
  char g[TEXT_MAX];
  glucose_text(g, sizeof(g));
  if (!g[0]) return FONT_FULL_GLUCOSE;
  for (const char *s = g; *s; s++)
    if (!((*s >= '0' && *s <= '9') || *s == '.')) return FONT_FULL_GLUCOSE;
  return FONT_LARGE_GLUCOSE;
}

static void delta_text(char *out, size_t cap) {
  StrBuf sb;
  sb_init(&sb, out, cap);
  if (F->stale) return;
  if (val_nullish(&F->state.delta)) {
    sb_str(&sb, "--");
    return;
  }
  if (val_to_number(&F->state.delta) > 0) sb_char(&sb, '+');
  if (F->state.mmol)
    sb_fixed(&sb, val_to_number(&F->state.delta), 1);
  else {
    char value[TEXT_MAX];
    val_to_string(&F->state.delta, value, sizeof(value));
    sb_str(&sb, value);
  }
}

static void reading_time(char *out, size_t cap) {
  double updated = val_to_number(&F->state.updated);
  if (!isfinite(updated) || updated <= 0) {
    StrBuf sb;
    sb_init(&sb, out, cap);
    sb_str(&sb, "--:--");
    return;
  }
  // new Date() holds at most 8.64e15 ms; beyond, JS shows "NaN:NaN".
  if (updated > 8.64e15) {
    StrBuf sb;
    sb_init(&sb, out, cap);
    sb_str(&sb, "NaN:NaN");
    return;
  }
  clock_text((int64_t)updated, out, cap);
}

// Glucose and trend drawing primitives

static void draw_glucose(double cx, double y, UiFont font) {
  UiColor color = F->stale ? C_LOW : glucose_color();
  char value[TEXT_MAX];
  glucose_text(value, sizeof(value));
  if (F->stale || !F->state.mmol || val_nullish(&F->state.glucose)) {
    text(value, font, color, cx, y, true);
    return;
  }
  // value.split("."): no point leaves the fraction undefined.
  char whole[TEXT_MAX], fraction[TEXT_MAX];
  const char *dot = strchr(value, '.');
  if (dot) {
    size_t n = (size_t)(dot - value);
    memcpy(whole, value, n);
    whole[n] = 0;
    const char *rest = dot + 1;
    const char *next = strchr(rest, '.');
    size_t m = next ? (size_t)(next - rest) : strlen(rest);
    memcpy(fraction, rest, m);
    fraction[m] = 0;
  } else {
    strcpy(whole, value);
    strcpy(fraction, "undefined");
  }
  double whole_width = ui_text_width(whole, font);
  double fraction_width = ui_text_width(fraction, font);
  double decimal_width = 9;
  double left = js_round(cx - (whole_width + decimal_width + fraction_width) / 2);
  text(whole, font, color, left, y, false);
  ui_draw_circle(color, left + whole_width + 4, y + (font == FONT_LARGE_GLUCOSE ? 41 : 34), 3, 0, 360);
  text(fraction, font, color, left + whole_width + decimal_width, y, false);
}

static double point(double value, double scale) { return js_round(value * scale); }

static void arrow(double cx, double cy, Direction direction, UiColor color, double scale) {
  if (direction == DIR_NONE) {
    text("?", FONT_DELTA, color, cx, cy - 12, true);
    return;
  }
  const ArrowGlyph *glyph = &ARROW_GLYPHS[direction];
  double shaft = point(glyph->count > 1 ? 5 : 7, scale);
  double shaft_width = shaft > 5 ? shaft : 5;
  for (int i = 0; i < glyph->count; i++) {
    const int8_t *g = glyph->strokes[i];
    double sx = g[0], sy = g[1], bx = g[2], by = g[3], tx = g[4], ty = g[5], head_radius = g[6];
    ui_draw_line(cx + point(sx, scale), cy + point(sy, scale), cx + point(bx, scale), cy + point(by, scale),
                 color, shaft_width);
    double vx = tx - bx;
    double vy = ty - by;
    double length = js_sqrt(vx * vx + vy * vy);
    double px = -vy / length;
    double py = vx / length;
    double steps = point(length, scale);
    if (steps < 6) steps = 6;
    for (double step = 0; step <= steps; step += 1) {
      double progress = step / steps;
      double center_x = bx + vx * progress;
      double center_y = by + vy * progress;
      double half_width = head_radius * (1 - progress);
      ui_draw_line(cx + point(center_x - px * half_width, scale), cy + point(center_y - py * half_width, scale),
                   cx + point(center_x + px * half_width, scale), cy + point(center_y + py * half_width, scale),
                   color, 2);
    }
  }
}

// @FULL_ARROW_SCALE@
static double full_arrow_scale(void) {
#if CONFIG_HAS_FLAT_ARROW_SCALE
  return F->state.direction == DIR_FLAT ? CONFIG_FLAT_ARROW_SCALE : CONFIG_FULL_ARROW_SCALE;
#else
  return CONFIG_FULL_ARROW_SCALE;
#endif
}

// Trend graph

static void graph_domain(double *minimum, double *maximum) {
  bool mmol = F->state.mmol;
  double margin = mmol ? 1.1 : 20;
  double floor_ = mmol ? 2.2 : 40;
  double ceiling = mmol ? 22.2 : 400;
  // Math.min(...readings): NaN if any is NaN.
  double lo = INFINITY, hi = -INFINITY;
  bool nan = false;
  for (int i = 0; i < F->state.reading_count; i++) {
    double r = F->state.readings[i];
    if (isnan(r)) nan = true;
    if (r < lo) lo = r;
    if (r > hi) hi = r;
  }
  if (nan) lo = hi = NAN;
  // Math.max/min propagate NaN.
  double a = lo - margin;
  double mn = isnan(a) ? NAN : (floor_ > a ? floor_ : a);
  double b = hi + margin, c = mn + 2 * margin;
  double inner = isnan(b) || isnan(c) ? NAN : (b > c ? b : c);
  double mx = isnan(inner) ? NAN : (ceiling < inner ? ceiling : inner);
  *minimum = mn;
  *maximum = mx;
}

typedef struct {
  double x, y, width, height;
} Bounds;

static double js_max(double a, double b) { return isnan(a) || isnan(b) ? NAN : (a > b ? a : b); }
static double js_min(double a, double b) { return isnan(a) || isnan(b) ? NAN : (a < b ? a : b); }

static void graph_point(double value, int index, int count, const Bounds *bounds, double minimum, double maximum,
                        double *px, double *py) {
  double y = bounds->y + bounds->height - ((value - minimum) / js_max(1, maximum - minimum)) * bounds->height;
  double x = js_round(bounds->x + (count < 2 ? bounds->width : (index * bounds->width) / (count - 1)));
  double cy = js_round(js_min(bounds->y + bounds->height, js_max(bounds->y, y)));
  if (ui_round()) {
    // Keep each point, with its dot, inside the circle.
    double radius = ui_width() >> 1;
    double dy = cy - (ui_height() >> 1);
    double half = js_max(0, floor(js_sqrt(js_max(0, radius * radius - dy * dy))) - 8);
    x = js_max(radius - half, js_min(radius + half, x));
  }
  *px = x;
  *py = cy;
}

static void graph(double x, double y, double width, double height) {
  ui_fill_rect(C_PANEL, x, y, width, height);
  int n = F->state.reading_count;
  if (!n) {
    text(F->state.error_truthy ? F->state.error : "Waiting for CGM", FONT_LABEL, C_INK, x + width / 2,
         y + height / 2 - 10, true);
    return;
  }
  Bounds bounds = {x + 8, y + 7, width - 16, height - 14};
  double minimum, maximum;
  graph_domain(&minimum, &maximum);
  Bounds plot = bounds;
  if (ui_round() && n > 1) {
    double radius = ui_width() >> 1;
    double centre = ui_height() >> 1;
    double halves[2];
    double values[2] = {F->state.readings[0], F->state.readings[n - 1]};
    for (int i = 0; i < 2; i++) {
      double px, py;
      graph_point(values[i], 0, 1, &bounds, minimum, maximum, &px, &py);
      double dy = py - centre;
      halves[i] = js_max(0, floor(js_sqrt(js_max(0, radius * radius - dy * dy))) - 8);
    }
    double left = js_max(bounds.x, radius - halves[0]);
    double right = js_min(bounds.x + bounds.width, radius + halves[1]);
    plot = (Bounds){left, bounds.y, js_max(1, right - left), bounds.height};
  }
  // Static: 1 KB of points is a quarter of the 4 KB app stack.
  static double xs[MAX_READINGS], ys[MAX_READINGS];
  for (int i = 0; i < n; i++) graph_point(F->state.readings[i], i, n, &plot, minimum, maximum, &xs[i], &ys[i]);
  for (int i = 1; i < n; i++) ui_draw_line(xs[i - 1], ys[i - 1], xs[i], ys[i], C_GRAPH, 3);
  for (int i = 0; i < n; i++) {
    bool latest = i == n - 1;
    ui_draw_circle(latest ? C_INK : C_WHITE, xs[i], ys[i], latest ? 6 : 4, 0, 360);
    // Past readings have no alert state: one neutral colour.
    ui_draw_circle(C_GRAPH, xs[i], ys[i], latest ? 4 : 2, 0, 360);
  }
}

// An open loop opens the ring at the top (a 90° gap) like Loop's own ring.
static void draw_variant_ring(double cx, double cy, double radius, bool open) {
  double outer = radius - 3;
  double ring_width = js_round(outer * 0.12);
  if (ring_width < 9) ring_width = 9;
  if (ring_width > 10) ring_width = 10;
  UiColor ring_color = F->stale ? C_GRAPH : glucose_color();
  double from = open ? 45 : 0;
  double edge = open ? 3 : 0;
  if (open) {
    ui_draw_circle(C_PALE, cx, cy, outer + 2, 0, from + 2);
    ui_draw_circle(C_PALE, cx, cy, outer + 2, 358 - from, 360);
  }
  ui_draw_circle(C_RING_BORDER, cx, cy, outer, from + edge, 360 - from - edge);
  ui_draw_circle(ring_color, cx, cy, outer - 1, from, 360 - from);
  ui_draw_circle(C_PALE, cx, cy, outer - ring_width, 0, 360);
  ui_draw_circle(C_WHITE, cx, cy, outer - ring_width - 2, 0, 360);
}

// Cover screens

static void warning_screen(double width, double height) {
  double center = shr1(width);
  char detail[TEXT_MAX * 2 + 8];
  StrBuf sb;
  sb_init(&sb, detail, sizeof(detail));
  const char *title, *action;
  char a[TEXT_MAX], b[TEXT_MAX];
  if (val_truthy(&F->new_protocol)) {
    title = "UPDATE NEEDED";
    action = "Update this";
    val_to_string(&F->new_protocol, a, sizeof(a));
    sb_str(&sb, "Phone sends v");
    sb_str(&sb, a);
  } else {
    title = "APP CHANGED";
    action = "Restart this";
    val_to_string(&F->host_change_from, a, sizeof(a));
    val_to_string(&F->host_change_to, b, sizeof(b));
    sb_str(&sb, a);
    sb_str(&sb, " to ");
    sb_str(&sb, b);
  }
  ui_fill_rect(C_WARNING, 0, 0, width, height);
  text("!", FONT_GLUCOSE, C_WHITE, center, 26, true);
  text(title, FONT_DELTA, C_WHITE, center, 91, true);
  text(detail, FONT_LABEL, C_WHITE, center, 126, true);
  text(action, FONT_LABEL, C_WHITE, center, 156, true);
  text("watchface", FONT_LABEL, C_WHITE, center, 178, true);
}

static void find_screen(double width, double height) {
  double center = shr1(width);
  ui_fill_rect(C_BLUETOOTH, 0, 0, width, height);
  text("FIND MY PEBBLE", FONT_DELTA, C_WHITE, center, 80, true);
  text("Your phone is looking", FONT_LABEL, C_WHITE, center, 116, true);
  text("Press any button", FONT_LABEL, C_WHITE, center, 146, true);
}

static void setup_screen(double width, double height) {
  double center = shr1(width);
  double phone_width = 42, phone_height = 62;
  double phone_x = center - shr1(phone_width);
  double phone_y = 20;
  ui_fill_rect(C_INK, 0, 0, width, height);
  ui_fill_rect(C_WHITE, phone_x, phone_y, phone_width, phone_height);
  ui_fill_rect(C_CRIMSON, phone_x + 3, phone_y + 3, phone_width - 6, phone_height - 9);
  ui_fill_rect(C_INK, center - 3, phone_y + phone_height - 4, 6, 2);
  text("!", FONT_GLUCOSE, C_WHITE, center, phone_y + 6, true);
  text("SET UP REQUIRED", FONT_DELTA, C_WHITE, center, 91, true);
  text(CONFIG_SETUP_APP_TEXT, FONT_LABEL, C_PALE, center, 126, true);
  text("on your phone", FONT_LABEL, C_PALE, center, 148, true);
  text(CONFIG_SETTINGS_TEXT, FONT_LABEL, C_WHITE, center, 178, true);
  text(CONFIG_SETUP_ACTION_TEXT, FONT_LABEL, C_WHITE, center, 199, true);
}

static void connecting_screen(double width, double height) {
  double center = shr1(width);
  ui_fill_rect(C_INK, 0, 0, width, height);
  text("CONNECTING", FONT_DELTA, C_WHITE, center, 84, true);
  text("Waiting for CGM", FONT_LABEL, C_PALE, center, 122, true);
}

// A request's answer as [label, outcome ("done" for ok), ok].
typedef struct {
  char label[TEXT_MAX];
  char outcome[TEXT_MAX];
  bool ok;
} Answer;

static void replace_first(char *s, const char *what) {
  char *at = strstr(s, what);
  if (at) memmove(at, at + strlen(what), strlen(at + strlen(what)) + 1);
}

static bool result_text(Answer *answer) {
  if (!F->has_result || !F->result[0]) return false;
  char action[TEXT_MAX], outcome[TEXT_MAX];
  const char *colon = strchr(F->result, ':');
  size_t n = colon ? (size_t)(colon - F->result) : strlen(F->result);
  memcpy(action, F->result, n);
  action[n] = 0;
  outcome[0] = 0;
  if (colon) {
    const char *rest = colon + 1;
    const char *next = strchr(rest, ':');
    size_t m = next ? (size_t)(next - rest) : strlen(rest);
    memcpy(outcome, rest, m);
    outcome[m] = 0;
  }
  char name[TEXT_MAX];
  strcpy(name, action);
  replace_first(name, "signed");
  replace_first(name, "forced");
  const char *label = action;
  if (strcmp(name, "mute") == 0) label = "Mute";
  else if (strcmp(name, "carbs") == 0) label = "Carbs";
  else if (strcmp(name, "override") == 0) label = "Override";
  else if (strcmp(name, "temptarget") == 0) label = "Temp target";
  else if (strcmp(name, "bolus") == 0) label = "Bolus";
  strcpy(answer->label, label);
  answer->ok = strcmp(outcome, "ok") == 0;
  strcpy(answer->outcome, answer->ok ? "done" : outcome);
  return true;
}

// Loop's status ring with the minutes since the last loop.
static void draw_loop_ring(double x, double y, UiColor background, UiColor text_color) {
  const Val *last_loop = &F->state.last_loop;
  const Val *closed_loop = &F->state.closed_loop;
  if (val_nullish(last_loop) && val_nullish(closed_loop)) return;
  double r = 6;
  double minutes = floor(((double)plat_now_ms() - val_to_number(last_loop)) / 60000);
  minutes = js_max(0, minutes);
  UiColor color = LOOP_COLORS[face_loop_freshness()];
  if (closed_loop->type == JV_NUMBER && closed_loop->num == 0)
    ui_draw_circle(color, x + r, y + r, r, 45, 315);
  else
    ui_draw_circle(color, x + r, y + r, r, 0, 360);
  ui_draw_circle(background, x + r, y + r, r - 2, 0, 360);
  char label[24];
  StrBuf sb;
  sb_init(&sb, label, sizeof(label));
  if (!val_truthy(last_loop))
    sb_str(&sb, "--");
  else if (minutes < 60) {
    sb_num(&sb, minutes);
    sb_char(&sb, 'm');
  } else {
    sb_num(&sb, floor(minutes / 60));
    sb_char(&sb, 'h');
  }
  text(label, FONT_STATUS, text_color, x + 2 * r + 3, y - 3, false);
}

static void draw_cgm_status(double x, double y, double width, double height, bool draw_background) {
  Answer answer;
  bool has_answer = result_text(&answer);
  char value[TEXT_MAX];
  if (has_answer)
    strcpy(value, answer.outcome);
  else
    reading_time(value, sizeof(value));
  double right = x + width - 5;
  double text_width = ui_text_width(value, FONT_STATUS);
  if (draw_background)
    ui_fill_rect(C_INK, x, y, width, height);
  else
    ui_fill_rect(C_INK, right - text_width - 2, y, text_width + 2, height);
  // Up to the cleared CGM time, so a wider outcome before it leaves nothing.
  ui_fill_rect(C_INK, x, y, right - text_width - 2 - x, height);
  char line[TEXT_MAX * 2];
  StrBuf sb;
  sb_init(&sb, line, sizeof(line));
  if (has_answer) {
    sb_str(&sb, answer.label);
    sb_char(&sb, ':');
  } else if (val_truthy(&F->state.status_line)) {
    char s[TEXT_MAX];
    val_to_string(&F->state.status_line, s, sizeof(s));
    sb_str(&sb, s);
  } else {
    if (!val_nullish(&F->state.iob)) {
      sb_fixed(&sb, val_to_number(&F->state.iob), 1);
      sb_str(&sb, " U");
    }
    if (!val_nullish(&F->state.cob)) {
      sb_str(&sb, "  ");
      sb_num(&sb, js_round(val_to_number(&F->state.cob)));
      sb_str(&sb, " g");
    }
  }
  // "left\tright": the second part goes between the ring and the CGM time.
  char left[TEXT_MAX * 2], rest[TEXT_MAX * 2];
  const char *tab = strchr(line, '\t');
  if (tab) {
    size_t n = (size_t)(tab - line);
    memcpy(left, line, n);
    left[n] = 0;
    const char *r = tab + 1;
    const char *next = strchr(r, '\t');
    size_t m = next ? (size_t)(next - r) : strlen(r);
    memcpy(rest, r, m);
    rest[m] = 0;
  } else {
    strcpy(left, line);
    rest[0] = 0;
  }
  UiColor color = !has_answer && face_loop_freshness() > 1 ? C_DIM : C_WHITE;
  double rest_x = js_round(width * 0.48) + 34;
  text(left, FONT_STATUS, color, x + 5, y + 1, false);
  text(rest, FONT_STATUS, color, rest_x, y + 1, false);
  // Round screens have no free corner, so the loop ring sits on the strip.
  if (ui_round()) draw_loop_ring(rest_x + 8 + ui_text_width(rest, FONT_STATUS), y + 2, C_INK, C_WHITE);
  text(value, FONT_STATUS, has_answer && !answer.ok ? C_LOW : C_WHITE, right - text_width, y + 1, false);
}

static void draw_bluetooth_disconnected_indicator(double x, double y) {
  if (F->is_connected) return;
  ui_draw_circle(C_BLUETOOTH, x + 8, y + 8, 8, 0, 360);
  ui_draw_line(x + 8, y + 2, x + 8, y + 14, C_WHITE, 1);
  ui_draw_line(x + 8, y + 2, x + 12, y + 6, C_WHITE, 1);
  ui_draw_line(x + 12, y + 6, x + 5, y + 12, C_WHITE, 1);
  ui_draw_line(x + 5, y + 5, x + 12, y + 11, C_WHITE, 1);
  ui_draw_line(x + 12, y + 11, x + 8, y + 14, C_WHITE, 1);
  ui_draw_line(x + 1, y + 1, x + 15, y + 15, C_CRIMSON, 2);
}

static void set_footer_state(const char *clock, const char *date, const char *battery, double battery_width,
                             double clock_width) {
  FooterState *fs = &F->footer;
  strcpy(fs->clock, clock);
  strcpy(fs->date, date);
  strcpy(fs->battery, battery);
  fs->has_clock = fs->has_date = fs->has_battery = true;
  fs->battery_width = battery_width;
  fs->clock_width = clock_width;
  fs->connected = F->is_connected;
}

static void footer(double width, double height, double footer_height, int64_t now) {
  char clock[8], date[12], battery[8];
  clock_text(now, clock, sizeof(clock));
  date_text(now, date, sizeof(date));
  battery_text(battery, sizeof(battery));
  ui_fill_rect(C_INK, 0, height - footer_height, width, footer_height);
  text(date, FONT_LABEL, C_PALE, 5, height - footer_height + 5, false);
  double clock_width = ui_text_width(clock, FONT_FOOTER);
  text(clock, FONT_FOOTER, C_WHITE, shr1(width) - shr1(clock_width), height - footer_height, false);
  double battery_width = ui_text_width(battery, FONT_LABEL);
  double battery_left = width - 5 - battery_width;
  text(battery, FONT_LABEL, C_PALE, battery_left, height - footer_height + 5, false);
  if (!F->is_connected) draw_bluetooth_disconnected_indicator(js_round((width + clock_width) / 2) + 4, height - 24);
  set_footer_state(clock, date, battery, battery_width, clock_width);
}

// Complete watchface layouts

static void round_bottom_clock(double cx, double cy, const char *clock) {
  text(clock, FONT_FOOTER, C_WHITE, cx, cy + 48, true);
}

static void round_bottom_connection(double cx, double cy) { draw_bluetooth_disconnected_indicator(cx + 54, cy + 54); }

static void round_graph_date(double cx, double cy, double radius, const char *date) {
  ui_fill_rect(C_PALE, cx - radius - 44, cy - 20, 44, 17);
  double width = ui_text_width(date, FONT_STATUS);
  text(date, FONT_STATUS, C_INK, cx - radius - 1 - width, cy - 20, false);
}

static void round_graph_battery(double cx, double cy, double radius, const char *battery) {
  ui_fill_rect(C_PALE, cx - radius - 44, cy - 2, 44, 17);
  double width = ui_text_width(battery, FONT_STATUS);
  text(battery, FONT_STATUS, C_INK, cx - radius - 1 - width, cy - 2, false);
}

static void round_bottom_date(double cx, double cy, const char *date) {
  double left = cx - 4 - ui_text_width(date, FONT_LABEL);
  text(date, FONT_LABEL, C_PALE, left, cy + 78, false);
}

static void round_bottom_battery(double cx, double cy, const char *battery) {
  text(battery, FONT_LABEL, C_PALE, cx + 4, cy + 78, false);
}

static void answer_line(char *out, size_t cap, bool *has_answer, bool *ok) {
  Answer answer;
  *has_answer = result_text(&answer);
  *ok = *has_answer && answer.ok;
  if (*has_answer) {
    StrBuf sb;
    sb_init(&sb, out, cap);
    sb_str(&sb, answer.label);
    sb_str(&sb, ": ");
    sb_str(&sb, answer.outcome);
  } else {
    reading_time(out, cap);
  }
}

static void round_full_screen_face(double width, double height, int64_t now) {
  double cx = shr1(width);
  double cy = shr1(height);
  ui_fill_rect(C_PALE, 0, 0, width, height);
  draw_variant_ring(cx, cy, cx + 3, false);
  draw_glucose(cx, cy - 70, large_glucose_font());
  char delta[TEXT_MAX];
  delta_text(delta, sizeof(delta));
  text(delta, FONT_DELTA, F->stale ? C_LOW : C_INK, cx, cy - 18, true);
  char line[TEXT_MAX * 2];
  bool has_answer, ok;
  answer_line(line, sizeof(line), &has_answer, &ok);
  text(line, FONT_STATUS, F->stale || (has_answer && !ok) ? C_LOW : C_INK, cx, cy + 10, true);
  if (!F->stale) arrow(cx + 78, cy - 36, F->state.direction, C_CRIMSON, full_arrow_scale() * 0.75);
  // The black bottom, row by row up to the ring's band.
  double inner = cx - 10;
  for (double y = cy + 46; y < cy + inner; y++) {
    double half = floor(js_sqrt(inner * inner - (y - cy) * (y - cy)));
    ui_fill_rect(C_INK, cx - half, y, 2 * half, 1);
  }
  char clock[8], date[12], battery[8];
  clock_text(now, clock, sizeof(clock));
  date_text(now, date, sizeof(date));
  battery_text(battery, sizeof(battery));
  round_bottom_clock(cx, cy, clock);
  round_bottom_date(cx, cy, date);
  round_bottom_battery(cx, cy, battery);
  round_bottom_connection(cx, cy);
  set_footer_state(clock, date, battery, 0, 0);
}

static void full_screen_face(double width, double height, double footer_height, int64_t now, bool draw_footer,
                             bool preserve_static) {
  if (ui_round()) {
    round_full_screen_face(width, height, now);
    return;
  }
  double content_height = height - footer_height;
  double cx = shr1(width);
  double radius = shr1(width) - (ui_round() ? 15 : 9);
  double cy = content_height - radius;
  if (!preserve_static) ui_fill_rect(C_PALE, 0, 0, width, height);
  draw_variant_ring(cx, cy, radius, false);
  UiFont font = large_glucose_font();
  draw_glucose(cx - LARGE_GLUCOSE_SHIFT, font == FONT_LARGE_GLUCOSE ? cy - 31 : cy - 23, font);
  char delta[TEXT_MAX];
  delta_text(delta, sizeof(delta));
  text(delta, FONT_DELTA, F->stale ? C_LOW : C_INK, cx, cy + 14, true);
  char line[TEXT_MAX * 2];
  bool has_answer, ok;
  answer_line(line, sizeof(line), &has_answer, &ok);
  text(line, FONT_STATUS, F->stale || (has_answer && !ok) ? C_LOW : C_INK, cx, cy + 39, true);
  if (!F->stale)
    arrow(cx + js_round(radius * 0.67) - LARGE_ARROW_SHIFT, cy, F->state.direction, C_CRIMSON, full_arrow_scale());
  if (draw_footer) footer(width, height, footer_height, now);
}

void layout_face(bool draw_footer, bool preserve_static) {
  double width = ui_width(), height = ui_height();
  double footer_height = 30;
  double header_height = js_round(height * 0.54);
  int64_t now = plat_now_ms();
  if (F->find_until) {
    find_screen(width, height);
    return;
  }
  if (F->host_change || val_truthy(&F->new_protocol)) {
    warning_screen(width, height);
    return;
  }
  if (!F->configuration_known) {
    connecting_screen(width, height);
    return;
  }
  if (!F->state.configured) {
    setup_screen(width, height);
    return;
  }
  if (F->state.full_screen) {
    full_screen_face(width, height, footer_height, now, draw_footer, preserve_static);
    return;
  }
  double radius = js_round(header_height * 0.47);
  if (radius > 58) radius = 58;
  double cx = js_round(width * 0.48);
  double cy = js_round(header_height / 2);
  double status_height = 17;
  double status_y = cy + radius - 14;
  double graph_y = status_y + status_height;
  bool open = F->state.closed_loop.type == JV_NUMBER && F->state.closed_loop.num == 0;
  if (!preserve_static) ui_fill_rect(C_PALE, 0, 0, width, height);
  draw_cgm_status(0, status_y, width, status_height, !preserve_static);
  draw_variant_ring(cx, cy, radius, open);
  draw_glucose(cx, cy - 23, FONT_FULL_GLUCOSE);
  char delta[TEXT_MAX];
  delta_text(delta, sizeof(delta));
  text(delta, FONT_DELTA, F->stale ? C_LOW : C_INK, cx, cy + 14, true);
  // Clear the arrow's box every time: nothing else repaints this spot.
  double arrow_cx = ui_round() ? width - 51 : width - 21;
  double arrow_clear_radius = 20;
  ui_fill_rect(C_PALE, arrow_cx - arrow_clear_radius, cy - arrow_clear_radius, arrow_clear_radius * 2,
               arrow_clear_radius * 2);
  if (!F->stale) arrow(arrow_cx, cy, F->state.direction, C_CRIMSON, 1);
  if (!ui_round()) {
    ui_fill_rect(C_PALE, width - 45, 4, 45, 24);
    draw_loop_ring(width - 42, 10, C_PALE, C_INK);
  }
  if (ui_round()) {
    char date[12], battery[8];
    date_text(now, date, sizeof(date));
    battery_text(battery, sizeof(battery));
    round_graph_date(cx, cy, radius, date);
    round_graph_battery(cx, cy, radius, battery);
  }
  F->has_status_y = true;
  F->status_y = status_y;
  F->has_status_ring = true;
  F->ring_cx = cx;
  F->ring_cy = cy;
  F->ring_radius = radius;
  F->loop_fresh = face_loop_freshness();
  graph(0, graph_y, width, height - graph_y - footer_height);
  if (draw_footer) footer(width, height, footer_height, now);
}

// Minute-only partial rendering

typedef enum { R_ROUND_CLOCK, R_ROUND_CONN, R_ROUND_DATE, R_ROUND_BATTERY, R_GRAPH_DATE, R_GRAPH_BATTERY,
               R_DATE, R_CLOCK, R_BATTERY, R_CONN } Region;

typedef struct {
  double cx, cy;
  const char *clock, *date, *battery;
  double width, footer_y, battery_left, indicator_x;
} MinuteContext;

static void draw_region(Region region, const MinuteContext *c) {
  switch (region) {
    case R_ROUND_CLOCK: round_bottom_clock(c->cx, c->cy, c->clock); break;
    case R_ROUND_CONN: round_bottom_connection(c->cx, c->cy); break;
    case R_ROUND_DATE: round_bottom_date(c->cx, c->cy, c->date); break;
    case R_ROUND_BATTERY: round_bottom_battery(c->cx, c->cy, c->battery); break;
    case R_GRAPH_DATE: round_graph_date(F->ring_cx, F->ring_cy, F->ring_radius, c->date); break;
    case R_GRAPH_BATTERY: round_graph_battery(F->ring_cx, F->ring_cy, F->ring_radius, c->battery); break;
    case R_DATE: text(c->date, FONT_LABEL, C_WHITE, 5, c->footer_y + 5, false); break;
    case R_CLOCK: text(c->clock, FONT_FOOTER, C_WHITE, c->width / 2, c->footer_y, true); break;
    case R_BATTERY: text(c->battery, FONT_LABEL, C_WHITE, c->battery_left, c->footer_y + 5, false); break;
    case R_CONN: draw_bluetooth_disconnected_indicator(c->indicator_x, ui_height() - 24); break;
  }
}

static int64_t redraw(double x, double region_width, Region region, const MinuteContext *c, double y,
                      double region_height, UiColor background) {
  ui_begin(x, y, region_width, region_height);
  ui_fill_rect(background, x, y, region_width, region_height);
  draw_region(region, c);
  ui_end();
  return (int64_t)(region_width * region_height);
}

void layout_draw_minute_now(bool has_date, int64_t date_ms) {
  if (!F->state.configured) return;
  if (F->host_change || val_truthy(&F->new_protocol) || F->find_until) return;
  int64_t started_at = plat_now_ms();
  double footer_height = 30;
  double footer_y = ui_height() - footer_height;
  double width = ui_width();
  int64_t date = has_date ? date_ms : plat_now_ms();
  char clock[8], date_label[12], battery[8];
  clock_text(date, clock, sizeof(clock));
  date_text(date, date_label, sizeof(date_label));
  battery_text(battery, sizeof(battery));
  bool round_full = ui_round() && F->state.full_screen;
  bool check_minute = has_date;
  FooterState *fs = &F->footer;
  bool clock_changed = check_minute && (!fs->has_clock || strcmp(clock, fs->clock) != 0);
  bool date_changed = check_minute && (!fs->has_date || strcmp(date_label, fs->date) != 0);
  bool battery_changed = check_minute && (!fs->has_battery || strcmp(battery, fs->battery) != 0);
  bool connection_changed = fs->connected != (int)F->is_connected;
  int64_t invalidated = 0;
  MinuteContext c = {0};
  c.clock = clock;
  c.date = date_label;
  c.battery = battery;
  c.width = width;
  c.footer_y = footer_y;
  if (round_full) {
    // Repaint just the patches in the ring's black bottom.
    c.cx = shr1(width);
    c.cy = ui_height() >> 1;
    if (clock_changed) { invalidated += redraw(c.cx - 52, 104, R_ROUND_CLOCK, &c, c.cy + 50, 30, C_INK); if (ui_failed()) goto failed; }
    if (connection_changed) { invalidated += redraw(c.cx + 52, 24, R_ROUND_CONN, &c, c.cy + 50, 24, C_INK); if (ui_failed()) goto failed; }
    if (date_changed) { invalidated += redraw(c.cx - 62, 58, R_ROUND_DATE, &c, c.cy + 78, 22, C_INK); if (ui_failed()) goto failed; }
    if (battery_changed) { invalidated += redraw(c.cx + 4, 58, R_ROUND_BATTERY, &c, c.cy + 78, 22, C_INK); if (ui_failed()) goto failed; }
  }
  bool graph_ring = ui_round() && !F->state.full_screen && F->has_status_ring;
  if (graph_ring) {
    double rcx = F->ring_cx, rcy = F->ring_cy, rr = F->ring_radius;
    if (date_changed) { invalidated += redraw(rcx - rr - 44, 44, R_GRAPH_DATE, &c, rcy - 20, 17, C_PALE); if (ui_failed()) goto failed; }
    if (battery_changed) { invalidated += redraw(rcx - rr - 44, 44, R_GRAPH_BATTERY, &c, rcy - 2, 17, C_PALE); if (ui_failed()) goto failed; }
  }
  if (date_changed && !round_full && !graph_ring) { invalidated += redraw(0, 58, R_DATE, &c, footer_y, footer_height, C_INK); if (ui_failed()) goto failed; }
  if (clock_changed && !round_full) {
    double clock_width = ui_text_width(clock, FONT_FOOTER);
    // Clear the wider of the old and new clock.
    double previous = fs->clock_width;
    double clear_width = (clock_width > previous ? clock_width : previous) + 2;
    double clear_x = js_round(width / 2 - clear_width / 2);
    { invalidated += redraw(clear_x, clear_width, R_CLOCK, &c, footer_y, footer_height, C_INK); if (ui_failed()) goto failed; }
    fs->clock_width = clock_width;
  }
  if (battery_changed && !round_full && !graph_ring) {
    double battery_width = ui_text_width(battery, FONT_LABEL);
    double clear_width = (battery_width > fs->battery_width ? battery_width : fs->battery_width) + 2;
    c.battery_left = width - 5 - battery_width;
    { invalidated += redraw(width - 5 - clear_width, clear_width, R_BATTERY, &c, footer_y, footer_height, C_INK); if (ui_failed()) goto failed; }
    fs->battery_width = battery_width;
  }
  if (connection_changed && !round_full) {
    double clock_width = ui_text_width(clock, FONT_FOOTER);
    c.indicator_x = js_round((width + clock_width) / 2) + 4;
    { invalidated += redraw(c.indicator_x, 18, R_CONN, &c, footer_y, footer_height, C_INK); if (ui_failed()) goto failed; }
  }
  // The loop age changes every minute; a change in freshness also dims or
  // brightens IOB/COB, so that one redraws the whole face.
  if (check_minute && !F->state.full_screen && F->has_status_y && F->status_y) {
    if (face_loop_freshness() != F->loop_fresh)
      face_request_render(3, 0, false, 0);
    else if (ui_round()) {
      ui_begin(0, F->status_y, width, 17);
      draw_cgm_status(0, F->status_y, width, 17, true);
      // The strip reaches into the glucose ring: draw the ring again (clipped).
      if (F->has_status_ring) {
        bool open = F->state.closed_loop.type == JV_NUMBER && F->state.closed_loop.num == 0;
        draw_variant_ring(F->ring_cx, F->ring_cy, F->ring_radius, open);
      }
      ui_end();
      invalidated += (int64_t)width * 17;
      if (ui_failed()) goto failed;
    } else {
      ui_begin(width - 45, 4, 45, 24);
      ui_fill_rect(C_PALE, width - 45, 4, 45, 24);
      draw_loop_ring(width - 42, 10, C_PALE, C_INK);
      ui_end();
      invalidated += 45 * 24;
      if (ui_failed()) goto failed;
    }
  }
  if (check_minute) {
    strcpy(fs->clock, clock);
    strcpy(fs->date, date_label);
    strcpy(fs->battery, battery);
    fs->has_clock = fs->has_date = fs->has_battery = true;
  }
  fs->connected = F->is_connected;
  face_record_draw(false, started_at, invalidated);
  F->render_retry_count = 0;
  return;
failed:
  // Like the JavaScript's catch: stop at the failed patch, before the cached
  // widths and texts move on, and retry.
  face_record_draw(false, started_at, invalidated);
  face_recover_render();
}
