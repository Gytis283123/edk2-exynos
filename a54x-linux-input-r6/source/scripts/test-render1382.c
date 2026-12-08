/* Verify the optimized renderer against the unchanged full-render reference. */
#define HOST
#define main fbterm_integration_main
#include "../edk2-exynos/tools/linux-init/fbterm.c"
#undef main
#include <assert.h>
#include <string.h>
#include <sys/socket.h>

static u32 *reference;

static void check_frame(int cursor)
{
  u32 *output = FB;
  long x, y;
  FB = reference;
  desktop_paint(); terminal_paint(cursor); keyboard_paint(); diagnostics_paint();
  FB = output;
  for (y = 0; y < FH; y++) {
    assert(!memcmp(FB + y * FSTRIDE, reference + y * FSTRIDE, (size_t)FW * 4));
    for (x = FW; x < FSTRIDE; x++) assert(FB[y * FSTRIDE + x] == 0x12345678u);
  }
}

int main(int argc, char **argv)
{
  u64 full, character, cursor_bytes;
  long i, original_master;
  int sockets[2];
  char burst[100000];
  FILE *report;
  assert(argc == 2);
  FW = 1080; FSTRIDE = 1088; FH = 2340; FMT = 1;
  FB = calloc((size_t)FSTRIDE * FH, 4);
  reference = calloc((size_t)FSTRIDE * FH, 4);
  assert(FB && reference);
  for (i = 0; i < FSTRIDE * FH; i++) FB[i] = 0x12345678u;
  desktop_layout();
  touch_min_x = touch_min_y = 0; touch_max_x = touch_max_y = 4095;
  touch_use_mt_x = touch_use_mt_y = 1;
  ui_paint(1); full = ui_frame_bytes;
  assert(ui_canvas && ui_presented && full == (u64)FW * FH * 4);
  check_frame(1);
  ui_paint(1); assert(ui_frame_bytes == 0);
  term_feed("A", 1); ui_paint(1); character = ui_frame_bytes;
  assert(character > 0 && character < full / 100);
  check_frame(1);
  ui_paint(0); cursor_bytes = ui_frame_bytes;
  assert(cursor_bytes == (u64)5 * scale * scale * 4);
  check_frame(0);
  for (i = 0; i < 120; i++) term_feed("line for scrolling\n", 19);
  ui_paint(1); check_frame(1);
  terminal_move(wx + 10, wy + 8); ui_paint(1); check_frame(1);
  shift_keys = 1; ui_paint(1); check_frame(1);
  fake_pointer(200, 1200, 1); ui_paint(1); check_frame(1);
  fake_pointer(350, 1300, 1); ui_paint(1); check_frame(1);
  fake_pointer(350, 1300, 0); ui_paint(1); check_frame(1);
  ui_paint(1); assert(ui_frame_bytes == 0);
  assert(socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, sockets) == 0);
  memset(burst, 'x', sizeof burst);
  assert(write(sockets[1], burst, sizeof burst) == sizeof burst);
  original_master = master; master = sockets[0];
  assert(terminal_drain() == 65536);
  assert(terminal_drain() == sizeof burst - 65536);
  assert(terminal_drain() <= 0);
  master = original_master; close(sockets[0]); close(sockets[1]);
  ui_paint(1); check_frame(1);
  report = fopen(argv[1], "w"); assert(report);
  fprintf(report, "{\"passed\":true,\"screen_bytes\":%lu,\"unchanged_frame_bytes\":0,"
          "\"one_character_frame_bytes\":%lu,\"cursor_frame_bytes\":%lu,"
          "\"full_reference_matches\":true,\"stride_padding_preserved\":true,"
          "\"pty_burst_bytes\":100000,\"pty_per_iteration_limit\":65536,"
          "\"phone_fps_measured\":false}\n", full, character, cursor_bytes);
  fclose(report);
  ui_buffers_release(); free(FB); free(reference);
  puts("PASS unchanged frame writes zero scanout bytes; character/cursor use small changed spans");
  puts("PASS optimized frames match full render after scrolling, dragging, shift, touch and release");
  puts("PASS framebuffer stride padding is untouched; no framebuffer reads are used for comparison");
  puts("PASS 100000-byte PTY burst drains in bounded 65536-byte batches without sleeps");
  return 0;
}
