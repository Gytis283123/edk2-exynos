/* Minimal desktop + real PTY terminal for the A54x initramfs.
 * Uses the proven framebuffer mapping/font from fbtext. The success text
 * comes only from /etc/boot-success.sh running in a child shell on /dev/pts.
 * No display server, libc, shared libraries, or disk filesystem is needed.
 */
#define FBTEXT_LIBRARY
#ifdef HOST
#include <stdio.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <signal.h>
#include <time.h>
#ifndef O_BINARY
#define O_BINARY 0
#endif
#endif
#include "fbtext.c"

#if defined(A54X_LINUX_INPUT_R5) || defined(A54X_LINUX_INPUT_R6)
#ifdef A54X_LINUX_INPUT_R6
#define INPUT_HEADER_EXTRA 72
#define INPUT_VERSION "Input-r6"
static char module_wait_details[112] = "Loader starting; no insertion attempted";
#else
#define INPUT_HEADER_EXTRA 48
#define INPUT_VERSION "Input-r5"
#endif
static char physical_input_rows[4][112] = {
  "Touch: NOT TESTED; recorder starting",
  "VolUp: NOT TESTED; recorder starting",
  "VolDown: NOT TESTED; recorder starting",
  "Power: NOT TESTED; recorder starting"
};
#else
#define INPUT_HEADER_EXTRA 0
#define INPUT_VERSION "v13.82"
#endif

typedef unsigned short u16;

#define TCGETPTN   0x80045430UL
#define TCSPTLCK   0x40045431UL
#define TCSCTTY    0x540E
#define TCSWINSZ   0x5414
#define OPEN_PTY   (2 | 0x100 | 0x800)
#define OPEN_SLAVE (2 | 0x100)
#ifndef HOST
#define O_NONBLOCK 0x800
#endif
#define MAX_ROWS 48
#define MAX_COLS 96
#define MAX_KEYS 44

#define EV_SYN 0
#define EV_KEY 1
#define EV_ABS 3
#define SYN_REPORT 0
#define SYN_DROPPED 3
#define BTN_TOUCH 0x14a
#define ABS_X 0x00
#define ABS_Y 0x01
#define ABS_PRESSURE 0x18
#define ABS_MT_SLOT 0x2f
#define ABS_MT_TOUCH_MAJOR 0x30
#define ABS_MT_TOUCH_MINOR 0x31
#define ABS_MT_POSITION_X 0x35
#define ABS_MT_POSITION_Y 0x36
#define ABS_MT_TRACKING_ID 0x39
#define ABS_MT_PRESSURE 0x3a
#define MAX_FINGERS 16
#define EVIOCGBIT(ev, len) (((unsigned long)2 << 30) | ((unsigned long)(len) << 16) | ((unsigned long)'E' << 8) | (0x20 + (ev)))
#define EVIOCGABS(axis) (((unsigned long)2 << 30) | ((unsigned long)sizeof(struct input_absinfo) << 16) | ((unsigned long)'E' << 8) | (0x40 + (axis)))

struct input_absinfo { int value, minimum, maximum, fuzz, flat, resolution; };
struct input_event_compat { long sec, usec; u16 type, code; int value; };
struct ui_key { char label[8]; char value; int kind, weight; long x, y, w, h; };

enum { KEY_CHAR = 1, KEY_SPACE, KEY_ENTER, KEY_BACK, KEY_SHIFT };

static char cells[MAX_ROWS][MAX_COLS + 1];
static int rows, cols, cr, cc, esc;
static long scale, wx, wy, ww, wh, tx, ty, key_y, key_h, key_gap;
static long master = -1, shell_pid = -1;
static long touch_fd = -1, touch_min_x, touch_max_x, touch_min_y, touch_max_y;
static long raw_touch_x, raw_touch_y;
static long raw_touch_z, raw_touch_major, raw_touch_minor;
struct finger { long x, y, z, major, minor; int id, active; };
static struct finger fingers[MAX_FINGERS];
static int input_slot, primary_slot = -1, touch_has_slots, touch_has_pressure, touch_has_major;
static int finger_count, touch_seen;
static long touch_frames, touch_log_bytes, touch_log_fd = -1, touch_pending_used;
static long pointer_x, pointer_y, ui_seconds, module_since;
static u8 touch_pending[sizeof(struct input_event_compat)];
static char module_status[112] = "Waiting for touch-module loader";
static char probe_message[256] = "Waiting for touch-driver messages";
static char hardware_details[112] = "Waiting for GPIO, clock and touch providers";
static char display_details[112] = "DDI supply hold: waiting for GPIO provider";
static char irq_details[128] = "IRQ diagnostics pending successful touch probe";
static char monitor_heartbeat[64];
static long monitor_last_seen;
static int monitor_seen;
static u64 driver_irq_events;
static int driver_irq_seen;
static const char *touch_log_path = "/run/touch.log";
static long drag_dx, drag_dy;
static int touch_down, touch_tracking, drag_active, shift_keys, ui_dirty;
static int touch_use_mt_x, touch_use_mt_y;
static struct ui_key keys[MAX_KEYS];
static int key_count;
static char touch_status[112] = "touch input unavailable";
static int shell_exited, shell_status;
static const char *boot_script = "/etc/boot-success.sh";
static const char *module_ack_path = "/run/module-visible";
static const char *module_ack_temp = "/run/.module-visible.next";

/* Draw in ordinary RAM. Never read device-mapped scanout to find differences:
 * keep the last presented frame in RAM and copy only changed row spans. */
static u32 *ui_canvas, *ui_presented, *ui_scanout;
static long ui_buffer_bytes;
static int ui_frame_valid, ui_scene_valid, ui_previous_fingers;
static u64 ui_frame_bytes, ui_total_bytes, ui_paint_count;

static void *ui_alloc(long bytes)
{
#ifdef HOST
  return calloc(1, (size_t)bytes);
#else
  long result = sc6(NR_MMAP, 0, bytes, 3, 0x22, -1, 0);
  return result < 0 ? 0 : (void *)result;
#endif
}

static void ui_free(void *p, long bytes)
{
  if (!p) return;
#ifdef HOST
  (void)bytes; free(p);
#else
  sc3(215, (long)p, bytes, 0);
#endif
}

static void ui_buffers_release(void)
{
  ui_free(ui_canvas, ui_buffer_bytes);
  ui_free(ui_presented, ui_buffer_bytes);
  ui_canvas = ui_presented = ui_scanout = 0;
  ui_buffer_bytes = 0;
  ui_frame_valid = ui_scene_valid = ui_previous_fingers = 0;
}

