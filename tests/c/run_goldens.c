// Replays the Luped scenarios of scripts/test-luped-render.cjs and
// scripts/test-luped-protocol.cjs against the C port and prints
// {"render": [...], "protocol": [...]} in the goldens' format;
// scripts/test-luped-c.cjs compares it with scripts/goldens/.
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "face.h"
#include "host.h"
#include "jsnum.h"

#define NOW 1700000000000LL

static JsonBuf out;
static int render_count, protocol_count;

// ---- render scenarios ----------------------------------------------------------

typedef struct {
  bool round;
} Screen;

// configuredFace(): a configured, connected face with a full set of data.
static void configured_face(bool round) {
  host_init(round, NOW);
  face_init();
  Face *f = &g_face;
  f->configuration_known = true;
  f->is_connected = true;
  f->stale = false;
  f->has_result = false;
  f->find_until = 0;
  f->host_change = false;
  val_number(&f->new_protocol, 0);
  FaceState *s = &f->state;
  val_number(&s->glucose, 142);
  val_number(&s->delta, -3);
  s->direction = DIR_SINGLE_DOWN;
  static const double readings[] = {150, 148, 147, 146, 145, 144, 143, 143, 142, 142, 142, 142};
  memcpy(s->readings, readings, sizeof(readings));
  s->reading_count = 12;
  s->mmol = false;
  val_number(&s->updated, 1700000000000.0);
  s->configured = true;
  s->full_screen = false;
  val_number(&s->host_alert_state, 0);
  s->has_error = false;
  s->battery = 85;
  val_number(&s->iob, 1.25);
  val_number(&s->cob, 12);
  val_number(&s->last_loop, 1699999700000.0);
  val_number(&s->closed_loop, 1);
  val_null(&s->status_line);
}

static void emit_render(const char *name) {
  if (render_count++) jb_raw(&out, ",");
  jb_raw(&out, "{\"name\":");
  jb_str(&out, name);
  jb_raw(&out, ",\"screen\":");
  jb_str(&out, g_host.round ? "gabbro" : "emery");
  jb_raw(&out, ",\"log\":[");
  jb_raw(&out, g_host.log.data ? g_host.log.data : "");
  jb_raw(&out, "]}");
}

static void record_draw_now(const char *name) {
  host_reset_records();
  face_draw_now();
  emit_render(name);
}

static void set_mmol(void) {
  FaceState *s = &g_face.state;
  val_number(&s->glucose, 7.8);
  val_number(&s->delta, 0.2);
  s->mmol = true;
  static const double readings[] = {6.8, 6.9, 7.1, 7.3, 7.4, 7.6, 7.7, 7.8};
  memcpy(s->readings, readings, sizeof(readings));
  s->reading_count = 8;
}

