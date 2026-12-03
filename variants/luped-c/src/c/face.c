// The Luped watchface's state, phone messaging, render scheduling, alarms and
// diagnostics: main.js.in's CrimsonBearWatchface (luped variant), method by
// method. Drawing is in layout.c.
#include "face.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "jsnum.h"
#include "jval.h"
#include "strbuf.h"

#define BATTERY_SAMPLE_INTERVAL_MS (5 * 60 * 1000)
#define DIAGNOSTICS_INTERVAL_MS (60 * 60 * 1000)
#define DIAGNOSTICS_PIGGYBACK_GRACE_MS (15 * 60 * 1000)
#define FIND_MAX_SECONDS 300
#define FIND_REPEAT_MS 2500

Face g_face;
#define F (&g_face)

static const char *const KEY_NAMES[MSG_KEY_COUNT] = {
    "COMMAND", "DATA", "ERROR", "CONFIGURED", "DIAGNOSTICS", "RESULT",
};

static void face_check_quiet_time(void);
static void face_check_host_alert(void);
static bool face_update_stale_state(int64_t now);
static void face_update_battery(void);

static int64_t max64(int64_t a, int64_t b) { return a > b ? a : b; }

// vibe(): the glucose-alarm pattern, 300 then eight times 100, 50, 100, 300.
void face_vibe(void) {
  uint32_t pattern[33];
  int n = 0;
  pattern[n++] = 300;
  for (int i = 0; i < 8; i++) {
    pattern[n++] = 100;
    pattern[n++] = 50;
    pattern[n++] = 100;
    pattern[n++] = 300;
  }
  plat_vibe_pattern(pattern, n);
}

// Runtime diagnostics

static void new_diagnostics(void) {
  memset(&F->diagnostics, 0, sizeof(F->diagnostics));
  F->diagnostics.started_at = plat_now_ms();
  F->diagnostics.startup_id = F->startup_id;
}

static void ensure_diagnostics_window(void) {
  if (plat_now_ms() - F->diagnostics.started_at >= 48LL * 60 * 60 * 1000) new_diagnostics();
}

// addDiagnostic / countDiagnostic: the window check first, then the field (the
// field's address is stable across a reset).
static void diag_add(int64_t *field, int64_t amount) {
  ensure_diagnostics_window();
  *field += amount;
}

#define DIAG(name) (&F->diagnostics.name)

// Elapsed time here covers building the frame's display list: on the watch the
// pixels are drawn afterwards, in the layers' update procs (ui_pebble.c), so
// fullDrawMs/minuteDrawMs no longer include rasterising as they did in Alloy.
void face_record_draw(bool full, int64_t started_at, int64_t invalidated_pixels) {
  ensure_diagnostics_window();
  int64_t elapsed = max64(0, plat_now_ms() - started_at);
  Diagnostics *d = &F->diagnostics;
  if (full) {
    d->full_draws += 1;
    d->full_draw_ms += elapsed;
    d->full_draw_max_ms = max64(d->full_draw_max_ms, elapsed);
  } else {
    d->minute_draws += 1;
    d->minute_draw_ms += elapsed;
    d->minute_draw_max_ms = max64(d->minute_draw_max_ms, elapsed);
  }
  d->invalidated_pixels += invalidated_pixels;
}

static void json_val(StrBuf *sb, const Val *v) {
  char text[VAL_TEXT * 2];
  if (val_json(v, text, sizeof(text)) < 0)
    sb_str(sb, "null");  // undefined in an array stringifies as null
  else
    sb_str(sb, text);
}