static int ui_buffers_start(void)
{
  long bytes;
  if (FW < 1 || FH < 1 || FSTRIDE < FW || FSTRIDE > 8192 || FH > 8192) return 0;
  bytes = FSTRIDE * FH * 4;
  if (ui_canvas && ui_scanout == FB && ui_buffer_bytes == bytes) return 1;
  ui_buffers_release();
  ui_buffer_bytes = bytes;
  ui_scanout = FB;
  ui_canvas = ui_alloc(bytes);
  ui_presented = ui_alloc(bytes);
  if (ui_canvas && ui_presented) return 1;
  ui_buffers_release();
  return 0;
}

static void ui_present(void)
{
  long y;
  ui_frame_bytes = 0;
  for (y = 0; y < FH; y++) {
    long first = 0, last = FW, x;
    long offset = y * FSTRIDE;
    u32 *next = ui_canvas + offset, *old = ui_presented + offset;
    volatile u32 *output = ui_scanout + offset;
    if (ui_frame_valid) {
      while (first < last && next[first] == old[first]) first++;
      while (last > first && next[last - 1] == old[last - 1]) last--;
    }
    for (x = first; x < last; x++) {
      output[x] = next[x];
      old[x] = next[x];
    }
    ui_frame_bytes += (u64)(last - first) * 4;
  }
  ui_total_bytes += ui_frame_bytes;
  ui_frame_valid = 1;
  ui_paint_count++;
}

static long monotonic_ms(void)
{
#ifdef HOST
  struct timespec ts;
  if (clock_gettime(CLOCK_MONOTONIC, &ts)) return 0;
  return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
#else
  long ts[2];
  if (sc3(113, 1, (long)ts, 0) < 0) return 0;
  return ts[0] * 1000L + ts[1] / 1000000L;
#endif
}

static long create_log(const char *path, int truncate)
{
  int flags = 1 | 0x40 | 0x80000 | (truncate ? 0x200 : 0x400);
#ifdef HOST
  return open(path, flags, 0644);
#else
  return sc6(56, -100, (long)path, flags, 0644, 0, 0);
#endif
}

static void write_touch_log(const char *line)
{
  if (touch_log_bytes > 262144) {
    if (touch_log_fd >= 0) f_close(touch_log_fd);
    touch_log_fd = create_log(touch_log_path, 1);
    touch_log_bytes = 0;
  }
  if (touch_log_fd < 0) touch_log_fd = create_log(touch_log_path, 0);
  if (touch_log_fd >= 0) {
    long n = f_write(touch_log_fd, line, slen(line));
    if (n > 0) touch_log_bytes += n;
  }
}

static char *appsigned(char *p, long value)
{
  if (value < 0) { *p++ = '-'; value = -value; }
  return appu(p, (u64)value, 0);
}

static void poll_boot_status(void)
{
  char b[112];
  char probe[256];
#if defined(A54X_LINUX_INPUT_R5) || defined(A54X_LINUX_INPUT_R6)
  {
    char summary[448];
    if (slurp("/run/input-summary", summary, sizeof summary) > 0) {
      char *p = summary;
      int row;
      for (row = 0; row < 4 && *p; row++) {
        long n = 0;
        while (*p && *p != '\n') {
          if (n + 1 < (long)sizeof physical_input_rows[row]) physical_input_rows[row][n++] = *p;
          p++;
        }
        physical_input_rows[row][n] = 0;
        if (*p == '\n') p++;
      }
    }
  }
#endif
#ifdef A54X_LINUX_INPUT_R6
  if (slurp("/run/module-wait", module_wait_details, sizeof module_wait_details) > 0)
    trim(module_wait_details);
#endif
  if (slurp("/proc/uptime", b, sizeof b) > 0) {
    char *p = b;
    ui_seconds = 0;
    while (*p >= '0' && *p <= '9') ui_seconds = ui_seconds * 10 + *p++ - '0';
  }
  if (slurp("/run/module-status", b, sizeof b) > 0) {
    long i;
    trim(b);
    for (i = 0; b[i] && b[i] == module_status[i]; i++) {}
    if (b[i] != module_status[i]) {
      zcpy(module_status, b, (u64)slen(b) + 1);
      module_since = ui_seconds;
    }
  }
  if (slurp("/run/touch-probe-tail", probe, sizeof probe) > 0) {
    char *p = probe;
    trim(p);
    if (*p == '[') {
      char *end = p;
      while (*end && *end != ']') end++;
      if (*end) { p = end + 1; while (*p == ' ') p++; }
    }
    zcpy(probe_message, p, (u64)slen(p) + 1);
  }
  if (touch_fd < 0 && slurp("/run/touch-hardware", b, sizeof b) > 0) {
    long i;
    trim(b);
    for (i = 0; b[i] && i < (long)sizeof touch_status - 1; i++) touch_status[i] = b[i];
    touch_status[i] = 0;
  }
  if (slurp("/run/touch-details", b, sizeof b) > 0) {
    trim(b);
    zcpy(hardware_details, b, (u64)slen(b) + 1);
  }
  if (slurp("/run/display-details", b, sizeof b) > 0) {
    trim(b);
    zcpy(display_details, b, (u64)slen(b) + 1);
  }
  if (slurp("/run/touch-irq-details", irq_details, sizeof irq_details) > 0)
    trim(irq_details);
  if (slurp("/run/touch-monitor-heartbeat", b, sizeof b) > 0) {
    long i;
    trim(b);
    for (i = 0; b[i] && b[i] == monitor_heartbeat[i] && i < 63; i++) {}
    if (!monitor_seen || b[i] != monitor_heartbeat[i]) {
      long n = slen(b);
      if (n > 63) n = 63;
      zcpy(monitor_heartbeat, b, (u64)n); monitor_heartbeat[n] = 0;
      monitor_last_seen = ui_seconds; monitor_seen = 1;
    }
  }
  {
    char irq[512];
    driver_irq_seen = 0;
    if (slurp("/run/touch-irq", irq, sizeof irq) > 0) {
      char *p = irq;
      while (*p && *p != ':') p++;
      if (*p == ':') {
        p++; driver_irq_events = 0; driver_irq_seen = 1;
        for (;;) {
          u64 value = 0;
          while (*p == ' ' || *p == '\t') p++;
          if (*p < '0' || *p > '9') break;
          while (*p >= '0' && *p <= '9') value = value * 10 + (u64)(*p++ - '0');
          driver_irq_events += value;
        }
      }
    }
  }
  ui_dirty = 1;
}