static void render_scenarios(void) {
  static const char *const directions[] = {"DoubleDown", "SingleDown", "FortyFiveDown", "Flat",
                                           "FortyFiveUp", "SingleUp", "DoubleUp"};
  char name[96];
  for (int screen = 0; screen < 2; screen++) {
    for (int full = 0; full < 2; full++) {
      for (int mmol = 0; mmol < 2; mmol++) {
        configured_face(screen == 1);
        if (mmol) set_mmol();
        g_face.state.full_screen = full;
        snprintf(name, sizeof(name), "luped-%s-%s-%s", screen ? "gabbro" : "emery", full ? "full" : "graph",
                 mmol ? "mmol" : "mgdl");
        record_draw_now(name);
      }
    }
  }
  for (int d = 0; d < 7; d++) {
    for (int screen = 0; screen < 2; screen++) {
      configured_face(screen == 1);
      g_face.state.direction = (Direction)d;
      snprintf(name, sizeof(name), "arrow-%s-%s", directions[d], screen ? "gabbro" : "emery");
      record_draw_now(name);
    }
  }
  static const int alerts[] = {0, 1, 2, 3, 4, -2, -3};
  for (int i = 0; i < 7; i++) {
    configured_face(false);
    val_number(&g_face.state.host_alert_state, alerts[i]);
    snprintf(name, sizeof(name), "alert-%d", alerts[i]);
    record_draw_now(name);
  }
  configured_face(false);
  g_face.stale = true;
  record_draw_now("stale");

  configured_face(false);
  val_null(&g_face.state.glucose);
  val_null(&g_face.state.delta);
  g_face.state.has_error = true;
  g_face.state.error_truthy = true;
  strcpy(g_face.state.error, "Bad response");
  record_draw_now("error");

  configured_face(false);
  val_null(&g_face.state.glucose);
  val_null(&g_face.state.delta);
  g_face.state.reading_count = 0;
  record_draw_now("no-data");

  configured_face(false);
  val_null(&g_face.state.glucose);
  val_null(&g_face.state.delta);
  g_face.state.reading_count = 0;
  g_face.state.has_error = true;
  g_face.state.error_truthy = false;
  g_face.state.error[0] = 0;
  record_draw_now("error-empty");

  configured_face(false);
  val_string(&g_face.state.status_line, "ISF\t3.0");
  record_draw_now("statusline-tab");

  configured_face(false);
  val_null(&g_face.state.iob);
  val_null(&g_face.state.cob);
  val_null(&g_face.state.last_loop);
  val_null(&g_face.state.closed_loop);
  val_null(&g_face.state.status_line);
  record_draw_now("loop-status-none");

  configured_face(false);
  g_face.find_until = 1700000060000.0;
  record_draw_now("find-my-pebble");

  configured_face(false);
  g_face.configuration_known = false;
  record_draw_now("connecting");

  configured_face(false);
  g_face.state.configured = false;
  record_draw_now("setup");

  configured_face(false);
  val_number(&g_face.new_protocol, 2);
  record_draw_now("warning-protocol");

  configured_face(false);
  g_face.host_change = true;
  val_string(&g_face.host_change_from, "Loop");
  val_string(&g_face.host_change_to, "Trio");
  record_draw_now("warning-app-changed");

  configured_face(false);
  g_face.is_connected = false;
  record_draw_now("disconnected");

  configured_face(false);
  g_face.has_result = true;
  strcpy(g_face.result, "signedbolus:ok");
  g_face.result_until = 1700000060000LL;
  record_draw_now("result-ok");

  configured_face(false);
  g_face.has_result = true;
  strcpy(g_face.result, "carbs:refused:too soon");
  g_face.result_until = 1700000060000LL;
  record_draw_now("result-refused");

  configured_face(false);
  face_draw_now();
  host_reset_records();
  face_draw_minute_now(true, 1700000060000LL);
  emit_render("minute-redraw-emery");

  configured_face(true);
  face_draw_now();
  host_reset_records();
  face_draw_minute_now(true, 1700000060000LL);
  emit_render("minute-redraw-gabbro-graph");

  configured_face(true);
  g_face.state.full_screen = true;
  face_draw_now();
  host_reset_records();
  face_draw_minute_now(true, 1700000060000LL);
  emit_render("minute-redraw-gabbro-full");
}

// ---- protocol scenarios ----------------------------------------------------------

static void started_face(void) {
  host_init(false, NOW);
  face_init();
  face_start();
  host_advance(0);
  host_reset_records();
}

static void receive(const InEntry *entries, int count) { face_on_readable(entries, count); }

static void receive1(MsgKey key, const char *value) {
  InEntry e = {key, value, false, 0};
  receive(&e, 1);
}

static void receive_number(MsgKey key, double number) {
  char text[32];
  js_number_to_string(number, text, sizeof(text));
  InEntry e = {key, text, true, number};
  receive(&e, 1);
}

// DATA(overrides): [version, glucose, delta, trend, history, mmol, updated,
// fullScreen, alert level, alert event, iob, cob, lastLoop, closedLoop,
// statusLine, host]; each override is "index=json".
static char data_buffer[4096];
static const char *DATA(const char *const *overrides, int count) {
  char fields[16][512] = {"1", "142", "-3", "3", "[]", "0", "1700000000000", "0", "0", "1",
                          "null", "null", "null", "null", "null", "\"Loop\""};
  for (int i = 0; i < count; i++) {
    int index = atoi(overrides[i]);
    const char *value = strchr(overrides[i], '=') + 1;
    snprintf(fields[index], sizeof(fields[index]), "%s", value);
  }
  size_t n = 0;
  data_buffer[n++] = '[';
  for (int i = 0; i < 16; i++) n += (size_t)snprintf(data_buffer + n, sizeof(data_buffer) - n, "%s%s", i ? "," : "", fields[i]);
  snprintf(data_buffer + n, sizeof(data_buffer) - n, "]");
  return data_buffer;
}

#define DATA_N(...) DATA((const char *const[]){__VA_ARGS__}, sizeof((const char *const[]){__VA_ARGS__}) / sizeof(const char *))
#define DATA0() DATA(NULL, 0)

