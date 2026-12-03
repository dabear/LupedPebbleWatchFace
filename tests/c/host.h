#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "platform.h"
#include "ui.h"

typedef struct {
  char *data;
  size_t len, cap;
} JsonBuf;

void jb_reset(JsonBuf *b);
void jb_raw(JsonBuf *b, const char *s);
void jb_num(JsonBuf *b, double v);
void jb_str(JsonBuf *b, const char *s);

#define HOST_TIMERS 32

typedef struct {
  uint32_t id;
  int64_t time;
  uint32_t interval;
  PlatTimerFn fn;
  void *context;
} HostTimer;

typedef struct {
  int width, height;
  bool round;
  int64_t now;
  HostTimer timers[HOST_TIMERS];
  uint32_t next_timer_id;
  bool speaker, quiet_time, connected;
  int battery;  // -1: the sensor throws
  int fail_next_writes;
  int fail_end_at;  // ui_end call (1-based) whose transaction fails; 0 never
  int end_count;
  bool failed;
  bool lost;        // ui_take_lost()'s answer after the injected failure
  bool fail_loses;  // the injected failure also drops queued frames
  int write_count, reopens;
  JsonBuf log, vibes, native_calls, writes;
  int log_count, vibe_count, native_count, writes_n;
} Host;

extern Host g_host;

void host_init(bool round, int64_t now);
void host_reset_records(void);
void host_advance(int64_t ms);
