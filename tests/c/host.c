// Host implementations of ui.h and platform.h for the golden runner: a virtual
// clock and timers (scripts/luped-harness.cjs's Clock), and recordings of every
// primitive, vibration, native call and write in the goldens' JSON format.
#define _POSIX_C_SOURCE 200809L
#include "host.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "jsnum.h"

Host g_host;

// ---- JSON output -------------------------------------------------------------

void jb_reset(JsonBuf *b) {
  b->len = 0;
  if (b->data) b->data[0] = 0;
}

void jb_raw(JsonBuf *b, const char *s) {
  size_t n = strlen(s);
  if (b->len + n + 1 > b->cap) {
    size_t cap = b->cap ? b->cap * 2 : 4096;
    while (cap < b->len + n + 1) cap *= 2;
    b->data = realloc(b->data, cap);
    b->cap = cap;
  }
  memcpy(b->data + b->len, s, n + 1);
  b->len += n;
}

void jb_num(JsonBuf *b, double v) {
  char text[64];
  if (isnan(v) || isinf(v))
    strcpy(text, "null");
  else
    js_number_to_string(v, text, sizeof(text));
  jb_raw(b, text);
}

void jb_str(JsonBuf *b, const char *s) {
  jb_raw(b, "\"");
  char one[8];
  for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
    if (*p == '"' || *p == '\\') {
      one[0] = '\\';
      one[1] = (char)*p;
      one[2] = 0;
    } else if (*p == '\n')
      strcpy(one, "\\n");
    else if (*p == '\t')
      strcpy(one, "\\t");
    else if (*p == '\r')
      strcpy(one, "\\r");
    else if (*p < 0x20)
      snprintf(one, sizeof(one), "\\u%04x", *p);
    else {
      one[0] = (char)*p;
      one[1] = 0;
    }
    jb_raw(b, one);
  }
  jb_raw(b, "\"");
}

static void sep(JsonBuf *b, int *count) {
  if ((*count)++) jb_raw(b, ",");
}

// ---- ui.h --------------------------------------------------------------------

static const struct {
  const char *name;
  int size;
} FONTS[UI_FONT_COUNT] = {
    [UI_FONT_GOTHIC_BOLD_18] = {"Gothic-Bold-18", 18},
    [UI_FONT_GOTHIC_REGULAR_14] = {"Gothic-Regular-14", 14},
    [UI_FONT_GOTHIC_REGULAR_18] = {"Gothic-Regular-18", 18},
    [UI_FONT_GOTHIC_BOLD_24] = {"Gothic-Bold-24", 24},
    [UI_FONT_BITHAM_BLACK_30] = {"Bitham-Black-30", 30},
    [UI_FONT_BITHAM_BOLD_42] = {"Bitham-Bold-42", 42},
    [UI_FONT_BITHAM_MEDIUM_42] = {"Bitham-Medium-42", 42},
    [UI_FONT_ROBOTO_BOLD_49] = {"Roboto-Bold-49", 49},
};

int ui_width(void) { return g_host.width; }
int ui_height(void) { return g_host.height; }
bool ui_round(void) { return g_host.round; }
bool ui_take_lost(void) {
  bool lost = g_host.lost;
  g_host.lost = false;
  return lost;
}

bool ui_failed(void) {
  bool failed = g_host.failed;
  g_host.failed = false;
  return failed;
}

static void log_open(const char *op) {
  sep(&g_host.log, &g_host.log_count);
  jb_raw(&g_host.log, "[");
  jb_str(&g_host.log, op);
}

static void log_num(double v) {
  jb_raw(&g_host.log, ",");
  jb_num(&g_host.log, v);
}

static void log_color(UiColor c) {
  char text[32];
  snprintf(text, sizeof(text), "rgb(%u,%u,%u)", (c >> 16) & 255, (c >> 8) & 255, c & 255);
  jb_raw(&g_host.log, ",");
  jb_str(&g_host.log, text);
}

static void log_close(void) { jb_raw(&g_host.log, "]"); }

void ui_begin_full(void) {
  log_open("begin");
  log_close();
}