static void diagnostics_snapshot(char *out, size_t cap) {
  ensure_diagnostics_window();
  const Diagnostics *d = &F->diagnostics;
  int64_t now = plat_now_ms();
  int64_t active = F->phone_disconnected_at ? max64(0, now - F->phone_disconnected_at) : 0;
  StrBuf sb;
  sb_init(&sb, out, cap);
  const int64_t head[] = {
      2,
      now,
      F->state.battery,
      d->started_at,
      d->startup_id,
      d->full_draws,
      d->full_draw_ms,
      d->full_draw_max_ms,
      d->minute_draws,
      d->minute_draw_ms,
      d->minute_draw_max_ms,
      d->render_failures,
      d->render_retries,
      d->data_messages,
      d->refresh_requests,
      d->refresh_deferred,
      // On-watch threshold alarms are CrimsonBear only.
      0,
      0,
      0,
      d->incoming_messages,
      d->incoming_bytes,
      d->outgoing_messages,
      d->outgoing_bytes,
      d->refresh_responses,
      d->refresh_response_ms,
      d->refresh_response_max_ms,
      d->invalidated_pixels,
      d->late_minute_events,
      d->minute_event_late_ms,
      d->minute_event_late_max_ms,
  };
  sb_char(&sb, '[');
  for (size_t i = 0; i < sizeof(head) / sizeof(head[0]); i++) {
    sb_int(&sb, head[i]);
    sb_char(&sb, ',');
  }
  sb_char(&sb, '[');
  for (int i = 0; i < 8; i++) {
    if (i) sb_char(&sb, ',');
    sb_int(&sb, d->latency_buckets[i]);
  }
  sb_str(&sb, "],");
  const int64_t tail[] = {
      d->stale_transitions,
      d->stale_alarms,
      d->stale_age_max_ms,
      d->phone_disconnects,
      d->phone_disconnected_ms + active,
      max64(d->phone_disconnected_max_ms, active),
      F->is_connected ? 0 : 1,
      d->popups,
  };
  for (size_t i = 0; i < sizeof(tail) / sizeof(tail[0]); i++) {
    sb_int(&sb, tail[i]);
    sb_char(&sb, ',');
  }
  sb_char(&sb, '[');
  for (int i = 0; i < d->buzz_count; i++) {
    const Buzz *b = &d->buzzes[i];
    if (i) sb_char(&sb, ',');
    sb_char(&sb, '[');
    json_val(&sb, &b->event);
    sb_char(&sb, ',');
    json_val(&sb, &b->level);
    sb_char(&sb, ',');
    sb_int(&sb, b->at);
    sb_char(&sb, ',');
    sb_int(&sb, b->outcome);
    sb_char(&sb, ']');
  }
  sb_str(&sb, "],");
  sb_int(&sb, d->silent_alert_events);
  sb_char(&sb, ']');
}

static void record_latency(int64_t elapsed) {
  static const int64_t limits[] = {250, 500, 1000, 2000, 5000, 10000, 20000};
  int index = 7;
  for (int i = 0; i < 7; i++) {
    if (elapsed <= limits[i]) {
      index = i;
      break;
    }
  }
  F->diagnostics.latency_buckets[index] += 1;
}

static void reset_diagnostics(void) {
  new_diagnostics();
  F->last_minute_event_at = 0;
  F->last_telemetry_sent_at = plat_now_ms();
  F->telemetry_pending = false;
  F->telemetry_due_at = 0;
  F->phone_disconnected_at = F->is_connected ? 0 : plat_now_ms();
}

static void reset_footer_state(void) {
  memset(&F->footer, 0, sizeof(F->footer));
  F->footer.connected = -1;
}

// Lifecycle

void face_init(void) {
  memset(F, 0, sizeof(*F));
  FaceState *s = &F->state;
  val_null(&s->glucose);
  val_null(&s->delta);
  s->direction = DIR_NONE;
  s->mmol = false;
  val_number(&s->updated, 0);
  val_number(&s->host_alert_state, 0);
  val_undefined(&s->alert_event);
  s->battery = 100;
  val_undefined(&s->iob);
  val_undefined(&s->cob);
  val_undefined(&s->last_loop);
  val_undefined(&s->closed_loop);
  val_undefined(&s->status_line);
  reset_footer_state();
  F->last_rendered_full_screen = -1;
  F->refresh_pending = true;
  F->last_telemetry_sent_at = plat_now_ms();
  F->startup_id = plat_now_ms();
  new_diagnostics();
  val_undefined(&F->host);
  val_undefined(&F->new_protocol);
  val_undefined(&F->last_alert_event);
}

static void face_start_message_service(void) {
  // onWritable may run before the Message is assigned: flush once it is.
  face_flush_outbound();
}

static void face_check_connection(void) {
  bool connected = plat_app_connected();
  plat_log(connected ? "Connected: true" : "Connected: false");
  face_set_phone_connected(connected);
}

void face_start(void) {
  face_draw();
  if (plat_speaker_available()) {
    F->has_speaker = true;
    F->quiet_time = plat_quiet_time();
    F->speaker_report_pending = true;
  }
  // startBatteryService: sample on the minute wake-up, no subscription.
  F->battery_ok = true;
  face_update_battery();
  F->last_battery_sample_at = plat_now_ms();
  face_start_message_service();
  face_check_connection();
}

void face_on_connected(void) { face_check_connection(); }

void face_on_will_focus(bool focused) {
  F->covered_at = focused ? 0 : plat_now_ms();
  if (focused) return;
  diag_add(DIAG(popups), 1);
  Diagnostics *d = &F->diagnostics;
  if (d->buzz_count) {
    Buzz *buzz = &d->buzzes[d->buzz_count - 1];
    if (buzz->outcome < 0 && F->covered_at - buzz->at < 4700) {
      int64_t delay = F->covered_at - buzz->at;
      buzz->outcome = delay ? delay : 1;
    }
  }
}

