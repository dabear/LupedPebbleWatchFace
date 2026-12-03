// The face's handling of a failed display transaction (the watch's display
// list full), which the goldens can't show: the minute redraw stops at the
// failed patch like the JavaScript's catch, before later patches draw and
// before the cached footer widths and texts move on, and schedules a retry.
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "face.h"
#include "host.h"

int main(void) {
  setenv("TZ", "Europe/Oslo", 1);
  tzset();
  host_init(false, 1700000000000LL);
  face_init();
  g_face.configuration_known = true;
  g_face.is_connected = true;
  g_face.state.configured = true;
  val_number(&g_face.state.glucose, 142);
  val_number(&g_face.state.updated, 1700000000000.0);
  g_face.state.battery = 85;
  face_draw_now();
  double clock_width = g_face.footer.clock_width;
  char clock[8];
  strcpy(clock, g_face.footer.clock);

  // Minute 23:14 with a new battery level: the clock patch (the first
  // transaction) fails.
  g_face.state.battery = 84;
  host_reset_records();
  g_host.end_count = 0;
  g_host.fail_end_at = 1;
  face_draw_minute_now(true, 1700000060000LL);
  // The clock patch is the only transaction: the battery patch never began.
  int begins = 0;
  for (const char *p = g_host.log.data; (p = strstr(p, "[\"begin\"")); p++) begins++;
  assert(begins == 1);
  // Nothing cached moved on, and a retry is queued.
  assert(g_face.footer.clock_width == clock_width);
  assert(strcmp(g_face.footer.clock, clock) == 0);
  assert(strcmp(g_face.footer.battery, "85%") == 0);
  assert(g_face.render_timer != 0);
  assert(g_face.diagnostics.render_failures == 1);
  puts("face: a failed minute patch stops the redraw");
  return 0;
}