static void json_val(JsonBuf *b, const Val *v) {
  char text[256];
  if (val_json(v, text, sizeof(text)) < 0)
    jb_raw(b, "null");
  else
    jb_raw(b, text);
}

static void jb_bool(JsonBuf *b, bool v) { jb_raw(b, v ? "true" : "false"); }

static void snapshot(const char *name) {
  Face *f = &g_face;
  FaceState *s = &f->state;
  static const char *const directions[] = {"DoubleDown", "SingleDown", "FortyFiveDown", "Flat",
                                           "FortyFiveUp", "SingleUp", "DoubleUp", "NONE"};
  if (protocol_count++) jb_raw(&out, ",");
  jb_raw(&out, "{\"name\":");
  jb_str(&out, name);
  jb_raw(&out, ",\"variant\":\"luped\",\"result\":{\"state\":{\"glucose\":");
  json_val(&out, &s->glucose);
  jb_raw(&out, ",\"delta\":");
  json_val(&out, &s->delta);
  jb_raw(&out, ",\"direction\":");
  jb_str(&out, directions[s->direction]);
  jb_raw(&out, ",\"units\":");
  jb_str(&out, s->mmol ? "mmol/L" : "mg/dL");
  jb_raw(&out, ",\"updated\":");
  json_val(&out, &s->updated);
  jb_raw(&out, ",\"configured\":");
  jb_bool(&out, s->configured);
  jb_raw(&out, ",\"fullScreen\":");
  jb_bool(&out, s->full_screen);
  jb_raw(&out, ",\"hostAlertState\":");
  json_val(&out, &s->host_alert_state);
  jb_raw(&out, ",\"error\":");
  if (s->has_error)
    jb_str(&out, s->error);
  else
    jb_raw(&out, "null");
  jb_raw(&out, ",\"battery\":");
  jb_num(&out, s->battery);
  jb_raw(&out, ",\"iob\":");
  json_val(&out, &s->iob);
  jb_raw(&out, ",\"cob\":");
  json_val(&out, &s->cob);
  jb_raw(&out, ",\"lastLoop\":");
  json_val(&out, &s->last_loop);
  jb_raw(&out, ",\"closedLoop\":");
  json_val(&out, &s->closed_loop);
  jb_raw(&out, ",\"statusLine\":");
  json_val(&out, &s->status_line);
  jb_raw(&out, ",\"readings\":[");
  for (int i = 0; i < s->reading_count; i++) {
    if (i) jb_raw(&out, ",");
    jb_num(&out, s->readings[i]);
  }
  jb_raw(&out, "]},\"face\":{\"configurationKnown\":");
  jb_bool(&out, f->configuration_known);
  jb_raw(&out, ",\"stale\":");
  jb_bool(&out, f->stale);
  jb_raw(&out, ",\"host\":");
  json_val(&out, &f->host);
  jb_raw(&out, ",\"hostChange\":");
  if (f->host_change) {
    jb_raw(&out, "[");
    json_val(&out, &f->host_change_from);
    jb_raw(&out, ",");
    json_val(&out, &f->host_change_to);
    jb_raw(&out, "]");
  } else
    jb_raw(&out, "null");
  jb_raw(&out, ",\"newProtocol\":");
  json_val(&out, &f->new_protocol);
  jb_raw(&out, ",\"result\":");
  if (f->has_result)
    jb_str(&out, f->result);
  else
    jb_raw(&out, "null");
  jb_raw(&out, ",\"isConnected\":");
  jb_bool(&out, f->is_connected);
  jb_raw(&out, ",\"speakerReportPending\":");
  jb_bool(&out, f->speaker_report_pending);
  jb_raw(&out, ",\"refreshPending\":");
  jb_bool(&out, f->refresh_pending);
  jb_raw(&out, ",\"view\":null,\"menuIndex\":null},\"bolusAuth\":");
  if (f->has_bolus_auth) {
    jb_raw(&out, "{\"sid\":");
    jb_str(&out, f->bolus_sid);
    jb_raw(&out, ",\"seq\":");
    jb_num(&out, (double)f->bolus_seq);
    jb_raw(&out, "}");
  } else
    jb_raw(&out, "null");
  jb_raw(&out, ",\"vibes\":[");
  jb_raw(&out, g_host.vibes.data ? g_host.vibes.data : "");
  jb_raw(&out, "],\"nativeCalls\":[");
  jb_raw(&out, g_host.native_calls.data ? g_host.native_calls.data : "");
  jb_raw(&out, "],\"exits\":[],\"writes\":[");
  jb_raw(&out, g_host.writes.data ? g_host.writes.data : "");
  jb_raw(&out, "],\"writeCount\":");
  jb_num(&out, g_host.write_count);
  jb_raw(&out, "}}");
}