void face_on_resize(void) {
  F->has_rendered_configured_face = false;
  F->last_rendered_full_screen = -1;
  reset_footer_state();
  face_draw();
}

// Full-render scheduling and recovery

static void render_timer_fired(void *context) {
  (void)context;
  F->render_timer = 0;
  if (F->render_busy) return;
  bool full = F->pending_full_render;
  bool minute = F->pending_minute_render;
  bool has_date = F->has_pending_minute_date;
  int64_t date = F->pending_minute_date;
  F->pending_full_render = false;
  F->pending_minute_render = false;
  F->has_pending_minute_date = false;
  F->pending_render_delay = 0;
  F->render_busy = true;
  // Both are serviced when coalesced: a full/content draw never touches the
  // footer band, so a footer-only request must still run drawMinuteNow().
  if (full) face_draw_now();
  if (minute) face_draw_minute_now(has_date, date);
  F->render_busy = false;
  if (F->pending_full_render || F->pending_minute_render)
    face_request_render(F->pending_full_render ? 3 : 2, 0, false, 0);
}

void face_request_render(int priority, uint32_t delay, bool has_date, int64_t date_ms) {
  if (priority >= 3)
    F->pending_full_render = true;
  else if (priority == 2) {
    F->pending_minute_render = true;
    if (has_date) {
      F->has_pending_minute_date = true;
      F->pending_minute_date = date_ms;
    }
  }
  if (delay > F->pending_render_delay) F->pending_render_delay = delay;
  if (F->render_busy || F->render_timer) return;
  F->render_timer = plat_timer_start(F->pending_render_delay, false, render_timer_fired, NULL);
}

void face_draw(void) { face_request_render(3, 0, false, 0); }

void face_recover_render(void) {
  if (ui_take_lost()) {
    // Frames queued while the window couldn't render were dropped (the C
    // port's display list; Poco would have drawn them into the framebuffer):
    // repaint everything, and don't count this against the single retry.
    F->has_rendered_configured_face = false;
    F->render_retry_count = 0;
  }
  diag_add(DIAG(render_failures), 1);
  F->render_retry_count += 1;
  if (F->render_retry_count > 1) return;
  diag_add(DIAG(render_retries), 1);
  face_request_render(3, 1000, false, 0);
}

static bool covered_by_warning(void) { return F->host_change || val_truthy(&F->new_protocol); }

void face_draw_now(void) {
  int64_t started_at = plat_now_ms();
  bool content_only = F->state.configured && F->has_rendered_configured_face &&
                      F->last_rendered_full_screen == (int)F->state.full_screen;
  // The warning and find screens cover the footer too.
  if (covered_by_warning() || F->find_until) content_only = false;
  // Round Large Glucose has no footer row: its clock, date and battery are inside the ring.
  if (ui_round() && F->state.full_screen) content_only = false;
  int64_t invalidated =
      (int64_t)ui_width() * (content_only ? ui_height() - 30 : ui_height());
  if (content_only)
    ui_begin(0, 0, ui_width(), ui_height() - 30);
  else
    ui_begin_full();
  layout_face(!content_only, content_only);
  ui_end();
  if (ui_failed()) {
    face_record_draw(true, started_at, invalidated);
    // Never begin a fallback transaction immediately after a display error.
    face_recover_render();
    return;
  }
  F->has_rendered_configured_face = F->state.configured;
  // The warning screen isn't the face: the first draw after it repaints all of it.
  if (covered_by_warning() || F->find_until) F->has_rendered_configured_face = false;
  F->last_rendered_full_screen = F->state.full_screen;
  face_record_draw(true, started_at, invalidated);
  F->render_retry_count = 0;
}

void face_draw_minute_now(bool has_date, int64_t date_ms) { layout_draw_minute_now(has_date, date_ms); }

// Minute events

