// The watch side of platform.h and the app's lifecycle: Alloy's global.js,
// pebble/message, Vibes, Battery and src/c/natives.c, in plain C.
#include <pebble.h>

#include "face.h"

void ui_pebble_init(Layer *root);
void ui_pebble_deinit(void);

#define PKJS_READY_KEY 15025

static Window *s_window;

// ---- time ----------------------------------------------------------------------

// time_ms's millisecond part is not in step with its seconds: within one
// second it can read lower than a moment before (seen in the emulator:
// .713 then .132). Keep time from running backwards by less than a second, so
// a reading timestamped "now" is never in the future; larger steps back are
// real clock changes and pass through.
int64_t plat_now_ms(void) {
  static int64_t s_last;
  time_t seconds;
  uint16_t ms;
  time_ms(&seconds, &ms);
  int64_t now = (int64_t)seconds * 1000 + ms;
  if (now < s_last && s_last - now < 1000) return s_last;
  s_last = now;
  return now;
}

void plat_local_time(int64_t ms, PlatTime *out) {
  time_t seconds = (time_t)(ms / 1000);
  struct tm *tm = localtime(&seconds);
  out->hour = tm->tm_hour;
  out->minute = tm->tm_min;
  out->mday = tm->tm_mday;
  out->wday = tm->tm_wday;
}

// ---- timers --------------------------------------------------------------------

#define TIMERS 8

typedef struct {
  uint32_t id;
  AppTimer *timer;
  uint32_t interval;
  PlatTimerFn fn;
  void *context;
} Timer;

static Timer s_timers[TIMERS];
static uint32_t s_next_timer_id = 1;

static void timer_fired(void *data) {
  Timer *t = data;
  uint32_t id = t->id;
  PlatTimerFn fn = t->fn;
  void *context = t->context;
  if (t->interval)
    t->timer = app_timer_register(t->interval, timer_fired, t);
  else {
    t->id = 0;
    t->timer = NULL;
  }
  (void)id;
  fn(context);
}

uint32_t plat_timer_start(uint32_t delay_ms, bool repeat, PlatTimerFn fn, void *context) {
  for (int i = 0; i < TIMERS; i++) {
    Timer *t = &s_timers[i];
    if (t->id) continue;
    t->id = s_next_timer_id++;
    if (!s_next_timer_id) s_next_timer_id = 1;
    t->interval = repeat ? (delay_ms ? delay_ms : 1) : 0;
    t->fn = fn;
    t->context = context;
    t->timer = app_timer_register(repeat ? t->interval : delay_ms, timer_fired, t);
    return t->id;
  }
  APP_LOG(APP_LOG_LEVEL_ERROR, "out of timers");
  return 0;
}

void plat_timer_cancel(uint32_t id) {
  if (!id) return;
  for (int i = 0; i < TIMERS; i++) {
    Timer *t = &s_timers[i];
    if (t->id != id) continue;
    if (t->timer) app_timer_cancel(t->timer);
    t->id = 0;
    t->timer = NULL;
  }
}

// ---- vibes, light, speaker, battery --------------------------------------------

void plat_vibe(PlatVibe kind) {
  switch (kind) {
    case PLAT_VIBE_SHORT: vibes_short_pulse(); break;
    case PLAT_VIBE_LONG: vibes_long_pulse(); break;
    case PLAT_VIBE_DOUBLE: vibes_double_pulse(); break;
    case PLAT_VIBE_CANCEL: vibes_cancel(); break;
  }
}

void plat_vibe_pattern(const uint32_t *durations, int count) {
  static uint32_t segments[40];
  if (count > 40) count = 40;
  memcpy(segments, durations, sizeof(uint32_t) * (size_t)count);
  VibePattern pattern = {.durations = segments, .num_segments = (uint32_t)count};
  vibes_enqueue_custom_pattern(pattern);
}

void plat_light(bool on) { light_enable(on); }

// src/c/natives.c's note tables (Find my Pebble and the glucose alarm).
static const SpeakerNote s_beeps[] = {
    {.midi_note = 96, .waveform = SpeakerWaveformSquare, .duration_ms = 200, .velocity = 127},
    {.midi_note = 0, .duration_ms = 150},
    {.midi_note = 96, .waveform = SpeakerWaveformSquare, .duration_ms = 200, .velocity = 127},
    {.midi_note = 0, .duration_ms = 150},
    {.midi_note = 100, .waveform = SpeakerWaveformSquare, .duration_ms = 400, .velocity = 127},
};
static const SpeakerNote s_probe[] = {
    {.midi_note = 0, .duration_ms = 1},
};
#define ALARM_NOTE(midi) {.midi_note = (midi), .waveform = SpeakerWaveformSquare, .duration_ms = 150, .velocity = 127}
#define ALARM_BURST ALARM_NOTE(91), ALARM_NOTE(96), ALARM_NOTE(91), ALARM_NOTE(96), {.midi_note = 0, .duration_ms = 250}
static const SpeakerNote s_alarm[] = {ALARM_BURST, ALARM_BURST, ALARM_BURST};