static void protocol_scenarios(void) {
  char name[64];
  started_face();
  receive1(MSG_DATA, DATA_N("4=[150,148,147,146,145,144]", "10=1.25", "11=12", "12=1699999700000", "13=1",
                            "14=\"ISF\\t3.0\""));
  snapshot("data-full");

  started_face();
  receive1(MSG_DATA, "[1,142,-3,3,[],0,1700000000000,0,0,1]");
  snapshot("data-short");

  started_face();
  receive1(MSG_DATA, "[1,142,-3,3,[],0,1700000000000,0,0,1,null,null,null,null,null,\"Loop\",1,\"future\"]");
  snapshot("data-extra-fields");

  started_face();
  receive1(MSG_DATA, DATA_N("1=7.8", "2=0.2", "5=1"));
  snapshot("data-mmol");

  started_face();
  receive1(MSG_DATA, DATA_N("10=null", "11=null", "12=null", "13=null", "14=null"));
  snapshot("data-null-iob-cob");

  started_face();
  receive1(MSG_DATA, DATA_N("1=\"142\"", "2=\"-3\""));
  snapshot("data-string-numbers");

  started_face();
  receive1(MSG_DATA, DATA_N("1=142.4", "2=-3.25"));
  snapshot("data-float-glucose");

  started_face();
  receive1(MSG_DATA, "[1,142,-3,3,[],0,1700000000000,0,0,1]");
  snapshot("data-missing-host");

  started_face();
  receive1(MSG_DATA, DATA_N("15=null"));
  snapshot("data-null-host");

  for (int i = 0; i <= 7; i++) {
    started_face();
    char override[16];
    snprintf(override, sizeof(override), "3=%d", i);
    receive1(MSG_DATA, DATA_N(override));
    snprintf(name, sizeof(name), "direction-%d", i);
    snapshot(name);
  }

  started_face();
  receive1(MSG_DATA, DATA_N("3=[4]"));
  snapshot("direction-array");

  started_face();
  {
    char override[600] = "4=[";
    for (int i = 0; i < 64; i++) snprintf(override + strlen(override), sizeof(override) - strlen(override), "%s%d", i ? "," : "", 100 + i);
    strcat(override, "]");
    const char *const overrides[] = {override};
    receive1(MSG_DATA, DATA(overrides, 1));
  }
  snapshot("data-64-readings");

  started_face();
  receive1(MSG_ERROR, "");
  snapshot("error-empty");

  started_face();
  receive1(MSG_DATA, "[]");
  snapshot("data-empty-array");
  started_face();
  receive1(MSG_DATA, "null");
  snapshot("data-null");
  started_face();
  receive1(MSG_DATA, "{not json");
  snapshot("data-malformed");
  started_face();
  receive1(MSG_DATA, "[1, 142, -3");
  snapshot("data-truncated");

  started_face();
  receive1(MSG_DATA, DATA_N("0=2"));
  snapshot("version-2");

  started_face();
  receive1(MSG_DATA, DATA_N("0=2"));
  receive1(MSG_DATA, DATA_N("0=1"));
  snapshot("version-2-then-1");

  started_face();
  receive1(MSG_DATA, DATA_N("15=\"Loop\""));
  receive1(MSG_DATA, DATA_N("1=90", "15=\"Trio\""));
  snapshot("host-change");

  started_face();
  receive1(MSG_DATA, DATA_N("15=\"Loop\""));
  receive1(MSG_DATA, DATA_N("15=\"Trio\""));
  receive1(MSG_DATA, DATA_N("1=100", "15=\"Loop\""));
  snapshot("host-change-then-first-host-again");

  started_face();
  receive1(MSG_DATA, DATA_N("15=null"));
  receive1(MSG_DATA, DATA_N("15=\"Loop\""));
  snapshot("host-unnamed-then-named");

  started_face();
  receive1(MSG_DATA, DATA_N("8=3", "9=10"));
  snapshot("alert-first-no-buzz");

  started_face();
  receive1(MSG_DATA, DATA_N("8=3", "9=10"));
  receive1(MSG_DATA, DATA_N("8=3", "9=11"));
  snapshot("alert-changed-active");

  started_face();
  receive1(MSG_DATA, DATA_N("8=0", "9=10"));
  receive1(MSG_DATA, DATA_N("8=0", "9=11"));
  snapshot("alert-changed-silent");

  started_face();
  receive1(MSG_DATA, DATA_N("8=1", "9=10"));
  receive1(MSG_DATA, DATA_N("8=1", "9=-12"));
  snapshot("alert-negative-event");

  started_face();
  receive1(MSG_DATA, DATA_N("8=3", "9=10"));
  receive1(MSG_DATA, DATA_N("8=3", "9=10"));
  snapshot("alert-unchanged-event");

  started_face();
  receive1(MSG_DATA, DATA_N("6=1699999040000"));
  snapshot("stale-transition");

  started_face();
  receive1(MSG_DATA, DATA_N("6=1699999040000"));
  receive1(MSG_DATA, DATA_N("6=1700000000000"));
  snapshot("stale-then-fresh");

  started_face();
  receive_number(MSG_CONFIGURED, 0);
  snapshot("configured-0");

  started_face();
  receive1(MSG_ERROR, "Sensor failed");
  snapshot("error-key");

  started_face();
  receive1(MSG_RESULT, "signedbolus:ok");
  snapshot("result-ok");

  started_face();
  receive1(MSG_RESULT, "carbs:refused:too soon");
  snapshot("result-refused");

  started_face();
  receive1(MSG_COMMAND, "findpebble:60");
  snapshot("command-findpebble");

  started_face();
  receive1(MSG_COMMAND, "auth:v1:0123456789abcdef:0000000000000000000000000000000000000000000000000000000000000000");
  snapshot("command-auth");

  started_face();
  receive1(MSG_COMMAND, "speaker");
  snapshot("command-speaker");

  started_face();
  receive1(MSG_COMMAND, "diagnostics");
  snapshot("command-diagnostics");

  started_face();
  receive1(MSG_COMMAND, "something-else");
  snapshot("unknown-command-ignored");

  started_face();
  receive1(MSG_COMMAND, "diagnostics");
  g_face.has_bolus_command = true;
  strcpy(g_face.bolus_command, "mute:30@1700000000");
  g_face.speaker_report_pending = true;
  face_flush_outbound();
  snapshot("outbound-precedence");

  started_face();
  g_host.fail_next_writes = 1;
  face_request_data_refresh();
  snapshot("write-failure-keeps-pending");

  started_face();
  g_host.fail_next_writes = 1;
  face_request_data_refresh();
  face_on_writable();
  snapshot("write-failure-then-writable-retries");

  started_face();
  receive1(MSG_DATA, DATA0());
  g_host.fail_next_writes = 1;
  face_request_data_refresh();
  snapshot("write-failure-reopens-message");

  started_face();
  receive1(MSG_DATA, DATA0());
  face_on_suspend();
  face_on_writable();
  snapshot("suspend-then-writable");

  started_face();
  face_on_connected();
  snapshot("connected-event");

  started_face();
  {
    InEntry entries[3];
    char d1[1024], d2[1024];
    strcpy(d1, DATA0());
    strcpy(d2, DATA_N("0=2"));
    entries[0] = (InEntry){MSG_CONFIGURED, "1", true, 1};
    entries[1] = (InEntry){MSG_DATA, d1, false, 0};
    entries[2] = (InEntry){MSG_DATA, d2, false, 0};
    receive(entries, 3);
  }
  host_reset_records();
  face_on_minute(NOW + 60000);
  snapshot("minute-during-warning");

  started_face();
  {
    InEntry entries[2];
    char d1[1024];
    strcpy(d1, DATA0());
    entries[0] = (InEntry){MSG_CONFIGURED, "1", true, 1};
    entries[1] = (InEntry){MSG_DATA, d1, false, 0};
    receive(entries, 2);
  }
  host_reset_records();
  face_on_minute(NOW + 60000);
  snapshot("minute-normal");
}

int main(void) {
  // The goldens were recorded in this zone (scripts/luped-harness.cjs pins it).
  setenv("TZ", "Europe/Oslo", 1);
  tzset();
  jb_raw(&out, "{\"render\":[");
  render_scenarios();
  jb_raw(&out, "],\"protocol\":[");
  protocol_scenarios();
  jb_raw(&out, "]}\n");
  fputs(out.data, stdout);
  return 0;
}