void face_on_minute(int64_t now) {
  face_check_quiet_time();
  if (!F->state.configured) return;
  // The alarm buzz every minute while the warning screen shows.
  if (covered_by_warning()) face_vibe();
  ensure_diagnostics_window();
  if (F->last_minute_event_at) {
    int64_t late = max64(0, now - F->last_minute_event_at - 60000);
    F->diagnostics.minute_event_late_ms += late;
    F->diagnostics.minute_event_late_max_ms = max64(F->diagnostics.minute_event_late_max_ms, late);
    if (late >= 1000) diag_add(DIAG(late_minute_events), 1);
  }
  F->last_minute_event_at = now;
  // A request's outcome shows for a minute (or until the next reading).
  if (F->has_result && now >= F->result_until) {
    F->has_result = false;
    face_request_render(3, 0, false, 0);
  }
  if (now - F->last_battery_sample_at >= BATTERY_SAMPLE_INTERVAL_MS) {
    face_update_battery();
    F->last_battery_sample_at = now;
  }
  if (!F->telemetry_pending && now - F->last_telemetry_sent_at >= DIAGNOSTICS_INTERVAL_MS) {
    // Let telemetry ride the next outbound message.
    F->telemetry_pending = true;
    F->telemetry_due_at = now;
  }
  if (F->telemetry_pending && now - F->telemetry_due_at >= DIAGNOSTICS_PIGGYBACK_GRACE_MS)
    face_flush_outbound();
  bool stale_changed = face_update_stale_state(now);
  face_request_render(stale_changed ? 3 : 2, 0, true, now);
}

// Watch hardware services

static void face_update_battery(void) {
  // Optional: a failing sensor must not take the minute tick down with it.
  int percent;
  if (!F->battery_ok || !plat_battery_percent(&percent)) return;
  if (percent == F->state.battery) return;
  F->state.battery = percent;
}

static void face_check_quiet_time(void) {
  if (!F->has_speaker) return;
  bool quiet = plat_quiet_time();
  if (quiet == F->quiet_time) return;
  F->quiet_time = quiet;
  F->speaker_report_pending = true;
  face_flush_outbound();
}

// Find my Pebble

static void find_step(void *context);

void face_find_pebble(double seconds) {
  bool was_finding = F->find_until != 0;
  if (F->find_timer) plat_timer_cancel(F->find_timer);
  F->find_timer = 0;
  F->find_until = seconds > 0
                      ? (double)plat_now_ms() + (seconds < FIND_MAX_SECONDS ? seconds : FIND_MAX_SECONDS) * 1000
                      : 0;
  if (F->find_until) {
    F->find_steps = 0;
    plat_light(true);
    find_step(NULL);
    F->find_timer = plat_timer_start(FIND_REPEAT_MS, true, find_step, NULL);
  } else if (was_finding) {
    plat_vibe(PLAT_VIBE_CANCEL);
    plat_find_pebble_quiet();
    plat_light(false);
  }
  if (was_finding || F->find_until) face_draw();
}

static void find_step(void *context) {
  (void)context;
  if ((double)plat_now_ms() >= F->find_until) {
    face_find_pebble(0);
    return;
  }
  if (F->find_steps % 2 == 0) face_vibe();
  F->find_steps += 1;
  plat_find_pebble_beep();
}

// Watch-to-phone messaging

void face_request_data_refresh(void) {
  F->refresh_pending = true;
  face_flush_outbound();
}

static void face_request_diagnostics(void) {
  F->telemetry_pending = true;
  face_flush_outbound();
}

void face_set_phone_connected(bool connected) {
  if (connected == F->is_connected) {
    if (connected) face_flush_outbound();
    return;
  }
  int64_t now = plat_now_ms();
  F->is_connected = connected;
  if (connected) {
    int64_t duration = F->phone_disconnected_at ? max64(0, now - F->phone_disconnected_at) : 0;
    diag_add(DIAG(phone_disconnected_ms), duration);
    F->diagnostics.phone_disconnected_max_ms = max64(F->diagnostics.phone_disconnected_max_ms, duration);
    F->phone_disconnected_at = 0;
    face_flush_outbound();
  } else {
    F->phone_disconnected_at = now;
    diag_add(DIAG(phone_disconnects), 1);
  }
  face_request_render(2, 0, false, 0);
}

void face_on_writable(void) { face_set_phone_connected(true); }
void face_on_suspend(void) { face_set_phone_connected(false); }

