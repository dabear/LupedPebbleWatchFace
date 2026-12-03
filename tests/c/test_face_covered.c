// The face with the watch's real display list (ui_pebble.c, stub SDK) while
// a pop-up covers it: PebbleOS doesn't render the window then, so frames
// queue. Minute ticks fill the queue, a new reading arrives, and when the
// pop-up closes the screen must show the new reading, not the old one
// (round 3 review, finding 1).
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <pebble.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "face.h"

void ui_pebble_init(Layer *root);

// ---- a minimal platform.h: a virtual clock and timers ----------------------

static int64_t s_now = 1700000000000LL;

typedef struct {
  uint32_t id;
  int64_t time;
  uint32_t interval;
  PlatTimerFn fn;
  void *context;
} Timer;
static Timer s_timers[16];
static uint32_t s_next_id = 1;

int64_t plat_now_ms(void) { return s_now; }
void plat_local_time(int64_t ms, PlatTime *out) {
  time_t seconds = (time_t)(ms / 1000);
  struct tm tm;
  localtime_r(&seconds, &tm);
  out->hour = tm.tm_hour;
  out->minute = tm.tm_min;
  out->mday = tm.tm_mday;
  out->wday = tm.tm_wday;
}
uint32_t plat_timer_start(uint32_t delay_ms, bool repeat, PlatTimerFn fn, void *context) {
  for (int i = 0; i < 16; i++) {
    if (s_timers[i].id) continue;
    s_timers[i] = (Timer){s_next_id++, s_now + delay_ms, repeat ? delay_ms : 0, fn, context};
    return s_timers[i].id;
  }
  abort();
}
void plat_timer_cancel(uint32_t id) {
  for (int i = 0; i < 16; i++)
    if (s_timers[i].id == id) s_timers[i].id = 0;
}
static void advance(int64_t ms) {
  int64_t target = s_now + ms;
  for (;;) {
    Timer *next = NULL;
    for (int i = 0; i < 16; i++)
      if (s_timers[i].id && s_timers[i].time <= target && (!next || s_timers[i].time < next->time)) next = &s_timers[i];
    if (!next) break;
    s_now = next->time;
    PlatTimerFn fn = next->fn;
    void *context = next->context;
    if (next->interval)
      next->time += next->interval;
    else
      next->id = 0;
    fn(context);
  }
  s_now = target;
}
void plat_vibe(PlatVibe kind) { (void)kind; }
void plat_vibe_pattern(const uint32_t *durations, int count) { (void)durations, (void)count; }
void plat_light(bool on) { (void)on; }
bool plat_speaker_available(void) { return false; }
bool plat_quiet_time(void) { return false; }
void plat_find_pebble_beep(void) {}
void plat_find_pebble_quiet(void) {}
void plat_alarm_beep(void) {}
bool plat_battery_percent(int *percent) {
  *percent = 85;
  return true;
}
bool plat_app_connected(void) { return true; }
bool plat_msg_write(const MsgEntry *entries, int count) {
  (void)entries, (void)count;
  return true;
}
void plat_msg_reopen(void) {}
void plat_log(const char *text) { (void)text; }

static void data(int glucose) {
  char json[160];
  snprintf(json, sizeof(json), "[1,%d,-3,3,[150,148,147,146],0,%lld,0,0,1,1.25,12,%lld,1,null,\"Loop\"]", glucose,
           (long long)s_now, (long long)s_now);
  InEntry e[2] = {{MSG_CONFIGURED, "1", true, 1}, {MSG_DATA, json, false, 0}};
  face_on_readable(e, 2);
  advance(0);
}

int main(void) {
  setenv("TZ", "Europe/Oslo", 1);
  tzset();
  ui_pebble_init(stub_root(200, 228));
  face_init();
  face_start();
  advance(0);
  data(110);
  stub_render_pass();
  assert(strstr(stub_texts, "110|"));

  // A pop-up covers the face: no render passes. Ten minute ticks queue their
  // patches until the display list is full.
  for (int minute = 1; minute <= 10; minute++) {
    advance(60000);
    face_on_minute(s_now);
    advance(1500);  // the 1 s retry
  }
  // The new reading arrives while still covered (an urgent low).
  data(52);
  advance(1500);
  for (int minute = 11; minute <= 13; minute++) {
    advance(60000);
    face_on_minute(s_now);
    advance(1500);
  }

  // The pop-up closes: PebbleOS renders the window again.
  stub_render_pass();
  // The glucose drawn is the new reading, and the old one doesn't come back.
  assert(strstr(stub_texts, "52|"));
  assert(!strstr(stub_texts, "110|"));
  stub_render_pass();
  puts("face: covered by a pop-up, the new reading shows when it closes");
  return 0;
}
