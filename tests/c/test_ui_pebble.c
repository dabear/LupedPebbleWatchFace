// ui_pebble.c's display-list and clip-layer logic, on the host against
// tests/c/pebble_stub/pebble.h: transactions draw in screen coordinates inside
// their clip, in order, once; system redraws draw nothing; empty or off-screen
// transactions never stall the pool; overflowing it fails the frame (the face
// retries) and recovers once the queued frames are on screen.
#include <assert.h>
#include <pebble.h>

#include "ui.h"

void ui_pebble_init(Layer *root);
void ui_pebble_deinit(void);

#define EXPECT_LOG(expected)                                                         \
  do {                                                                               \
    if (strcmp(stub_log, expected) != 0) {                                              \
      fprintf(stderr, "line %d:\n  got      %s\n  expected %s\n", __LINE__, stub_log, expected); \
      exit(1);                                                                       \
    }                                                                                \
  } while (0)

int main(void) {
  ui_pebble_init(stub_root(200, 228));

  // A whole frame: screen coordinates, text box at y - cap offset + 1.
  ui_begin_full();
  ui_fill_rect(0xeaf7ed, 0, 0, 200, 228);
  ui_draw_text("12:00", UI_FONT_BITHAM_BLACK_30, 0xffffff, 10.9, 50.5);
  ui_end();
  assert(!ui_failed());
  stub_render_pass();
  EXPECT_LOG("rect 0 0 200 228 clip 0 0 200 228;text 10 47 10000 127 clip 0 0 200 228;");

  // A system redraw with nothing new draws nothing (the framebuffer keeps it).
  stub_render_pass();
  EXPECT_LOG("");

  // A partial transaction draws at its screen place, clipped to its rectangle.
  ui_begin(155, 4, 45, 24);
  ui_fill_rect(0xeaf7ed, 155, 4, 45, 24);
  ui_draw_circle(0x00aa00, 164, 16, 6, 0, 360);
  ui_end();
  stub_render_pass();
  EXPECT_LOG("rect 155 4 45 24 clip 155 4 45 24;radial 158 10 12 12 clip 155 4 45 24;");

  // Two transactions before a pass: both, in order.
  ui_begin(0, 198, 58, 30);
  ui_fill_rect(0x051a24, 0, 198, 58, 30);
  ui_end();
  ui_begin(57, 198, 86, 30);
  ui_draw_line(60, 200, 70, 210, 0xffffff, 2);
  ui_end();
  stub_render_pass();
  EXPECT_LOG("rect 0 198 58 30 clip 0 198 58 30;line 60 200 70 210 clip 57 198 86 30;");

  // Off-screen parts are clipped away; empty and off-screen transactions are
  // dropped instead of staying pending (which would block every later frame).
  for (int cycle = 0; cycle < 20; cycle++) {
    ui_begin(10, 10, 0, 5);
    ui_fill_rect(0, 10, 10, 0, 5);
    ui_end();
    ui_begin(-50, -50, 20, 20);
    ui_fill_rect(0, -50, -50, 20, 20);
    ui_end();
    ui_begin(190, 220, 30, 30);
    ui_fill_rect(0, 190, 220, 30, 30);
    ui_end();
    assert(!ui_failed());
    stub_render_pass();
    EXPECT_LOG("rect 190 220 30 30 clip 190 220 10 8;");
  }

  // More transactions than layers before a pass (the window covered by a
  // pop-up doesn't render): the queued ones are dropped, the extra frame
  // fails, ui_take_lost() tells the face to repaint everything, and that
  // full frame then fits and draws.
  assert(!ui_take_lost());
  for (int i = 0; i < 8; i++) {
    ui_begin(i * 10, 0, 10, 10);
    ui_fill_rect(0, i * 10, 0, 10, 10);
    ui_end();
    assert(!ui_failed());
  }
  ui_begin(100, 0, 10, 10);
  ui_fill_rect(0, 100, 0, 10, 10);
  ui_end();
  assert(ui_failed());
  assert(ui_take_lost());
  assert(!ui_take_lost());
  stub_render_pass();
  EXPECT_LOG("");
  ui_begin_full();
  ui_fill_rect(0, 0, 0, 1, 1);
  ui_end();
  assert(!ui_failed());
  stub_render_pass();
  EXPECT_LOG("rect 0 0 1 1 clip 0 0 200 228;");

  // A full frame supersedes queued frames not yet drawn (a resize burst):
  // many full frames before one pass never overflow, and only the last draws.
  for (int i = 0; i < 20; i++) {
    ui_begin(0, 198, 10, 10);
    ui_fill_rect(0, 0, 198, 10, 10);
    ui_end();
    ui_begin_full();
    ui_fill_rect(0, i, 0, 1, 1);
    ui_end();
    assert(!ui_failed());
  }
  stub_render_pass();
  EXPECT_LOG("rect 19 0 1 1 clip 0 0 200 228;");

  // Too many commands for one frame: it fails and leaves nothing half-drawn.
  int before = stub_log_count;
  ui_begin_full();
  for (int i = 0; i < 400; i++) ui_fill_rect(0, i % 200, 0, 1, 1);
  ui_end();
  assert(ui_failed());
  assert(stub_log_count == before + 1);
  stub_render_pass();
  EXPECT_LOG("");
  ui_begin(0, 0, 5, 5);
  ui_fill_rect(0, 0, 0, 5, 5);
  ui_end();
  assert(!ui_failed());
  stub_render_pass();
  EXPECT_LOG("rect 0 0 5 5 clip 0 0 5 5;");

  // A failed frame gives back its text bytes too: with a frame still queued,
  // a failed text-heavy frame must not leave the next one without room.
  {
    char line[1001];
    memset(line, 'x', 1000);
    line[1000] = 0;
    ui_begin(0, 0, 5, 5);
    ui_fill_rect(0, 0, 0, 5, 5);
    ui_end();
    ui_begin(0, 10, 5, 5);
    ui_draw_text(line, UI_FONT_GOTHIC_REGULAR_14, 0, 0, 10);
    for (int i = 0; i < 400; i++) ui_fill_rect(0, 0, 10, 1, 1);
    ui_end();
    assert(ui_failed());
    ui_begin(0, 20, 5, 5);
    ui_draw_text(line, UI_FONT_GOTHIC_REGULAR_14, 0, 0, 20);
    ui_end();
    assert(!ui_failed());
    stub_render_pass();
  }

  ui_pebble_deinit();
  puts("ui_pebble: display list and clip layers OK");
  return 0;
}