bool plat_speaker_available(void) { return speaker_play_notes(s_probe, ARRAY_LENGTH(s_probe), 0); }
bool plat_quiet_time(void) { return quiet_time_is_active(); }
void plat_find_pebble_beep(void) { speaker_play_notes(s_beeps, ARRAY_LENGTH(s_beeps), 100); }
void plat_find_pebble_quiet(void) { speaker_stop(); }
void plat_alarm_beep(void) { speaker_play_notes(s_alarm, ARRAY_LENGTH(s_alarm), 100); }

bool plat_battery_percent(int *percent) {
  *percent = battery_state_service_peek().charge_percent;
  return true;
}

bool plat_app_connected(void) { return connection_service_peek_pebble_app_connection(); }

void plat_log(const char *text) { APP_LOG(APP_LOG_LEVEL_INFO, "%s", text); }

// ---- messaging (Alloy's pebble/message) ----------------------------------------
//
// At start the app sends key 15025 = 1 (kPKJSReadyMessage) and writes nothing
// else until the phone's first message; then, and after every sent or failed
// outbox, the link is writable again and the face hears onWritable.
//
// A face without PebbleKit JS exchanges app messages over the phone app's own
// session (Loop's or Trio's), not the Pebble app's system session
// (PebbleOS comm_session_get_current_app_session; Alloy gates on
// sys_app_pp_get_comm_session, the same session). The SDK reports that session
// as the PebbleKit connection, so writes follow it.

static bool s_ready, s_writable;
static uint32_t s_outbox_size;

static bool app_session_up(void) { return connection_service_peek_pebblekit_connection(); }

// The SDK's MESSAGE_KEY_* are variables, filled in at startup.
static uint32_t MESSAGE_KEYS[MSG_KEY_COUNT];

static void init_message_keys(void) {
  MESSAGE_KEYS[MSG_COMMAND] = MESSAGE_KEY_COMMAND;
  MESSAGE_KEYS[MSG_DATA] = MESSAGE_KEY_DATA;
  MESSAGE_KEYS[MSG_ERROR] = MESSAGE_KEY_ERROR;
  MESSAGE_KEYS[MSG_CONFIGURED] = MESSAGE_KEY_CONFIGURED;
  MESSAGE_KEYS[MSG_DIAGNOSTICS] = MESSAGE_KEY_DIAGNOSTICS;
  MESSAGE_KEYS[MSG_RESULT] = MESSAGE_KEY_RESULT;
}

bool plat_msg_write(const MsgEntry *entries, int count) {
  if (!s_ready || !s_writable) return false;
  // Check the size first: a dictionary write that fails after
  // app_message_outbox_begin leaves the outbox begun, and every later begin
  // fails. (Dictionary header 1 byte, 7 per tuple, the string with its NUL.)
  // The send's limit is the outbox less its header (command, transaction id,
  // UUID): keep a margin, as app_message_outbox_send would refuse it after
  // begin and leave the outbox begun.
  uint32_t size = 1 + 32;
  for (int i = 0; i < count; i++) size += 7 + strlen(entries[i].value) + 1;
  if (size > s_outbox_size) {
    APP_LOG(APP_LOG_LEVEL_WARNING, "Message of %lu bytes exceeds the outbox", (unsigned long)size);
    return false;
  }
  DictionaryIterator *iter;
  if (app_message_outbox_begin(&iter) != APP_MSG_OK) return false;
  for (int i = 0; i < count; i++) dict_write_cstring(iter, MESSAGE_KEYS[entries[i].key], entries[i].value);
  AppMessageResult sent = app_message_outbox_send();
  if (sent != APP_MSG_OK) {
    APP_LOG(APP_LOG_LEVEL_WARNING, "app_message_outbox_send failed: %d", (int)sent);
    s_writable = false;
    return false;
  }
  s_writable = false;
  return true;
}

// Alloy's message.close() and new Message(): after the phone's first message,
// a new Message is writable while the phone's session is up. Here that resets
// the write gate, so a lost outbox_sent/failed callback can't block writes for
// good; the face calls this at most every 30 s, after a failed write. If the
// outbox is really still busy, the next write fails again and waits.
void plat_msg_reopen(void) {
  s_writable = s_ready && app_session_up();
  APP_LOG(APP_LOG_LEVEL_INFO, "Message reopened: writable %d", s_writable);
}

#define INBOX_COPY 2048
static char *s_inbox;
static InEntry s_entries[MSG_KEY_COUNT * 2];
static int s_entry_count;

static void readable(void *data) {
  (void)data;
  int count = s_entry_count;
  s_entry_count = 0;
  if (count) face_on_readable(s_entries, count);
}

static void writable(void *data) {
  (void)data;
  s_writable = true;
  face_on_writable();
}

