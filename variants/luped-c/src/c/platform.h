#pragma once
// Watch services the face uses (the JavaScript's Date, timers, Vibes, Natives,
// watch, Battery and Message). pebble_main.c implements them on the watch;
// tests/c/host.c records them for the goldens.
#include <stdbool.h>
#include <stdint.h>

typedef struct {
  int hour, minute, mday, wday;  // local time; wday 0 = Sunday
} PlatTime;

int64_t plat_now_ms(void);
void plat_local_time(int64_t ms, PlatTime *out);

typedef void (*PlatTimerFn)(void *context);
// setTimeout / setInterval / clearInterval. Ids are never 0.
uint32_t plat_timer_start(uint32_t delay_ms, bool repeat, PlatTimerFn fn, void *context);
void plat_timer_cancel(uint32_t id);

typedef enum { PLAT_VIBE_SHORT, PLAT_VIBE_LONG, PLAT_VIBE_DOUBLE, PLAT_VIBE_CANCEL } PlatVibe;
void plat_vibe(PlatVibe kind);
void plat_vibe_pattern(const uint32_t *durations, int count);
void plat_light(bool on);

// src/c/natives.c's functions.
bool plat_speaker_available(void);
bool plat_quiet_time(void);
void plat_find_pebble_beep(void);
void plat_find_pebble_quiet(void);
void plat_alarm_beep(void);

// Battery percent; false when the sensor fails.
bool plat_battery_percent(int *percent);
// watch.connected.app
bool plat_app_connected(void);

// Message keys, in package.json's messageKeys order (10000 + index).
typedef enum {
  MSG_COMMAND = 0,
  MSG_DATA,
  MSG_ERROR,
  MSG_CONFIGURED,
  MSG_DIAGNOSTICS,
  MSG_RESULT,
  MSG_KEY_COUNT
} MsgKey;

typedef struct {
  MsgKey key;
  const char *value;
} MsgEntry;

// Message.write: false where Alloy's write throws (not writable, outbox busy).
bool plat_msg_write(const MsgEntry *entries, int count);
// message.close() and a new Message: the link's write state starts over.
void plat_msg_reopen(void);
void plat_log(const char *text);