#ifdef HOST
static long p_open(const char *p, int flags) { return open(p, flags); }
static long p_ioctl(long fd, unsigned long cmd, void *arg) { return ioctl((int)fd, cmd, arg); }
static long p_fork(void) { return fork(); }
static long p_setsid(void) { return setsid(); }
static long p_dup(long a, long b) { return dup2((int)a, (int)b); }
static long p_exec(char *const argv[], char *const env[]) { return execve("/bin/sh", argv, env); }
static void p_exit(int code) { _exit(code); }
static long p_wait(int *status) { return waitpid(-1, status, WNOHANG); }
#else
static long p_open(const char *p, int flags) { return sc3(56, -100, (long)p, flags); }
static long p_ioctl(long fd, unsigned long cmd, void *arg) { return sc3(29, fd, (long)cmd, (long)arg); }
static long p_fork(void) { return sc6(220, 17, 0, 0, 0, 0, 0); }
static long p_setsid(void) { return sc1(157, 0); }
static long p_dup(long a, long b) { return a == b ? b : sc3(24, a, b, 0); }
static long p_exec(char *const argv[], char *const env[]) { return sc3(221, (long)"/bin/sh", (long)argv, (long)env); }
static void p_exit(int code) { sc1(94, code); for (;;) {} }
static long p_wait(int *status) { return sc6(260, -1, (long)status, 1, 0, 0, 0); }
#endif

static void line_clear(int r)
{
  int c;
  for (c = 0; c < cols; c++) cells[r][c] = ' ';
  cells[r][cols] = 0;
}

static void term_newline(void)
{
  int r, c;
  cc = 0;
  if (++cr < rows) return;
  for (r = 1; r < rows; r++)
    for (c = 0; c <= cols; c++) cells[r - 1][c] = cells[r][c];
  cr = rows - 1;
  line_clear(cr);
}

/* TERM=dumb shell output needs CR, LF, backspace and tabs. Ignore any SGR
 * sequences instead of displaying control bytes or trusting unbounded text.
 */
static void term_feed(const char *b, long n)
{
  long i;
  for (i = 0; i < n; i++) {
    unsigned char ch = (unsigned char)b[i];
    if (esc) {
      if (esc == 1 && ch == '[') { esc = 2; continue; }
      if (esc == 1 || (ch >= 0x40 && ch <= 0x7e)) esc = 0;
      continue;
    }
    if (ch == 27) { esc = 1; continue; }
    if (ch == '\r') { cc = 0; continue; }
    if (ch == '\n') { term_newline(); continue; }
    if (ch == '\b' || ch == 127) { if (cc) cells[cr][--cc] = ' '; continue; }
    if (ch == '\t') {
      int next = (cc + 8) & ~7;
      while (cc < next && cc < cols) cells[cr][cc++] = ' ';
      continue;
    }
    if (ch < 32) continue;
    if (cc >= cols) term_newline();
    cells[cr][cc++] = ch <= 126 ? (char)ch : '?';
  }
}

static int has_text(const char *hay, const char *needle)
{
  long i, j;
  for (i = 0; hay[i]; i++) {
    for (j = 0; needle[j] && hay[i + j] == needle[j]; j++) {}
    if (!needle[j]) return 1;
  }
  return 0;
}

static void desktop_layout(void)
{
  int r;
  ui_scene_valid = ui_frame_valid = 0;
  scale = FW >= 900 ? 3 : (FW >= 480 ? 2 : 1);
  wx = 12 * scale;
  ww = FW - 2 * wx;
  key_h = 40 * scale;
  key_gap = 4 * scale;
  key_y = FH - 12 * scale - 5 * key_h - 4 * key_gap;
  wy = (168 + INPUT_HEADER_EXTRA) * scale;
  wh = key_y - 28 * scale - wy;
  if (wh < 100 * scale) wh = 100 * scale;
  if (wh > FH - 60 * scale) wh = FH - 60 * scale;
  tx = wx + 8 * scale;
  ty = wy + 30 * scale;
  cols = (int)((ww - 16 * scale) / (6 * scale));
  rows = (int)((wh - 40 * scale) / (10 * scale));
  if (cols > MAX_COLS) cols = MAX_COLS;
  if (rows > MAX_ROWS) rows = MAX_ROWS;
  if (cols < 1) cols = 1;
  if (rows < 1) rows = 1;
  for (r = 0; r < MAX_ROWS; r++) line_clear(r);

  key_count = 0;
  {
    static const char *layouts[] = { "1234567890", "qwertyuiop", "asdfghjkl", "zxcvbnm_./-" };
    int row, i;
    for (row = 0; row < 4; row++) {
      const char *p = layouts[row];
      int n = (int)slen(p), margin = (int)(8 * scale);
      long unit = (FW - 2 * margin - (n - 1) * key_gap) / n;
      for (i = 0; i < n && key_count < MAX_KEYS; i++) {
        struct ui_key *k = &keys[key_count++];
        k->kind = KEY_CHAR; k->value = p[i]; k->weight = 1;
        k->label[0] = p[i]; k->label[1] = 0;
        k->x = margin + i * (unit + key_gap);
        k->y = key_y + row * (key_h + key_gap);
        k->w = unit; k->h = key_h;
      }
    }
    {
      const int kinds[] = { KEY_SHIFT, KEY_SPACE, KEY_BACK, KEY_ENTER };
      const char *labels[] = { "SHIFT", "SPACE", "BACK", "ENTER" };
      const int weights[] = { 2, 4, 2, 3 };
      int total = weights[0] + weights[1] + weights[2] + weights[3];
      int margin = (int)(8 * scale), gaps = 3;
      long unit = (FW - 2 * margin - gaps * key_gap) / total;
      long x = margin, y = key_y + 4 * (key_h + key_gap);
      for (i = 0; i < 4 && key_count < MAX_KEYS; i++) {
        struct ui_key *k = &keys[key_count++];
        int j;
        k->kind = kinds[i]; k->value = 0; k->weight = weights[i];
        for (j = 0; labels[i][j] && j < 7; j++) k->label[j] = labels[i][j];
        k->label[j] = 0;
        k->x = x; k->y = y; k->w = weights[i] * unit; k->h = key_h;
        x += k->w + key_gap;
      }
    }
  }
}

