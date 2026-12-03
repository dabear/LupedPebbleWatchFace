#pragma once
// The Luped watchface: the C port of main.js.in's CrimsonBearWatchface for the
// luped variant (helper, demoTestOnly and allowShakeDebugActionTestOnly off).
// face.c holds state, messaging, scheduling, alarms and diagnostics; layout.c
// the drawing. Names follow the JavaScript methods.
#include <stdbool.h>
#include <stdint.h>

#include "platform.h"
#include "sha256.h"
#include "ui.h"
#include "val.h"

#define MAX_READINGS 64
#define TEXT_MAX 64

typedef enum {
  DIR_DOUBLE_DOWN,
  DIR_SINGLE_DOWN,
  DIR_FORTY_FIVE_DOWN,
  DIR_FLAT,
  DIR_FORTY_FIVE_UP,
  DIR_SINGLE_UP,
  DIR_DOUBLE_UP,
  DIR_NONE,  // the initial "NONE": no glyph, "?" is drawn
} Direction;

typedef struct {
  Val glucose, delta;
  Direction direction;
  double readings[MAX_READINGS];
  int reading_count;
  bool mmol;  // units "mmol/L" (else "mg/dL")
  Val updated;
  bool configured;
  bool full_screen;
  Val host_alert_state;
  Val alert_event;
  bool has_error;      // error != null
  bool error_is_number; // ERROR arrived as a number (0 is falsy)
  bool error_truthy;    // Boolean(error)
  char error[TEXT_MAX];
  int battery;
  Val iob, cob, last_loop, closed_loop, status_line;
} FaceState;

typedef struct {
  Val event, level;
  int64_t at;
  int64_t outcome;
} Buzz;

typedef struct {
  int64_t started_at, startup_id;
  int64_t full_draws, full_draw_ms, full_draw_max_ms;
  int64_t minute_draws, minute_draw_ms, minute_draw_max_ms;
  int64_t render_failures, render_retries, data_messages, refresh_requests, refresh_deferred;
  int64_t stale_transitions, stale_alarms, stale_age_max_ms;
  int64_t phone_disconnects, phone_disconnected_ms, phone_disconnected_max_ms;
  int64_t incoming_messages, incoming_bytes, outgoing_messages, outgoing_bytes;
  int64_t refresh_responses, refresh_response_ms, refresh_response_max_ms;
  int64_t latency_buckets[8];
  int64_t invalidated_pixels;
  int64_t late_minute_events, minute_event_late_ms, minute_event_late_max_ms;
  int64_t popups, silent_alert_events;
  Buzz buzzes[5];
  int buzz_count;
} Diagnostics;

typedef struct {
  bool valid;  // footerState fields are null until the first footer
  char clock[8], date[12], battery[8];
  bool has_clock, has_date, has_battery;
  double battery_width, clock_width;
  int connected;  // -1 null
} FooterState;

// What the last successful write carried, to put back if its send fails.
typedef struct {
  bool bolus, speaker, refresh, telemetry;
  char bolus_command[160];
} LastWrite;

typedef struct {
  FaceState state;
  bool configuration_known;
  bool stale;
  double find_until;
  uint32_t find_timer;
  int find_steps;
  bool has_speaker, quiet_time, speaker_report_pending;
  bool has_data_signature;
  uint32_t data_signature;
  FooterState footer;
  bool has_pending_minute_date;
  int64_t pending_minute_date;
  bool pending_full_render, pending_minute_render;
  uint32_t pending_render_delay;
  uint32_t render_timer;
  bool render_busy;
  int render_retry_count;
  int last_rendered_full_screen;  // -1 null
  bool refresh_pending;
  int64_t last_refresh_requested_at, refresh_started_at;
  bool is_connected;
  int64_t phone_disconnected_at;
  bool telemetry_pending;
  int64_t telemetry_due_at, last_telemetry_sent_at, last_battery_sample_at, last_minute_event_at;
  int64_t startup_id;
  Diagnostics diagnostics;
  bool has_rendered_configured_face;
  bool battery_ok;
  int64_t covered_at;
  // Host and protocol
  Val host;
  bool host_change;
  Val host_change_from, host_change_to;
  Val new_protocol;  // falsy: none
  // A request's answer ("<action>:<outcome>[:<reason>]")
  bool has_result;
  char result[TEXT_MAX];
  int64_t result_until;
  // The phone's bolus key
  bool has_bolus_auth;
  char bolus_sid[40];
  HmacKey bolus_key;
  int64_t bolus_seq;
  bool has_bolus_command;
  char bolus_command[160];
  int64_t reopened_at;
  LastWrite last_write;
  bool has_last_alert_event;  // lastAlertEvent !== undefined
  Val last_alert_event;
  // Graph-mode layout remembered for minute redraws
  bool has_status_y;
  double status_y;
  bool has_status_ring;
  double ring_cx, ring_cy, ring_radius;
  int loop_fresh;
} Face;

extern Face g_face;

void face_init(void);   // the constructor
void face_start(void);  // start()

// Events from the watch
void face_on_connected(void);                    // watch "connected"
void face_on_minute(int64_t date_ms);            // "minutechange" with event.date
void face_on_will_focus(bool focused);           // "willFocus"
void face_on_resize(void);                       // "resize"
void face_on_writable(void);                     // Message onWritable
void face_on_suspend(void);                      // Message onSuspend
void face_on_send_failed(void);                  // the last write's send failed: not connected
// Message onReadable: entries as [key, value]; values are strings, numbers
// arrive as their decimal text with is_number set.
typedef struct {
  MsgKey key;
  const char *value;
  bool is_number;
  double number;
} InEntry;
void face_on_readable(const InEntry *entries, int count);

// Methods the tests call directly
void face_draw(void);
void face_draw_now(void);
void face_draw_minute_now(bool has_date, int64_t date_ms);
void face_flush_outbound(void);
void face_request_data_refresh(void);
void face_find_pebble(double seconds);
int face_loop_freshness(void);
void face_set_phone_connected(bool connected);

// Shared with layout.c
void face_request_render(int priority, uint32_t delay, bool has_date, int64_t date_ms);
void face_record_draw(bool full, int64_t started_at, int64_t invalidated_pixels);
void face_recover_render(void);
void face_vibe(void);  // the glucose-alarm pattern

// layout.c
void layout_face(bool draw_footer, bool preserve_static);
void layout_draw_minute_now(bool has_date, int64_t date_ms);