void ui_begin(double x, double y, double w, double h) {
  log_open("begin");
  log_num(x);
  log_num(y);
  log_num(w);
  log_num(h);
  log_close();
}

void ui_end(void) {
  if (++g_host.end_count == g_host.fail_end_at) {
    g_host.failed = true;
    g_host.lost = g_host.fail_loses;
  }
  log_open("end");
  log_close();
}

// The harness's metrics model: Math.round(text.length * size * 0.55), where
// length counts UTF-16 code units.
double ui_text_width(const char *text, UiFont font) {
  int units = 0;
  for (const unsigned char *p = (const unsigned char *)text; *p; p++) {
    if ((*p & 0xc0) == 0x80) continue;
    units += *p >= 0xf0 ? 2 : 1;
  }
  double value = js_round(units * FONTS[font].size * 0.55);
  log_open("getTextWidth");
  jb_raw(&g_host.log, ",");
  jb_str(&g_host.log, text);
  jb_raw(&g_host.log, ",");
  jb_str(&g_host.log, FONTS[font].name);
  log_num(value);
  log_close();
  return value;
}

void ui_draw_text(const char *text, UiFont font, UiColor color, double x, double y) {
  log_open("drawText");
  jb_raw(&g_host.log, ",");
  jb_str(&g_host.log, text);
  jb_raw(&g_host.log, ",");
  jb_str(&g_host.log, FONTS[font].name);
  log_color(color);
  log_num(x);
  log_num(y);
  log_close();
}

void ui_draw_line(double x0, double y0, double x1, double y1, UiColor color, double width) {
  log_open("drawLine");
  log_num(x0);
  log_num(y0);
  log_num(x1);
  log_num(y1);
  log_color(color);
  log_num(width);
  log_close();
}

void ui_draw_circle(UiColor color, double x, double y, double r, double from, double to) {
  log_open("drawCircle");
  log_color(color);
  log_num(x);
  log_num(y);
  log_num(r);
  log_num(from);
  log_num(to);
  log_close();
}

void ui_fill_rect(UiColor color, double x, double y, double w, double h) {
  log_open("fillRectangle");
  log_color(color);
  log_num(x);
  log_num(y);
  log_num(w);
  log_num(h);
  log_close();
}

// ---- platform.h ----------------------------------------------------------------

int64_t plat_now_ms(void) { return g_host.now; }

void plat_local_time(int64_t ms, PlatTime *out) {
  time_t seconds = (time_t)(ms >= 0 ? ms / 1000 : -((-ms + 999) / 1000));
  struct tm tm;
  localtime_r(&seconds, &tm);
  out->hour = tm.tm_hour;
  out->minute = tm.tm_min;
  out->mday = tm.tm_mday;
  out->wday = tm.tm_wday;
}

uint32_t plat_timer_start(uint32_t delay_ms, bool repeat, PlatTimerFn fn, void *context) {
  for (int i = 0; i < HOST_TIMERS; i++) {
    HostTimer *t = &g_host.timers[i];
    if (t->id) continue;
    t->id = g_host.next_timer_id++;
    uint32_t interval = repeat ? (delay_ms ? delay_ms : 1) : 0;
    t->time = g_host.now + (repeat ? interval : delay_ms);
    t->interval = interval;
    t->fn = fn;
    t->context = context;
    return t->id;
  }
  fprintf(stderr, "out of host timers\n");
  exit(1);
}

void plat_timer_cancel(uint32_t id) {
  for (int i = 0; i < HOST_TIMERS; i++)
    if (g_host.timers[i].id == id) g_host.timers[i].id = 0;
}

void host_advance(int64_t ms) {
  int64_t target = g_host.now + ms;
  for (int guard = 0;; guard++) {
    HostTimer *next = NULL;
    for (int i = 0; i < HOST_TIMERS; i++) {
      HostTimer *t = &g_host.timers[i];
      if (!t->id || t->time > target) continue;
      if (!next || t->time < next->time || (t->time == next->time && t->id < next->id)) next = t;
    }
    if (!next) break;
    if (guard > 1000000) {
      fprintf(stderr, "timer loop did not settle\n");
      exit(1);
    }
    g_host.now = next->time;
    PlatTimerFn fn = next->fn;
    void *context = next->context;
    if (!next->interval)
      next->id = 0;
    else
      next->time = g_host.now + next->interval;
    fn(context);
  }
  g_host.now = target;
}