static void desktop_paint(void)
{
  rect(0, 0, FW, FH, 9, 17, 29);
  rect(0, 0, FW, 24 * scale, 16, 27, 43);
  text(10 * scale, 8 * scale, scale, 219, 229, 242, "MINIMAL LINUX");
  text(FW - 54 * scale, 8 * scale, scale, 110, 158, 191, INPUT_VERSION);
  rect(wx + 4 * scale, wy + 5 * scale, ww, wh, 3, 8, 15);
  rect(wx, wy, ww, wh, 23, 39, 57);
  rect(wx + 1, wy + 1, ww - 2, wh - 2, 12, 19, 29);
  rect(wx + 1, wy + 1, ww - 2, 22 * scale, 29, 46, 64);
  rect(wx + 7 * scale, wy + 8 * scale, 3 * scale, 3 * scale, 100, 211, 149);
  text(wx + 15 * scale, wy + 7 * scale, scale, 218, 231, 242, "Terminal /bin/sh");
}

static void terminal_paint(int cursor)
{
  int r;
  rect(tx, ty, cols * 6 * scale, rows * 10 * scale, 12, 19, 29);
  for (r = 0; r < rows; r++) {
    int success = has_text(cells[r], "SUCCESSFULLY BOOTED");
    textn(tx, ty + r * 10 * scale, scale,
          success ? 104 : 219, success ? 231 : 229, success ? 159 : 242,
          cells[r], cols * 6 * scale);
  }
  if (cursor && !shell_exited && cc < cols)
    rect(tx + cc * 6 * scale, ty + cr * 10 * scale + 8 * scale,
         5 * scale, scale, 104, 231, 159);
}

static void keyboard_paint(void)
{
  int i;
  rect(0, key_y - 18 * scale, FW, FH - key_y + 18 * scale, 16, 27, 43);
  textn(10 * scale, key_y - 14 * scale, scale, 130, 155, 180,
        touch_status, FW / 2 - 20 * scale);
  textn(FW / 2, key_y - 14 * scale, scale, 130, 155, 180,
        "drag title to move", FW / 2 - 10 * scale);
  for (i = 0; i < key_count; i++) {
    struct ui_key *k = &keys[i];
    int active = (k->kind == KEY_SHIFT && shift_keys);
    int r = active ? 54 : 29, g = active ? 85 : 46, b = active ? 112 : 64;
    long tw = (long)slen(k->label) * 6 * scale;
    rect(k->x, k->y, k->w, k->h, 8, 16, 25);
    rect(k->x + scale, k->y + scale, k->w - 2 * scale, k->h - 2 * scale, r, g, b);
    text(k->x + (k->w - tw) / 2, k->y + (k->h - 7 * scale) / 2,
         scale, 225, 233, 241, k->label);
  }
}

static void diagnostics_paint(void)
{
  char b[192], *p;
  long width = FW - 20 * scale;
  int i;
  for (i = 0; i < MAX_FINGERS; i++) if (fingers[i].active) {
    long x = (fingers[i].x - touch_min_x) * (FW - 1) / (touch_max_x - touch_min_x);
    long y = (fingers[i].y - touch_min_y) * (FH - 1) / (touch_max_y - touch_min_y);
    rect(x - 7 * scale, y - scale, 15 * scale, 2 * scale, 255, 181, 65);
    rect(x - scale, y - 7 * scale, 2 * scale, 15 * scale, 255, 181, 65);
  }
  rect(0, 24 * scale, FW, (138 + INPUT_HEADER_EXTRA) * scale, 16, 27, 43);
  p = app(b, "USERLAND | SH=");
  p = app(p, shell_exited ? "ERROR/EXIT" : (shell_pid > 0 ? "STARTED" : "STARTING"));
  p = app(p, " | UP="); p = appu(p, (u64)ui_seconds, 0); p = app(p, "s D=");
  p = app(p, !monitor_seen ? "WAIT" : (ui_seconds - monitor_last_seen > 4 ? "STALE" : "LIVE")); *p = 0;
  textn(10 * scale, 29 * scale, scale, 104, 231, 159, b, width);
  textn(10 * scale, 41 * scale, scale, 240, 199, 115, module_status, width);
  textn(10 * scale, 53 * scale, scale, 104, 231, 159, display_details, width);
  textn(10 * scale, 65 * scale, scale, 219, 229, 242, touch_status, width);
  if (!touch_seen) {
    p = app(b, "X=-- Y=-- Z(P)="); p = app(p, touch_has_pressure ? "--" : "N/A");
    p = app(p, " | waiting for finger");
  } else {
    p = app(b, "X="); p = appsigned(p, pointer_x); p = app(p, " Y="); p = appsigned(p, pointer_y);
    p = app(p, " Z(P)="); p = touch_has_pressure ? appsigned(p, raw_touch_z) : app(p, "N/A");
    p = app(p, touch_down ? " DOWN" : " UP");
  }
  if (driver_irq_seen) { p = app(p, " IRQ="); p = appu(p, driver_irq_events, 0); }
  p = app(p, " F="); p = appu(p, (u64)touch_frames, 0);
  *p = 0;
  textn(10 * scale, 77 * scale, scale, 255, 181, 65, b, width);
  p = app(b, "raw X="); p = appsigned(p, raw_touch_x); p = app(p, " Y="); p = appsigned(p, raw_touch_y);
  if (touch_has_major) { p = app(p, " area="); p = appsigned(p, raw_touch_major); p = app(p, "x"); p = appsigned(p, raw_touch_minor); }
  if (module_status[0] == 'L' && ui_seconds - module_since >= 10) {
    p = app(p, " | probe wait "); p = appu(p, (u64)(ui_seconds - module_since), 0); p = app(p, "s");
  }
  *p = 0;
  if (!touch_seen) { p = app(b, hardware_details); *p = 0; }
  textn(10 * scale, 89 * scale, scale, 160, 186, 210, b, width);
  {
    long visible = width / (6 * scale);
    if (!touch_seen && slen(hardware_details) > visible)
      textn(10 * scale, 101 * scale, scale, 160, 186, 210, hardware_details + visible, width);
    textn(10 * scale, 113 * scale, scale, 160, 186, 210, irq_details, width);
    if (slen(irq_details) > visible)
      textn(10 * scale, 125 * scale, scale, 160, 186, 210, irq_details + visible, width);
    textn(10 * scale, 137 * scale, scale, 240, 199, 115, probe_message, width);
    if (slen(probe_message) > visible)
      textn(10 * scale, 149 * scale, scale, 240, 199, 115, probe_message + visible, width);
  }
#if defined(A54X_LINUX_INPUT_R5) || defined(A54X_LINUX_INPUT_R6)
  for (i = 0; i < 4; i++)
    textn(10 * scale, (162 + 12 * i) * scale, scale, 219, 229, 242, physical_input_rows[i], width);
#endif
#ifdef A54X_LINUX_INPUT_R6
  textn(10 * scale, 210 * scale, scale, 240, 199, 115, module_wait_details, width);
  if (slen(module_wait_details) > width / (6 * scale))
    textn(10 * scale, 222 * scale, scale, 240, 199, 115,
          module_wait_details + width / (6 * scale), width);
#endif
}