void face_flush_outbound(void) {
  if (!F->refresh_pending && !F->telemetry_pending && !F->has_bolus_command && !F->speaker_report_pending)
    return;
  MsgEntry values[2];
  int count = 0;
  // A bolus request takes the COMMAND key; a pending refresh follows it, then
  // the speaker report.
  bool bolus = F->has_bolus_command;
  bool speaker = !bolus && !F->refresh_pending && F->speaker_report_pending;
  if (bolus || F->refresh_pending)
    values[count++] = (MsgEntry){MSG_COMMAND, bolus ? F->bolus_command : "refresh"};
  else if (speaker)
    values[count++] = (MsgEntry){MSG_COMMAND, F->quiet_time ? "speaker:quiet" : "speaker:on"};
  // Up to 5 buzzes with their events: room for string-valued events too. On
  // the heap, once (the app image's static size is capped at 64 KB).
  enum { DIAGNOSTICS_BYTES = 2048 };
  static char *diagnostics;
  if (F->telemetry_pending && !diagnostics) diagnostics = malloc(DIAGNOSTICS_BYTES);
  if (F->telemetry_pending && diagnostics) {
    diagnostics_snapshot(diagnostics, DIAGNOSTICS_BYTES);
    values[count++] = (MsgEntry){MSG_DIAGNOSTICS, diagnostics};
  }
  // Only telemetry pending and no memory for it: nothing to send.
  if (!count) return;
  if (plat_msg_write(values, count)) {
    diag_add(DIAG(outgoing_messages), 1);
    int64_t bytes = 0;
    for (int i = 0; i < count; i++) bytes += (int64_t)strlen(KEY_NAMES[values[i].key]) + (int64_t)strlen(values[i].value);
    diag_add(DIAG(outgoing_bytes), bytes);
    F->last_write.bolus = bolus;
    if (bolus) strcpy(F->last_write.bolus_command, F->bolus_command);
    F->last_write.speaker = speaker;
    F->last_write.refresh = !bolus && !speaker && F->refresh_pending;
    F->last_write.telemetry = F->telemetry_pending;
    if (bolus)
      F->has_bolus_command = false;
    else if (speaker)
      F->speaker_report_pending = false;
    else if (F->refresh_pending) {
      F->refresh_pending = false;
      F->last_refresh_requested_at = plat_now_ms();
      F->refresh_started_at = F->last_refresh_requested_at;
      diag_add(DIAG(refresh_requests), 1);
    }
    if (F->telemetry_pending) {
      F->telemetry_pending = false;
      F->last_telemetry_sent_at = plat_now_ms();
    }
    return;
  }
  // The write failed. After the phone's first message, start the link over
  // (at most every 30 s); the new one sends what is pending. Before it, writes
  // wait for the startup handshake.
  if (F->has_data_signature && plat_now_ms() - F->reopened_at > 30000) {
    F->reopened_at = plat_now_ms();
    plat_msg_reopen();
    face_start_message_service();
    return;
  }
  // Keep the request pending: onWritable retries it.
  diag_add(DIAG(refresh_deferred), 1);
}

// The phone app's session was gone when the last write went out (its send
// failed: not connected, or no answer). In Alloy that write would have thrown,
// leaving the request pending; put it back, unless a newer one replaced it.
void face_on_send_failed(void) {
  LastWrite *w = &F->last_write;
  if (w->bolus && !F->has_bolus_command) {
    F->has_bolus_command = true;
    strcpy(F->bolus_command, w->bolus_command);
  }
  if (w->speaker) F->speaker_report_pending = true;
  if (w->refresh) F->refresh_pending = true;
  if (w->telemetry) F->telemetry_pending = true;
  memset(w, 0, sizeof(*w));
}

// Glucose alarms

static bool face_update_stale_state(int64_t now) {
  double updated = val_to_number(&F->state.updated);
  double age = isfinite(updated) && updated > 0 ? ((double)now - updated < 0 ? 0 : (double)now - updated) : 0;
  bool stale = age >= 15 * 60 * 1000;
  if (stale) {
    ensure_diagnostics_window();
    if (age > (double)F->diagnostics.stale_age_max_ms) F->diagnostics.stale_age_max_ms = (int64_t)age;
  }
  if (stale == F->stale) return false;
  F->stale = stale;
  if (stale) {
    diag_add(DIAG(stale_transitions), 1);
    // The no-recent-data buzz ignores the host's alarm mask.
    diag_add(DIAG(stale_alarms), 1);
    plat_vibe(PLAT_VIBE_SHORT);
  }
  return true;
}

// Loop's freshness thresholds: fresh up to 6 minutes, aging up to 16, stale
// after that or when unknown.
int face_loop_freshness(void) {
  if (!val_truthy(&F->state.last_loop)) return 2;
  double age = (double)plat_now_ms() - val_to_number(&F->state.last_loop);
  return age <= 360000 ? 0 : age <= 960000 ? 1 : 2;
}

// The sound with the alarm buzz when the phone asks for it (negative event).
static void alarm_beep(const Val *event) {
  if (F->has_speaker && val_to_number(event) < 0) plat_alarm_beep();
}