static void record_simple(JsonBuf *b, int *count, const char *name) {
  sep(b, count);
  jb_raw(b, "[");
  jb_str(b, name);
  jb_raw(b, "]");
}

void plat_vibe(PlatVibe kind) {
  static const char *const names[] = {"shortPulse", "longPulse", "doublePulse", "cancel"};
  record_simple(&g_host.vibes, &g_host.vibe_count, names[kind]);
}

void plat_vibe_pattern(const uint32_t *durations, int count) {
  sep(&g_host.vibes, &g_host.vibe_count);
  jb_raw(&g_host.vibes, "[\"pattern\",[");
  for (int i = 0; i < count; i++) {
    if (i) jb_raw(&g_host.vibes, ",");
    jb_num(&g_host.vibes, durations[i]);
  }
  jb_raw(&g_host.vibes, "]]");
}

void plat_light(bool on) { (void)on; }
bool plat_speaker_available(void) { return g_host.speaker; }
bool plat_quiet_time(void) { return g_host.quiet_time; }
void plat_find_pebble_beep(void) { record_simple(&g_host.native_calls, &g_host.native_count, "findPebbleBeep"); }
void plat_find_pebble_quiet(void) { record_simple(&g_host.native_calls, &g_host.native_count, "findPebbleQuiet"); }
void plat_alarm_beep(void) { record_simple(&g_host.native_calls, &g_host.native_count, "alarmBeep"); }

bool plat_battery_percent(int *percent) {
  if (g_host.battery < 0) return false;
  *percent = g_host.battery;
  return true;
}

bool plat_app_connected(void) { return g_host.connected; }

static const char *const KEY_NAMES[MSG_KEY_COUNT] = {"COMMAND", "DATA", "ERROR", "CONFIGURED", "DIAGNOSTICS", "RESULT"};

bool plat_msg_write(const MsgEntry *entries, int count) {
  g_host.write_count += 1;
  if (g_host.fail_next_writes > 0) {
    g_host.fail_next_writes -= 1;
    return false;
  }
  sep(&g_host.writes, &g_host.writes_n);
  jb_raw(&g_host.writes, "[");
  for (int i = 0; i < count; i++) {
    if (i) jb_raw(&g_host.writes, ",");
    jb_raw(&g_host.writes, "[");
    jb_str(&g_host.writes, KEY_NAMES[entries[i].key]);
    jb_raw(&g_host.writes, ",");
    jb_str(&g_host.writes, entries[i].value);
    jb_raw(&g_host.writes, "]");
  }
  jb_raw(&g_host.writes, "]");
  return true;
}

void plat_msg_reopen(void) { g_host.reopens += 1; }
void plat_log(const char *text) { (void)text; }

// ---- lifecycle ---------------------------------------------------------------

void host_reset_records(void) {
  jb_reset(&g_host.log);
  g_host.log_count = 0;
  jb_reset(&g_host.vibes);
  g_host.vibe_count = 0;
  jb_reset(&g_host.native_calls);
  g_host.native_count = 0;
  jb_reset(&g_host.writes);
  g_host.writes_n = 0;
  g_host.write_count = 0;
}

void host_init(bool round, int64_t now) {
  JsonBuf keep[4] = {g_host.log, g_host.vibes, g_host.native_calls, g_host.writes};
  memset(&g_host, 0, sizeof(g_host));
  g_host.log = keep[0];
  g_host.vibes = keep[1];
  g_host.native_calls = keep[2];
  g_host.writes = keep[3];
  g_host.width = round ? 260 : 200;
  g_host.height = round ? 260 : 228;
  g_host.round = round;
  g_host.now = now;
  g_host.next_timer_id = 1;
  g_host.speaker = true;
  g_host.battery = 100;
  g_host.connected = true;
  host_reset_records();
}