static void ui_paint(int cursor)
{
  static long old_x, old_y;
  static int old_shift, old_cursor, old_cr, old_cc, old_exited;
  static char old_cells[MAX_ROWS][MAX_COLS + 1], old_touch_status[sizeof touch_status];
  u32 *output = FB;
  int buffered = ui_buffers_start();
  int full = !buffered || !ui_scene_valid || wx != old_x || wy != old_y ||
             finger_count || ui_previous_fingers;
  int r, c, keyboard_changed = full || shift_keys != old_shift;
  if (buffered) FB = ui_canvas;
  if (full) desktop_paint();
  for (r = 0; r < rows; r++) {
    int changed = full;
    for (c = 0; c < cols && !changed; c++) changed = cells[r][c] != old_cells[r][c];
    if ((r == cr || r == old_cr) &&
        (cursor != old_cursor || cr != old_cr || cc != old_cc || shell_exited != old_exited)) changed = 1;
    if (changed) {
      int success = has_text(cells[r], "SUCCESSFULLY BOOTED");
      rect(tx, ty + r * 10 * scale, cols * 6 * scale, 10 * scale, 12, 19, 29);
      textn(tx, ty + r * 10 * scale, scale,
            success ? 104 : 219, success ? 231 : 229, success ? 159 : 242,
            cells[r], cols * 6 * scale);
    }
    zcpy(old_cells[r], cells[r], (u64)cols + 1);
  }
  if (cursor && !shell_exited && cc < cols)
    rect(tx + cc * 6 * scale, ty + cr * 10 * scale + 8 * scale, 5 * scale, scale, 104, 231, 159);
  for (c = 0; c < (int)sizeof touch_status && !keyboard_changed; c++)
    keyboard_changed = touch_status[c] != old_touch_status[c];
  if (keyboard_changed) keyboard_paint();
  diagnostics_paint();
  old_x = wx; old_y = wy; old_shift = shift_keys;
  old_cursor = cursor; old_cr = cr; old_cc = cc; old_exited = shell_exited;
  zcpy(old_touch_status, touch_status, sizeof touch_status);
  ui_previous_fingers = finger_count;
  ui_scene_valid = 1;
  FB = output;
  if (buffered) ui_present();
}

static void terminal_move(long x, long y)
{
  long min_y = (168 + INPUT_HEADER_EXTRA) * scale, max_y = key_y - 18 * scale - wh;
  if (x < 0) x = 0;
  if (x + ww > FW) x = FW - ww;
  if (y < min_y) y = min_y;
  if (y > max_y) y = max_y;
  wx = x; wy = y;
  tx = wx + 8 * scale; ty = wy + 30 * scale;
  ui_dirty = 1;
}