static void face_check_host_alert(void) {
  const Val *event = &F->state.alert_event;
  if (F->last_alert_event.type != JV_UNDEFINED && !val_strict_equal(event, &F->last_alert_event)) {
    if (val_to_number(&F->state.host_alert_state) > 0) {
      // Find my Pebble's buzzes would drop the alarm's: the alarm ends the
      // search, then buzzes.
      if (F->find_until) face_find_pebble(0);
      Buzz buzz;
      buzz.event = *event;
      buzz.level = F->state.host_alert_state;
      buzz.at = plat_now_ms();
      buzz.outcome = F->covered_at ? 0 : -1;
      face_vibe();
      alarm_beep(event);
      ensure_diagnostics_window();
      Diagnostics *d = &F->diagnostics;
      if (d->buzz_count == 5) {
        memmove(&d->buzzes[0], &d->buzzes[1], sizeof(Buzz) * 4);
        d->buzz_count = 4;
      }
      d->buzzes[d->buzz_count++] = buzz;
    } else {
      diag_add(DIAG(silent_alert_events), 1);
    }
  }
  F->last_alert_event = *event;
}

// Phone-to-watch messaging

static uint32_t fnv(uint32_t hash, const char *s) {
  for (; *s; s++) hash = (hash ^ (uint8_t)*s) * 16777619u;
  return hash;
}

// JSON.stringify of a field for the data signature; undefined fields are left out.
static uint32_t sign_val(uint32_t hash, const char *name, const Val *v) {
  char text[VAL_TEXT * 2];
  if (val_json(v, text, sizeof(text)) < 0) return hash;
  hash = fnv(hash, name);
  return fnv(fnv(hash, text), ",");
}

static const char *const DIRECTION_INDEX[] = {"0", "1", "2", "3", "4", "5", "6"};

// LUPED_DIRECTIONS[values[3]] || "Flat": a property lookup, so 3 and "3" both
// name the fourth; anything else is Flat.
static Direction direction_from(const JvPool *pool, const JVal *j) {
  if (j->type == JV_NUMBER) {
    for (int i = 0; i < 7; i++)
      if (j->num == i) return (Direction)i;
  } else if (j->type == JV_STRING) {
    for (int i = 0; i < 7; i++)
      if (j->len == 1 && strcmp(j->str, DIRECTION_INDEX[i]) == 0) return (Direction)i;
  } else if (j->type == JV_ARRAY && j->count == 1) {
    // String([4]) is "4", so a one-element array names the same arrow.
    JVal only = jv_index(pool, j, 0);
    return direction_from(pool, &only);
  }
  return DIR_FLAT;
}