static void inbox_received(DictionaryIterator *iter, void *context) {
  (void)context;
  if (!s_ready) {
    s_ready = true;
    if (app_session_up()) app_timer_register(1, writable, NULL);
  }
  // A message read late is overwritten by the next one, as in Alloy.
  s_entry_count = 0;
  size_t used = 0;
  for (Tuple *t = dict_read_first(iter); t; t = dict_read_next(iter)) {
    if (t->key == PKJS_READY_KEY) break;  // the proxy's ready message
    int key = -1;
    for (int k = 0; k < MSG_KEY_COUNT; k++)
      if (MESSAGE_KEYS[k] == t->key) key = k;
    if (key < 0 || s_entry_count == (int)ARRAY_LENGTH(s_entries)) continue;
    InEntry *e = &s_entries[s_entry_count];
    char *slot = s_inbox + used;
    size_t room = INBOX_COPY - used;
    e->is_number = false;
    e->number = 0;
    if (t->type == TUPLE_CSTRING) {
      size_t len = 0;
      while (len < t->length && t->value->cstring[len]) len++;
      if (len + 1 > room) continue;
      memcpy(slot, t->value->cstring, len);
      slot[len] = 0;
      used += len + 1;
    } else if (t->type == TUPLE_INT || t->type == TUPLE_UINT) {
      int32_t v;
      if (t->type == TUPLE_INT)
        v = t->length == 1 ? t->value->int8 : t->length == 2 ? t->value->int16 : t->value->int32;
      else
        v = (int32_t)(t->length == 1 ? t->value->uint8 : t->length == 2 ? t->value->uint16 : t->value->uint32);
      if (room < 16) continue;
      snprintf(slot, 16, "%ld", (long)v);
      used += strlen(slot) + 1;
      e->is_number = true;
      e->number = v;
    } else {
      continue;
    }
    e->key = (MsgKey)key;
    e->value = slot;
    s_entry_count++;
  }
  if (s_entry_count) app_timer_register(1, readable, NULL);
}

static void outbox_done(DictionaryIterator *iter, void *context) {
  (void)iter;
  (void)context;
  if (!s_ready) return;
  s_writable = true;
  face_on_writable();
}

static void outbox_failed(DictionaryIterator *iter, AppMessageResult reason, void *context) {
  (void)reason;
  outbox_done(iter, context);
}

static void start_messaging(void) {
  init_message_keys();
  s_inbox = malloc(INBOX_COPY);
  app_message_register_inbox_received(inbox_received);
  app_message_register_outbox_sent(outbox_done);
  app_message_register_outbox_failed(outbox_failed);
  s_outbox_size = app_message_outbox_size_maximum();
  app_message_open(app_message_inbox_size_maximum(), s_outbox_size);
  DictionaryIterator *iter;
  if (app_message_outbox_begin(&iter) == APP_MSG_OK) {
    dict_write_int8(iter, PKJS_READY_KEY, 1);
    app_message_outbox_send();
  }
}

// ---- events (global.js) ----------------------------------------------------------

// The Pebble app's session (watch.connected.app, the face's connection state).
// Alloy's comm-session event suspends the link when a session closes, and its
// "connected" event follows either session.
// Writability stays with the phone app's session; the Pebble app's coming
// back re-checks it (Alloy's updateActive on the system session's open).
static void pebble_app_connection(bool connected) {
  if (connected)
    s_writable = s_ready && app_session_up();
  else
    face_on_suspend();
  face_on_connected();
}

// The phone app's own session, which carries the messages. Opening it makes
// the link writable once the phone has said hello (Alloy's updateActive), and
// what is pending goes out; closing it suspends the link, so requests stay
// pending instead of being lost in a failed send.
static void phone_app_session(bool connected) {
  if (connected) {
    s_writable = s_ready;
    if (s_writable) face_on_writable();
  } else {
    s_writable = false;
    face_on_suspend();
  }
  face_on_connected();
}

static void minute_tick(struct tm *tick_time, TimeUnits changed) {
  (void)tick_time;
  (void)changed;
  face_on_minute(plat_now_ms());
}

static void will_focus(bool in_focus) { face_on_will_focus(in_focus); }

static void unobstructed_change(AnimationProgress progress, void *context) {
  (void)progress;
  (void)context;
  face_on_resize();
}

static void window_load(Window *window) {
  Layer *root = window_get_root_layer(window);
  ui_pebble_init(root);
}

static void window_unload(Window *window) {
  (void)window;
  ui_pebble_deinit();
}

static void init(void) {
  s_window = window_create();
  // No background fill: what no transaction repaints keeps its pixels.
  window_set_background_color(s_window, GColorClear);
  window_set_window_handlers(s_window, (WindowHandlers){.load = window_load, .unload = window_unload});
  window_stack_push(s_window, false);
  face_init();
  start_messaging();
  face_start();
  connection_service_subscribe((ConnectionHandlers){.pebble_app_connection_handler = pebble_app_connection,
                                                    .pebblekit_connection_handler = phone_app_session});
  tick_timer_service_subscribe(MINUTE_UNIT, minute_tick);
  app_focus_service_subscribe_handlers((AppFocusHandlers){.will_focus = will_focus});
  unobstructed_area_service_subscribe((UnobstructedAreaHandlers){.change = unobstructed_change}, NULL);
}

static void deinit(void) {
  tick_timer_service_unsubscribe();
  connection_service_unsubscribe();
  app_focus_service_unsubscribe();
  unobstructed_area_service_unsubscribe();
  window_destroy(s_window);
}

int main(void) {
  init();
  app_event_loop();
  deinit();
}