static void send_key(const struct ui_key *k)
{
  char c;
  if (!k) return;
  if (k->kind == KEY_SHIFT) { shift_keys = !shift_keys; ui_dirty = 1; return; }
  if (k->kind == KEY_SPACE) { c = ' '; f_write(master, &c, 1); return; }
  if (k->kind == KEY_ENTER) { c = '\n'; f_write(master, &c, 1); shift_keys = 0; return; }
  if (k->kind == KEY_BACK) { c = 127; f_write(master, &c, 1); return; }
  if (k->kind == KEY_CHAR) {
    c = k->value;
    if (shift_keys && c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    f_write(master, &c, 1);
    shift_keys = 0;
  }
}

static const struct ui_key *key_hit(long x, long y)
{
  int i;
  for (i = 0; i < key_count; i++) {
    const struct ui_key *k = &keys[i];
    if (x >= k->x && x < k->x + k->w && y >= k->y && y < k->y + k->h) return k;
  }
  return 0;
}

static void touch_commit(long x, long y, int down)
{
  if (down && !touch_down) {
    touch_down = 1;
    drag_active = x >= wx && x < wx + ww && y >= wy && y < wy + 22 * scale;
    if (drag_active) { drag_dx = x - wx; drag_dy = y - wy; }
    return;
  }
  if (down && touch_down && drag_active) {
    terminal_move(x - drag_dx, y - drag_dy);
    return;
  }
  if (!down && touch_down) {
    touch_down = 0;
    if (!drag_active) send_key(key_hit(x, y));
    drag_active = 0;
    ui_dirty = 1;
  }
}

static int has_bit(const u8 *bits, int code)
{
  return (bits[code >> 3] >> (code & 7)) & 1;
}

static int query_axis(long fd, int code, long *minimum, long *maximum)
{
  struct input_absinfo a;
  if (p_ioctl(fd, EVIOCGABS(code), &a) < 0 || a.maximum <= a.minimum) return 0;
  *minimum = a.minimum; *maximum = a.maximum;
  return 1;
}

static long map_axis(long v, long minimum, long maximum, long size)
{
  if (v < minimum) v = minimum;
  if (v > maximum) v = maximum;
  return (v - minimum) * (size - 1) / (maximum - minimum);
}

static void process_touch_event(const struct input_event_compat *e)
{
  struct finger *f;
  if (e->type == EV_SYN && e->code == SYN_DROPPED) {
    write_touch_log("SYN_DROPPED: reopening device; gesture cancelled\n");
    if (touch_fd >= 0) f_close(touch_fd);
    touch_fd = -1;
    zset(fingers, 0, sizeof fingers);
    touch_down = touch_tracking = drag_active = finger_count = 0;
    primary_slot = -1;
    return;
  }
  if (e->type == EV_ABS && e->code == ABS_MT_SLOT) {
    input_slot = e->value >= 0 && e->value < MAX_FINGERS ? e->value : -1;
    return;
  }
  f = input_slot >= 0 ? &fingers[input_slot] : 0;
  if (e->type == EV_ABS) {
    if (!f) return;
    if ((touch_use_mt_x && e->code == ABS_MT_POSITION_X) || (!touch_use_mt_x && e->code == ABS_X)) f->x = e->value;
    if ((touch_use_mt_y && e->code == ABS_MT_POSITION_Y) || (!touch_use_mt_y && e->code == ABS_Y)) f->y = e->value;
    if ((touch_use_mt_x && e->code == ABS_MT_PRESSURE) || (!touch_use_mt_x && e->code == ABS_PRESSURE)) f->z = e->value;
    if (e->code == ABS_MT_TOUCH_MAJOR) f->major = e->value;
    if (e->code == ABS_MT_TOUCH_MINOR) f->minor = e->value;
    if (e->code == ABS_MT_TRACKING_ID) { f->id = e->value; f->active = e->value >= 0; }
  } else if (e->type == EV_KEY && e->code == BTN_TOUCH) {
    if (!touch_has_slots) fingers[0].active = e->value != 0;
  } else if (e->type == EV_SYN && e->code == SYN_REPORT) {
    int i, first = -1;
    char line[256], *p;
    finger_count = 0;
    for (i = 0; i < MAX_FINGERS; i++) if (fingers[i].active) {
      finger_count++;
      if (first < 0) first = i;
    }
    if (primary_slot >= 0 && fingers[primary_slot].active) first = primary_slot;
    if (first >= 0) {
      if (primary_slot >= 0 && primary_slot != first) touch_down = drag_active = 0;
      primary_slot = first;
      raw_touch_x = fingers[first].x; raw_touch_y = fingers[first].y; raw_touch_z = fingers[first].z;
      raw_touch_major = fingers[first].major; raw_touch_minor = fingers[first].minor;
      touch_seen = 1;
    }
    touch_tracking = finger_count > 0;
    long x = map_axis(raw_touch_x, touch_min_x, touch_max_x, FW);
    long y = map_axis(raw_touch_y, touch_min_y, touch_max_y, FH);
    pointer_x = x; pointer_y = y; touch_frames++;
    touch_commit(x, y, touch_tracking);
    if (!touch_tracking) primary_slot = -1;
    p = appsigned(line, e->sec); p = app(p, "."); p = appu(p, (u64)e->usec, 6);
    p = app(p, touch_tracking ? " DOWN" : " UP"); p = app(p, " fingers="); p = appu(p, (u64)finger_count, 0);
    p = app(p, " X="); p = appsigned(p, x); p = app(p, " Y="); p = appsigned(p, y);
    p = app(p, " Z(P)="); p = touch_has_pressure ? appsigned(p, raw_touch_z) : app(p, "N/A");
    p = app(p, " rawX="); p = appsigned(p, raw_touch_x); p = app(p, " rawY="); p = appsigned(p, raw_touch_y);
    p = app(p, "\n"); *p = 0; write_touch_log(line);
    for (i = 0; i < MAX_FINGERS; i++) if (fingers[i].active) {
      p = app(line, " slot="); p = appu(p, (u64)i, 0); p = app(p, " id="); p = appsigned(p, fingers[i].id);
      p = app(p, " rawX="); p = appsigned(p, fingers[i].x); p = app(p, " rawY="); p = appsigned(p, fingers[i].y);
      p = app(p, " Z(P)="); p = touch_has_pressure ? appsigned(p, fingers[i].z) : app(p, "N/A");
      p = app(p, "\n"); *p = 0; write_touch_log(line);
    }
    ui_dirty = 1;
  }
}

/* Accept only complete newline-terminated evdev names from the post-probe
 * monitor. Do not guess an event-number ceiling or accept paths. */
static int next_ready_event(const char **cursor, char *name, long capacity)
{
  const char *p = *cursor;
  while (*p) {
    const char *start = p;
    long length = 0, i;
    int valid;
    while (*p && *p != '\n') { p++; length++; }
    if (!*p) { *cursor = p; return 0; }
    p++; *cursor = p;
    valid = length >= 6 && length < capacity && start[0] == 'e' &&
            start[1] == 'v' && start[2] == 'e' && start[3] == 'n' && start[4] == 't';
    for (i = 5; valid && i < length; i++)
      if (start[i] < '0' || start[i] > '9') valid = 0;
    if (!valid) continue;
    zcpy(name, start, (u64)length); name[length] = 0;
    return 1;
  }
  *cursor = p;
  return 0;
}

static void discover_touchscreen(void)
{
  char ready_events[1024];
  char event[24];
  const char *scan = ready_events;
  if (slurp("/run/touch-ready-events", ready_events, sizeof ready_events) <= 0) return;
  while (next_ready_event(&scan, event, sizeof event)) {
    char path[40], *end;
    u8 keybits[64], absbits[8];
    long fd, min_x, max_x, min_y, max_y;
    int mtx, mty, legacyx, legacyy, key_touch, mt_tracking;
    end = app(path, "/dev/input/"); end = app(end, event); *end = 0;
    fd = p_open(path, 0x800 | 0x80000);
    if (fd < 0) continue;
    zset(keybits, 0, sizeof keybits); zset(absbits, 0, sizeof absbits);
    if (p_ioctl(fd, EVIOCGBIT(EV_KEY, sizeof keybits), keybits) < 0 ||
        p_ioctl(fd, EVIOCGBIT(EV_ABS, sizeof absbits), absbits) < 0) { f_close(fd); continue; }
    key_touch = has_bit(keybits, BTN_TOUCH);
    mt_tracking = has_bit(absbits, ABS_MT_TRACKING_ID);
    mtx = has_bit(absbits, ABS_MT_POSITION_X) && query_axis(fd, ABS_MT_POSITION_X, &min_x, &max_x);
    mty = has_bit(absbits, ABS_MT_POSITION_Y) && query_axis(fd, ABS_MT_POSITION_Y, &min_y, &max_y);
    legacyx = has_bit(absbits, ABS_X) && query_axis(fd, ABS_X, &min_x, &max_x);
    legacyy = has_bit(absbits, ABS_Y) && query_axis(fd, ABS_Y, &min_y, &max_y);
    if (mtx && mty) {
      query_axis(fd, ABS_MT_POSITION_X, &touch_min_x, &touch_max_x);
      query_axis(fd, ABS_MT_POSITION_Y, &touch_min_y, &touch_max_y);
    } else if (legacyx && legacyy) {
      query_axis(fd, ABS_X, &touch_min_x, &touch_max_x);
      query_axis(fd, ABS_Y, &touch_min_y, &touch_max_y);
    }
    if (((mtx && mty) || (legacyx && legacyy)) && (key_touch || mt_tracking)) {
      touch_fd = fd;
      touch_use_mt_x = mtx && mty;
      touch_use_mt_y = mtx && mty;
      touch_has_slots = has_bit(absbits, ABS_MT_SLOT);
      touch_has_pressure = has_bit(absbits, touch_use_mt_x ? ABS_MT_PRESSURE : ABS_PRESSURE);
      touch_has_major = has_bit(absbits, ABS_MT_TOUCH_MAJOR);
      input_slot = 0; primary_slot = -1; touch_pending_used = 0;
      zset(fingers, 0, sizeof fingers);
      end = app(touch_status, "EVDEV OPEN "); end = app(end, event); *end = 0;
      write_touch_log(touch_status); write_touch_log(" connected; Z(P) is pressure, not depth\n");
      ui_dirty = 1;
      return;
    }
    f_close(fd);
  }
}

static void poll_touchscreen(void)
{
  int count;
  if (touch_fd < 0) return;
  for (count = 0; count < 2048 && touch_fd >= 0; count++) {
    long n = f_read(touch_fd, touch_pending + touch_pending_used, (long)sizeof touch_pending - touch_pending_used);
    if (n <= 0) {
      if (n == 0 || (n < 0 && n != -11 && n != -4)) {
        f_close(touch_fd); touch_fd = -1;
        touch_down = touch_tracking = drag_active = finger_count = 0;
        zset(fingers, 0, sizeof fingers);
        zcpy(touch_status, "touch disconnected; retrying", sizeof "touch disconnected; retrying");
        write_touch_log("Device disconnected; gesture cancelled\n");
        ui_dirty = 1;
      }
      break;
    }
    touch_pending_used += n;
    if (touch_pending_used == (long)sizeof touch_pending) {
      struct input_event_compat e;
      zcpy(&e, touch_pending, sizeof e);
      process_touch_event(&e);
      touch_pending_used = 0;
    }
  }
}

static int terminal_start(void)
{
  unsigned int number = 0;
  int unlock = 0;
  long slave, pid;
  char path[40], *end;
  unsigned short size[4];

  master = p_open("/dev/ptmx", OPEN_PTY);
  if (master < 0) master = p_open("/dev/pts/ptmx", OPEN_PTY);
  if (master < 0) return 0;
  if (p_ioctl(master, TCSPTLCK, &unlock) < 0 || p_ioctl(master, TCGETPTN, &number) < 0)
    return 0;
  end = app(path, "/dev/pts/");
  end = appu(end, number, 0);
  *end = 0;
  slave = p_open(path, OPEN_SLAVE);
  if (slave < 0) return 0;
  size[0] = (unsigned short)rows;
  size[1] = (unsigned short)cols;
  size[2] = size[3] = 0;
  if (p_ioctl(slave, TCSWINSZ, size) < 0) { f_close(slave); return 0; }

  pid = p_fork();
  if (pid < 0) { f_close(slave); return 0; }
  if (pid == 0) {
    char *argv[] = { "/bin/sh", (char *)boot_script, 0 };
    char *env[] = { "PATH=/bin:/sbin:/usr/bin:/usr/sbin", "HOME=/root", "TERM=dumb",
                    "PS1=root@a54x:/# ", "ENV=", 0 };
    f_close(master);
    if (p_setsid() < 0 || p_ioctl(slave, TCSCTTY, 0) < 0 ||
        p_dup(slave, 0) < 0 || p_dup(slave, 1) < 0 || p_dup(slave, 2) < 0) p_exit(126);
    if (slave > 2) f_close(slave);
    p_exec(argv, env);
    f_write(2, "ERROR: /bin/sh exec failed\n", 26);
    p_exit(127);
  }
  shell_pid = pid;
  f_close(slave);
  return 1;
}

static long terminal_read(char *buf, long cap)
{
  long n = f_read(master, buf, cap);
  if (n > 0) term_feed(buf, n);
  return n;
}

/* Bound each burst so continuous shell output cannot starve touch handling. */
static long terminal_drain(void)
{
  char buf[4096];
  long total = 0;
  int attempt;
  for (attempt = 0; attempt < 16; attempt++) {
    long n = terminal_read(buf, sizeof buf);
    if (n <= 0) break;
    total += n;
  }
  return total;
}

static void terminal_reap(void)
{
  int status;
  long pid;
  while ((pid = p_wait(&status)) > 0) {
    if (pid == shell_pid) {
      shell_exited = 1;
      shell_status = (status & 127) ? 128 + (status & 127) : (status >> 8) & 255;
    }
  }
}

static int exact_text(const char *a, const char *b)
{
  while (*a && *a == *b) { a++; b++; }
  return *a == *b;
}

/* BusyBox is deliberately small and has no mv applet. A native rename keeps
 * each monitor snapshot complete for readers without expanding that binary. */
static int publish_status(const char *source, const char *target)
{
#ifdef HOST
  return rename(source, target) == 0 ? 0 : 1;
#else
  return sc6(38, -100, (long)source, -100, (long)target, 0, 0) == 0 ? 0 : 1;
#endif
}

/* Acknowledgement follows presentation, so the loader cannot run ahead of
 * the exact module name that is currently visible on the physical scanout. */
static void ack_visible_module(void)
{
  static char acknowledged[sizeof module_status];
  long fd, length = slen(module_status);
  if (!has_text(module_status, "LOADING ") || exact_text(acknowledged, module_status)) return;
  fd = create_log(module_ack_temp, 1);
  if (fd < 0) return;
  if (f_write(fd, module_status, length) != length || f_write(fd, "\n", 1) != 1) {
    f_close(fd); return;
  }
  f_close(fd);
  if (!publish_status(module_ack_temp, module_ack_path))
    zcpy(acknowledged, module_status, (u64)length + 1);
}

#ifndef HOST
__attribute__((used, noreturn)) void fbterm_main(void)
{
  long next_status = 0;
  int old_cursor = -1;
  while (!start_fb()) {
    kmsg("FBTERM: framebuffer unavailable; retrying in one second\n");
    nap_ms(1000);
  }
  desktop_layout();
  poll_boot_status();
  {
    const char message[] = "PID 1 reached the framebuffer terminal.\nTouch modules load in the background.\n";
    term_feed(message, sizeof message - 1);
    ui_paint(0);
    long ready = create_log("/run/display-ready", 1);
    if (ready >= 0) { f_write(ready, "ready\n", 6); f_close(ready); }
  }
  if (!terminal_start()) {
    const char error[] = "ERROR: pseudoterminal setup failed.\nSee /run/init.log; success was not reported.\n";
    term_feed(error, sizeof(error) - 1);
    shell_exited = 1;
  } else kmsg("FBTERM: /bin/sh started on /dev/pts\n");
  ui_paint(1);
  for (;;) {
    long now = monotonic_ms();
    int cursor = (int)((now / 500) & 1);
    long n = master >= 0 ? terminal_drain() : -1;
    if (now >= next_status) {
      char ready[8];
      poll_boot_status();
      if (touch_fd < 0 && slurp("/run/touch-scan-ready", ready, sizeof ready) > 0 && has_text(ready, "ready=1"))
        discover_touchscreen();
      next_status = now + 1000;
    }
    poll_touchscreen();
    terminal_reap();
    if (n > 0 || ui_dirty || cursor != old_cursor) {
      ui_paint(cursor);
      ack_visible_module();
    }
    old_cursor = cursor;
    ui_dirty = 0;
    {
      long remaining = 16 - (monotonic_ms() - now);
      if (remaining > 0) nap_ms(remaining);
    }
  }
}
__attribute__((used, noreturn)) void fbterm_entry(unsigned long *initial_stack)
{
  long argc = (long)initial_stack[0];
  char **argv = (char **)(initial_stack + 1);
  if (argc == 4 && exact_text(argv[1], "--publish"))
    p_exit(publish_status(argv[2], argv[3]));
  if (argc > 1) p_exit(2);
  fbterm_main();
  p_exit(1);
}
__asm__(".global _start\n"
        "_start:\n"
        "mov x29, #0\n"
        "mov x30, #0\n"
        "mov x0, sp\n"
        "bl fbterm_entry\n"
        "mov x0, #1\n"
        "mov x8, #94\n"
        "svc #0\n");
#else
static void preview_ppm(const char *path)
{
  FILE *f = fopen(path, "wb");
  static unsigned char rgb[4096 * 3];
  long y, x;
  if (!f || FW > 4096) exit(3);
  fprintf(f, "P6\n%ld %ld\n255\n", FW, FH);
  for (y = 0; y < FH; y++) {
    for (x = 0; x < FW; x++) {
      u32 p = FB[y * FSTRIDE + x];
      rgb[x * 3] = (unsigned char)(p >> 16);
      rgb[x * 3 + 1] = (unsigned char)(p >> 8);
      rgb[x * 3 + 2] = (unsigned char)p;
    }
    if (fwrite(rgb, 3, (size_t)FW, f) != (size_t)FW) exit(3);
  }
  fclose(f);
}

static void fake_touch_event(u16 type, u16 code, int value)
{
  struct input_event_compat e;
  e.sec = e.usec = 0; e.type = type; e.code = code; e.value = value;
  process_touch_event(&e);
}

static void fake_pointer(long x, long y, int down)
{
  int rx = (int)(x * touch_max_x / (FW - 1));
  int ry = (int)(y * touch_max_y / (FH - 1));
  fake_touch_event(EV_ABS, ABS_MT_POSITION_X, rx);
  fake_touch_event(EV_ABS, ABS_MT_POSITION_Y, ry);
  fake_touch_event(EV_ABS, ABS_MT_TRACKING_ID, down ? 0 : -1);
  fake_touch_event(EV_SYN, SYN_REPORT, 0);
}

static int tap_key(int kind, char value)
{
  int i;
  for (i = 0; i < key_count; i++) {
    struct ui_key *k = &keys[i];
    if (k->kind == kind && (kind != KEY_CHAR || k->value == value)) {
      long x = k->x + k->w / 2, y = k->y + k->h / 2;
      fake_pointer(x, y, 1); fake_pointer(x, y, 0);
      return 1;
    }
  }
  return 0;
}

static int type_with_keyboard(const char *s)
{
  while (*s) {
    if (*s == ' ') { if (!tap_key(KEY_SPACE, 0)) return 0; }
    else if (*s == '\n') { if (!tap_key(KEY_ENTER, 0)) return 0; }
    else if (!tap_key(KEY_CHAR, *s)) return 0;
    s++;
  }
  return 1;
}

/* Linux-host integration test: run the actual packaged shell script through
 * a real PTY, preview its output, then send a command to the waiting shell.
 * There is no fabricated success transcript in the renderer or preview.
 */
int main(int argc, char **argv)
{
  char buf[1024], transcript[16384];
  long tick, used = 0, success_at = -1;
  int captured = 0, sent = 0;
  if (argc != 4) return 2;
  boot_script = argv[1];
  FW = FSTRIDE = 1080; FH = 2340; FMT = 1;
  FB = calloc((size_t)FW * (size_t)FH, 4);
  if (!FB) return 3;
  desktop_layout();
  touch_min_x = touch_min_y = 0;
  touch_max_x = touch_max_y = 4095;
  touch_use_mt_x = touch_use_mt_y = 1;
  zcpy(touch_status, "simulated touchscreen", sizeof "simulated touchscreen");
  desktop_paint(); keyboard_paint();
  if (!terminal_start()) { perror("PTY setup"); return 4; }
  transcript[0] = 0;
  for (tick = 0; tick < 1000; tick++) {
    long n = terminal_read(buf, sizeof buf);
    if (n > 0 && used + n < (long)sizeof transcript) {
      zcpy(transcript + used, buf, (u64)n); used += n; transcript[used] = 0;
    }
    terminal_reap();
    if (success_at < 0 && has_text(transcript, "SUCCESSFULLY BOOTED")) success_at = tick;
    if (!captured && success_at >= 0 && tick > success_at + 30) {
      ui_paint(1); preview_ppm(argv[2]); captured = 1;
    }
    if (captured && !sent) {
      long old_x = wx, old_y = wy;
      long x0 = wx + 20 * scale, y0 = wy + 10 * scale;
      fake_pointer(x0, y0, 1);
      fake_pointer(x0 + 40 * scale, y0 + 30 * scale, 1);
      fake_pointer(x0 + 40 * scale, y0 + 30 * scale, 0);
      if (wx <= old_x || wy <= old_y ||
          !type_with_keyboard("echo ui-13_test/ok\nexit\n")) return 5;
      sent = 1;
    }
    if (shell_exited && has_text(transcript, "ui-13_test/ok")) break;
    nap_ms(10);
  }
  {
    FILE *f = fopen(argv[3], "wb");
    if (!f) return 6;
    fwrite(transcript, 1, (size_t)used, f); fclose(f);
  }
  f_close(master);
  free(FB);
  if (!captured || !shell_exited || shell_status != 0 ||
      !has_text(transcript, "/dev/pts/") || !has_text(transcript, "ui-13_test/ok")) {
    if (!shell_exited) { kill((pid_t)shell_pid, SIGTERM); waitpid((pid_t)shell_pid, 0, 0); }
    fprintf(stderr, "FAIL PTY integration: %s\n", transcript); return 7;
  }
  puts("PASS real PTY + shell executed boot-success.sh and printed SUCCESSFULLY BOOTED");
  puts("PASS simulated title-bar drag moved the terminal window");
  puts("PASS on-screen keyboard typed a command into the PTY shell");
  puts("PASS waiting shell accepted a command and exited cleanly");
  puts("PASS preview renders the real shell output");
  return 0;
}
#endif