// One DATA message. It returns early, leaving the state as it was, when the
// message is dropped (newer protocol, another host) or unreadable. Its large
// working values are static: the app stack is 4 KB on the watch.
static void read_data(const char *text, bool *needs_full_draw, bool *received_data) {
  // On the heap, once: the app image's static size is capped at 64 KB.
  enum { NODES = 128, STRINGS = 640 };
  static JVal *nodes;
  static char *strings;
  if (!nodes) nodes = malloc(sizeof(JVal) * NODES);
  if (!strings) strings = malloc(STRINGS);
  JvPool pool = {nodes, nodes ? NODES : 0, 0, strings, strings ? STRINGS : 0, 0};
  JVal root;
  if (!jv_parse(&pool, text, strlen(text), &root) || root.type == JV_NULL || root.type == JV_UNDEFINED) {
    // JSON.parse threw, or values[0] of null did.
    *needs_full_draw = *needs_full_draw || !F->state.has_error || F->state.error_is_number ||
                       strcmp(F->state.error, "Bad response") != 0;
    F->state.has_error = true;
    F->state.error_is_number = false;
    F->state.error_truthy = true;
    strcpy(F->state.error, "Bad response");
    return;
  }
  static JVal v[17];
  for (int i = 0; i < 17; i++) v[i] = jv_index(&pool, &root, i);
  static Val version;
  val_from_json(&version, &pool, &v[0]);
  // A newer protocol may give these indexes other meanings.
  if (val_to_number(&version) > 1) {
    if (!val_truthy(&F->new_protocol)) {
      *needs_full_draw = true;
      face_vibe();
    }
    F->new_protocol = version;
    F->refresh_pending = false;
    return;
  }
  if (val_truthy(&F->new_protocol)) {
    val_number(&F->new_protocol, 0);
    *needs_full_draw = true;
  }
  static FaceState data;
  data = F->state;
  val_from_json(&data.glucose, &pool, &v[1]);
  val_from_json(&data.delta, &pool, &v[2]);
  data.direction = direction_from(&pool, &v[3]);
  data.reading_count = 0;
  if (v[4].type == JV_ARRAY) {
    for (int i = 0; i < v[4].count && data.reading_count < MAX_READINGS; i++) {
      Val item;
      JVal j = jv_index(&pool, &v[4], i);
      val_from_json(&item, &pool, &j);
      data.readings[data.reading_count++] = val_to_number(&item);
    }
  }
  static Val mmol;
  val_from_json(&mmol, &pool, &v[5]);
  data.mmol = val_truthy(&mmol);
  val_from_json(&data.updated, &pool, &v[6]);
  static Val full;
  val_from_json(&full, &pool, &v[7]);
  data.full_screen = val_truthy(&full);
  val_from_json(&data.host_alert_state, &pool, &v[8]);
  if (!val_truthy(&data.host_alert_state)) val_number(&data.host_alert_state, 0);
  val_from_json(&data.alert_event, &pool, &v[9]);
  val_from_json(&data.iob, &pool, &v[10]);
  val_from_json(&data.cob, &pool, &v[11]);
  val_from_json(&data.last_loop, &pool, &v[12]);
  val_from_json(&data.closed_loop, &pool, &v[13]);
  val_from_json(&data.status_line, &pool, &v[14]);
  // The first host named is the one this run follows; a different one later
  // stops the data until the face restarts.
  static Val host;
  val_from_json(&host, &pool, &v[15]);
  if (!val_nullish(&host) && val_nullish(&F->host))
    F->host = host;
  else if (!val_nullish(&host) && !val_strict_equal(&host, &F->host)) {
    if (!F->host_change) {
      F->host_change = true;
      F->host_change_from = F->host;
      F->host_change_to = host;
      F->has_bolus_auth = false;
      *needs_full_draw = true;
      face_vibe();
    }
    F->refresh_pending = false;
    return;
  }
  // JSON.stringify(data), as a hash.
  uint32_t signature = 2166136261u;
  signature = sign_val(signature, "glucose", &data.glucose);
  signature = sign_val(signature, "delta", &data.delta);
  {
    static const char *const names[] = {"DoubleDown", "SingleDown", "FortyFiveDown", "Flat",
                                        "FortyFiveUp", "SingleUp",   "DoubleUp",      "NONE"};
    signature = fnv(fnv(signature, "direction"), names[data.direction]);
  }
  {
    static char readings[VAL_TEXT * 8];
    if (jv_truthy(&v[4]))
      jv_stringify(&pool, &v[4], readings, sizeof(readings));
    else
      strcpy(readings, "[]");
    signature = fnv(fnv(signature, "readings"), readings);
  }
  signature = fnv(fnv(signature, "units"), data.mmol ? "mmol/L" : "mg/dL");
  signature = sign_val(signature, "updated", &data.updated);
  signature = fnv(fnv(signature, "fullScreen"), data.full_screen ? "true" : "false");
  signature = sign_val(signature, "hostAlertState", &data.host_alert_state);
  signature = sign_val(signature, "alertEvent", &data.alert_event);
  signature = sign_val(signature, "iob", &data.iob);
  signature = sign_val(signature, "cob", &data.cob);
  signature = sign_val(signature, "lastLoop", &data.last_loop);
  signature = sign_val(signature, "closedLoop", &data.closed_loop);
  signature = sign_val(signature, "statusLine", &data.status_line);

  double new_updated = val_to_number(&data.updated);
  double old_updated = val_to_number(&F->state.updated);
  bool reading_advanced = new_updated != old_updated;  // NaN !== NaN
  *needs_full_draw = *needs_full_draw || !F->has_data_signature || signature != F->data_signature ||
                     F->state.has_error;
  F->has_data_signature = true;
  F->data_signature = signature;
  data.has_error = false;
  data.error_is_number = false;
  data.error_truthy = false;
  data.error[0] = 0;
  F->state = data;
  if (reading_advanced) {
    F->last_refresh_requested_at = 0;
    F->has_result = false;
  }
  F->refresh_pending = false;
  *needs_full_draw = face_update_stale_state(plat_now_ms()) || *needs_full_draw;
  *received_data = true;
}

static bool starts_with(const char *s, const char *prefix) { return strncmp(s, prefix, strlen(prefix)) == 0; }

static bool ends_with(const char *s, const char *suffix) {
  size_t a = strlen(s), b = strlen(suffix);
  return a >= b && strcmp(s + a - b, suffix) == 0;
}

// Cut to the buffer, never inside a UTF-8 character.
static void copy_text(char *out, size_t cap, const char *s) {
  size_t n = strlen(s);
  if (n > cap - 1) {
    n = cap - 1;
    while (n > 0 && ((unsigned char)s[n] & 0xc0) == 0x80) n--;
  }
  memcpy(out, s, n);
  out[n] = 0;
}

void face_on_readable(const InEntry *entries, int count) {
  bool received_data = false;
  bool needs_full_draw = false;
  int64_t incoming_bytes = 0;
  for (int i = 0; i < count; i++) {
    const InEntry *e = &entries[i];
    const char *value = e->value;
    incoming_bytes += (int64_t)strlen(KEY_NAMES[e->key]) + (int64_t)strlen(value);
    if (e->key == MSG_DATA) {
      diag_add(DIAG(data_messages), 1);
      if (F->refresh_started_at) {
        int64_t elapsed = max64(0, plat_now_ms() - F->refresh_started_at);
        diag_add(DIAG(refresh_responses), 1);
        diag_add(DIAG(refresh_response_ms), elapsed);
        F->diagnostics.refresh_response_max_ms = max64(F->diagnostics.refresh_response_max_ms, elapsed);
        record_latency(elapsed);
        F->refresh_started_at = 0;
      }
      // A number isn't JSON text the face expects: JSON.parse(String(n)) gives
      // a number, read like an empty array.
      read_data(e->is_number ? "[]" : value, &needs_full_draw, &received_data);
    } else if (e->key == MSG_ERROR) {
      F->refresh_pending = false;
      F->refresh_started_at = 0;
      // error !== value: compare what is kept (cut like the stored copy) and the type.
      char kept[TEXT_MAX];
      copy_text(kept, sizeof(kept), value);
      needs_full_draw = needs_full_draw || !F->state.has_error || F->state.error_is_number != e->is_number ||
                        strcmp(F->state.error, kept) != 0;
      F->state.has_error = true;
      F->state.error_is_number = e->is_number;
      F->state.error_truthy = e->is_number ? (e->number != 0 && !isnan(e->number)) : value[0] != 0;
      strcpy(F->state.error, kept);
    } else if (e->key == MSG_RESULT) {
      // The phone's answer to a watch request, shown for a minute or until
      // the next reading: a long buzz when it was carried out, else a double.
      F->has_result = true;
      copy_text(F->result, sizeof(F->result), value);
      F->result_until = plat_now_ms() + 60000;
      plat_vibe(ends_with(value, ":ok") ? PLAT_VIBE_LONG : PLAT_VIBE_DOUBLE);
      needs_full_draw = true;
    } else if (e->key == MSG_CONFIGURED) {
      bool configured = e->is_number ? (e->number != 0 && !isnan(e->number)) : value[0] != 0;
      needs_full_draw = needs_full_draw || !F->configuration_known || F->state.configured != configured;
      F->configuration_known = true;
      F->state.configured = configured;
    } else if (e->key == MSG_COMMAND && starts_with(value, "findpebble:")) {
      bool ok;
      double seconds = js_parse_number(value + 11, strlen(value + 11), &ok);
      face_find_pebble(isnan(seconds) ? 0 : seconds);
    } else if (e->key == MSG_COMMAND && strcmp(value, "speaker") == 0) {
      if (F->has_speaker) F->speaker_report_pending = true;
    } else if (e->key == MSG_COMMAND && starts_with(value, "auth:v1:") && !F->host_change) {
      // The phone's session key for signed boluses, in memory only.
      const char *sid = value + 8;
      const char *colon = strchr(sid, ':');
      if (colon) {
        size_t sid_len = (size_t)(colon - sid);
        const char *key_hex = colon + 1;
        const char *end = strchr(key_hex, ':');
        size_t hex_len = end ? (size_t)(end - key_hex) : strlen(key_hex);
        char hex[260];
        uint8_t key[128];
        if (hex_len > sizeof(hex) - 1) hex_len = sizeof(hex) - 1;
        memcpy(hex, key_hex, hex_len);
        hex[hex_len] = 0;
        size_t key_len = hex_to_bytes(hex, key, sizeof(key));
        if (sid_len > sizeof(F->bolus_sid) - 1) sid_len = sizeof(F->bolus_sid) - 1;
        memcpy(F->bolus_sid, sid, sid_len);
        F->bolus_sid[sid_len] = 0;
        hmac_key(&F->bolus_key, key, key_len);
        F->bolus_seq = 0;
        F->has_bolus_auth = true;
      }
    } else if (e->key == MSG_COMMAND && strcmp(value, "diagnostics") == 0) {
      face_request_diagnostics();
    } else if (e->key == MSG_COMMAND && strcmp(value, "diagnostics-reset") == 0) {
      reset_diagnostics();
    }
  }
  diag_add(DIAG(incoming_messages), 1);
  diag_add(DIAG(incoming_bytes), incoming_bytes);
  // Process the response first so reconnect flushing cannot resend a request
  // that this message has already satisfied.
  face_set_phone_connected(true);
  if (received_data) face_check_host_alert();
  if (needs_full_draw) face_draw();
}
