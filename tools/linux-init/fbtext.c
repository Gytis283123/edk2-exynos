// A54x Linux: userland framebuffer display.
//
// The kernel in this port has no DRM driver for the S5E8835 DSI panel and no
// framebuffer console, so the only thing that ever reaches the screen is the
// efifb *boot* console (kept alive by keep_bootcon). The UEFI Graphics Output
// buffer itself is still the scanout source and stays mapped after
// ExitBootServices, so userland can own the panel by writing that memory.
//
// Freestanding for the target: no libc, raw Linux syscalls, static binary.
//
// Build (target, on this host):
//   aarch64-none-linux-gnu-gcc -static -nostdlib -O2 -fno-stack-protector
//       -fno-builtin -o fbtext fbtext.c (join these two lines)
// Build (layout check on the host):
//   gcc -DHOST -O2 -o fbtext_host fbtext.c && ./fbtext_host out.ppm

typedef unsigned char u8;
typedef unsigned int u32;
typedef unsigned long u64;
typedef long s64;

#ifdef HOST
#include <fcntl.h>
#include <stdlib.h>
#include <unistd.h>
#else
#define NR_OPENAT    56
#define NR_CLOSE     57
#define NR_READ      63
#define NR_WRITE     64
#define NR_NANOSLEEP 101
#define NR_MMAP      222
#define AT_FDCWD     (-100)

static inline long sc1(long n, long a)
{
  register long x0 __asm__("x0") = a;
  register long x8 __asm__("x8") = n;
  __asm__ volatile ("svc #0" : "+r"(x0) : "r"(x8) : "memory", "cc");
  return x0;
}
static inline long sc3(long n, long a, long b, long c)
{
  register long x0 __asm__("x0") = a;
  register long x1 __asm__("x1") = b;
  register long x2 __asm__("x2") = c;
  register long x8 __asm__("x8") = n;
  __asm__ volatile ("svc #0" : "+r"(x0) : "r"(x1), "r"(x2), "r"(x8) : "memory", "cc");
  return x0;
}
static inline long sc6(long n, long a, long b, long c, long d, long e, long f)
{
  register long x0 __asm__("x0") = a;
  register long x1 __asm__("x1") = b;
  register long x2 __asm__("x2") = c;
  register long x3 __asm__("x3") = d;
  register long x4 __asm__("x4") = e;
  register long x5 __asm__("x5") = f;
  register long x8 __asm__("x8") = n;
  __asm__ volatile ("svc #0" : "+r"(x0)
                    : "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x5), "r"(x8)
                    : "memory", "cc");
  return x0;
}
#endif

static void zset(void *d, int c, u64 n)
{
  u8 *p = (u8 *)d;
  while (n--) *p++ = (u8)c;
}
static void zcpy(void *d, const void *s, u64 n)
{
  u8 *p = (u8 *)d;
  const u8 *q = (const u8 *)s;
  while (n--) *p++ = *q++;
}
#ifndef HOST
void *memset(void *d, int c, unsigned long n) { zset(d, c, n); return d; }
void *memcpy(void *d, const void *s, unsigned long n) { zcpy(d, s, n); return d; }
void *memmove(void *d, const void *s, unsigned long n) { zcpy(d, s, n); return d; }
#endif

static long slen(const char *s) { long n = 0; while (s[n]) n++; return n; }

static long f_open_ro(const char *p)
{
#ifdef HOST
  return (long)open(p, O_RDONLY);
#else
  return sc3(NR_OPENAT, AT_FDCWD, (long)p, 0);
#endif
}
static long f_open_rw(const char *p)
{
#ifdef HOST
  return (long)open(p, O_RDWR);
#else
  return sc3(NR_OPENAT, AT_FDCWD, (long)p, 2);
#endif
}
static long f_read(long fd, void *b, long n)
{
#ifdef HOST
  return (long)read((int)fd, b, (size_t)n);
#else
  return sc3(NR_READ, fd, (long)b, n);
#endif
}
static void f_close(long fd)
{
#ifdef HOST
  close((int)fd);
#else
  sc1(NR_CLOSE, fd);
#endif
}
static long f_write(long fd, const void *b, long n)
{
#ifdef HOST
  return (long)write((int)fd, b, (size_t)n);
#else
  return sc3(NR_WRITE, fd, (long)b, n);
#endif
}
static void nap_ms(long ms)
{
#ifdef HOST
  usleep((useconds_t)(ms * 1000));
#else
  long ts[2];
  ts[0] = ms / 1000;
  ts[1] = (ms % 1000) * 1000000L;
  sc3(NR_NANOSLEEP, (long)ts, 0, 0);
#endif
}
static u32 *map_phys(long fd, u64 len, u64 off)
{
#ifdef HOST
  (void)fd;
  (void)off;
  return (u32 *)calloc(1, (size_t)len);
#else
  return (u32 *)sc6(NR_MMAP, 0, (long)len, 3, 1, fd, (long)off);
#endif
}

/* Read a whole file into buf, NUL terminated. Returns length or -1. */
static long slurp(const char *path, char *buf, long cap)
{
  long fd = f_open_ro(path), n = 0, r;
  if (fd < 0) return -1;
  while (n < cap - 1) {
    r = f_read(fd, buf + n, cap - 1 - n);
    if (r <= 0) break;
    n += r;
  }
  f_close(fd);
  buf[n] = 0;
  return n;
}

static void kmsg(const char *s)
{
  long fd = f_open_rw("/dev/kmsg");
  if (fd >= 0) {
    f_write(fd, s, slen(s));
    f_close(fd);
    return;
  }
#ifdef HOST
  f_write(1, "KMSG: ", 6);
  f_write(1, s, slen(s));
#else
  fd = f_open_rw("/dev/console");
  if (fd >= 0) {
    f_write(fd, s, slen(s));
    f_close(fd);
  }
#endif
}

static char *app(char *p, const char *s) { while (*s) *p++ = *s++; return p; }
static char *appu(char *p, u64 v, long width)
{
  char b[24];
  int i = 24;
  if (v == 0) b[--i] = '0';
  while (v) { b[--i] = (char)('0' + (int)(v % 10)); v /= 10; }
  while (width > 0 && (24 - i) < width) { b[--i] = ' '; width--; }
  while (i < 24) *p++ = b[i++];
  return p;
}
static char *apphex(char *p, u64 v)
{
  static const char hx[] = "0123456789ABCDEF";
  char b[20];
  int i = 20, j;
  if (v == 0) b[--i] = '0';
  while (v) { b[--i] = hx[v & 0xF]; v >>= 4; }
  for (j = i; j < 20; j++) *p++ = b[j];
  return p;
}

/* 5x7 dot-matrix font: printable ASCII 0x20..0x7E, 5 bits per row, MSB left. */
static const u8 FONT[95][7] = {
  {0x00,0x00,0x00,0x00,0x00,0x00,0x00}, /* space */
  {0x04,0x04,0x04,0x04,0x04,0x00,0x04}, /* ! */
  {0x0A,0x0A,0x00,0x00,0x00,0x00,0x00}, /* dquote */
  {0x0A,0x0A,0x1F,0x0A,0x1F,0x0A,0x0A}, /* hash */
  {0x04,0x0F,0x14,0x0E,0x05,0x1E,0x04}, /* dollar */
  {0x19,0x1A,0x02,0x04,0x08,0x0B,0x13}, /* percent */
  {0x0C,0x12,0x14,0x08,0x15,0x12,0x0D}, /* amp */
  {0x04,0x04,0x00,0x00,0x00,0x00,0x00}, /* squote */
  {0x02,0x04,0x08,0x08,0x08,0x04,0x02}, /* ( */
  {0x08,0x04,0x02,0x02,0x02,0x04,0x08}, /* ) */
  {0x04,0x15,0x0E,0x1F,0x0E,0x15,0x04}, /* star */
  {0x00,0x04,0x04,0x1F,0x04,0x04,0x00}, /* + */
  {0x00,0x00,0x00,0x00,0x0C,0x04,0x08}, /* , */
  {0x00,0x00,0x00,0x1F,0x00,0x00,0x00}, /* - */
  {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C}, /* . */
  {0x01,0x01,0x02,0x04,0x08,0x10,0x10}, /* slash */
  {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}, /* 0 */
  {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}, /* 1 */
  {0x0E,0x11,0x01,0x02,0x04,0x08,0x1F}, /* 2 */
  {0x1F,0x02,0x04,0x02,0x01,0x11,0x0E}, /* 3 */
  {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}, /* 4 */
  {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}, /* 5 */
  {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E}, /* 6 */
  {0x1F,0x01,0x02,0x04,0x08,0x08,0x08}, /* 7 */
  {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}, /* 8 */
  {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C}, /* 9 */
  {0x00,0x0C,0x0C,0x00,0x0C,0x0C,0x00}, /* : */
  {0x00,0x0C,0x0C,0x00,0x0C,0x04,0x08}, /* ; */
  {0x02,0x04,0x08,0x10,0x08,0x04,0x02}, /* < */
  {0x00,0x00,0x1F,0x00,0x1F,0x00,0x00}, /* = */
  {0x08,0x04,0x02,0x01,0x02,0x04,0x08}, /* > */
  {0x0E,0x11,0x01,0x02,0x04,0x00,0x04}, /* ? */
  {0x0E,0x11,0x17,0x15,0x17,0x10,0x0E}, /* at */
  {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}, /* A */
  {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}, /* B */
  {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}, /* C */
  {0x1C,0x12,0x11,0x11,0x11,0x12,0x1C}, /* D */
  {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}, /* E */
  {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}, /* F */
  {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}, /* G */
  {0x11,0x11,0x11,0x1F,0x11,0x11,0x11}, /* H */
  {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}, /* I */
  {0x07,0x02,0x02,0x02,0x02,0x12,0x0C}, /* J */
  {0x11,0x12,0x14,0x18,0x14,0x12,0x11}, /* K */
  {0x10,0x10,0x10,0x10,0x10,0x10,0x1F}, /* L */
  {0x11,0x1B,0x15,0x15,0x11,0x11,0x11}, /* M */
  {0x11,0x11,0x19,0x15,0x13,0x11,0x11}, /* N */
  {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}, /* O */
  {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}, /* P */
  {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}, /* Q */
  {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}, /* R */
  {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}, /* S */
  {0x1F,0x04,0x04,0x04,0x04,0x04,0x04}, /* T */
  {0x11,0x11,0x11,0x11,0x11,0x11,0x0E}, /* U */
  {0x11,0x11,0x11,0x11,0x11,0x0A,0x04}, /* V */
  {0x11,0x11,0x11,0x15,0x15,0x1B,0x11}, /* W */
  {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}, /* X */
  {0x11,0x11,0x0A,0x04,0x04,0x04,0x04}, /* Y */
  {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}, /* Z */
  {0x0E,0x08,0x08,0x08,0x08,0x08,0x0E}, /* [ */
  {0x10,0x10,0x08,0x04,0x02,0x01,0x01}, /* backslash */
  {0x0E,0x02,0x02,0x02,0x02,0x02,0x0E}, /* ] */
  {0x04,0x0A,0x11,0x00,0x00,0x00,0x00}, /* caret */
  {0x00,0x00,0x00,0x00,0x00,0x00,0x1F}, /* underscore */
  {0x04,0x04,0x00,0x00,0x00,0x00,0x00}, /* grave */
  {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}, /* a */
  {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}, /* b */
  {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}, /* c */
  {0x1C,0x12,0x11,0x11,0x11,0x12,0x1C}, /* d */
  {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}, /* e */
  {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}, /* f */
  {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}, /* g */
  {0x11,0x11,0x11,0x1F,0x11,0x11,0x11}, /* h */
  {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}, /* i */
  {0x07,0x02,0x02,0x02,0x02,0x12,0x0C}, /* j */
  {0x11,0x12,0x14,0x18,0x14,0x12,0x11}, /* k */
  {0x10,0x10,0x10,0x10,0x10,0x10,0x1F}, /* l */
  {0x11,0x1B,0x15,0x15,0x11,0x11,0x11}, /* m */
  {0x11,0x11,0x19,0x15,0x13,0x11,0x11}, /* n */
  {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}, /* o */
  {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}, /* p */
  {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}, /* q */
  {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}, /* r */
  {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}, /* s */
  {0x1F,0x04,0x04,0x04,0x04,0x04,0x04}, /* t */
  {0x11,0x11,0x11,0x11,0x11,0x11,0x0E}, /* u */
  {0x11,0x11,0x11,0x11,0x11,0x0A,0x04}, /* v */
  {0x11,0x11,0x11,0x15,0x15,0x1B,0x11}, /* w */
  {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}, /* x */
  {0x11,0x11,0x0A,0x04,0x04,0x04,0x04}, /* y */
  {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}, /* z */
  {0x02,0x04,0x04,0x08,0x04,0x04,0x02}, /* { */
  {0x04,0x04,0x04,0x04,0x04,0x04,0x04}, /* pipe */
  {0x08,0x04,0x04,0x02,0x04,0x04,0x08}, /* } */
  {0x00,0x00,0x08,0x15,0x02,0x00,0x00}, /* tilde */
};

static u32 *FB;
static long FW, FH, FSTRIDE;
static int FMT = -1;   /* 0 = R,G,B,X   1 = B,G,R,X   -1 = unknown */
static int DRY;        /* layout pass: measure only, draw nothing */

static u32 px(int r, int g, int b)
{
  if (FMT == 0) return (u32)r | ((u32)g << 8) | ((u32)b << 16) | 0xFF000000u;
  if (FMT == 1) return (u32)b | ((u32)g << 8) | ((u32)r << 16) | 0xFF000000u;
  if (r == g && g == b) return (u32)r | ((u32)g << 8) | ((u32)r << 16) | 0xFF000000u;
  return 0;
}

static void rect(long x, long y, long w, long h, int r, int g, int b)
{
  u32 c = px(r, g, b);
  long yy, xx;
  if (DRY) return;
  if (x < 0) { w += x; x = 0; }
  if (y < 0) { h += y; y = 0; }
  if (x + w > FW) w = FW - x;
  if (y + h > FH) h = FH - y;
  if (w <= 0 || h <= 0) return;
  for (yy = y; yy < y + h; yy++) {
    u32 *row = FB + (u64)yy * (u64)FSTRIDE;
    for (xx = x; xx < x + w; xx++) row[xx] = c;
  }
}

static long glyph(long ch, long x, long y, long s, int r, int g, int b)
{
  const u8 *gl;
  long row, col, dy, dx;
  u32 c = px(r, g, b);
  if (DRY) return 6 * s;
  if (ch < 0x20 || ch > 0x7E) ch = '?';
  gl = FONT[ch - 0x20];
  for (row = 0; row < 7; row++) {
    u8 bits = gl[row];
    if (!bits) continue;
    for (col = 0; col < 5; col++) {
      if (!(bits & (u8)(0x10 >> col))) continue;
      for (dy = 0; dy < s; dy++) {
        long yy = y + row * s + dy;
        if (yy < 0 || yy >= FH) continue;
        for (dx = 0; dx < s; dx++) {
          long xx = x + col * s + dx;
          if (xx < 0 || xx >= FW) continue;
          FB[(u64)yy * (u64)FSTRIDE + (u64)xx] = c;
        }
      }
    }
  }
  return 6 * s;
}

static long text(long x, long y, long s, int r, int g, int b, const char *t)
{
  while (*t) x += glyph((u8)*t++, x, y, s, r, g, b);
  return x;
}

static long textn(long x, long y, long s, int r, int g, int b,
                  const char *t, long maxpx)
{
  long start = x;
  while (*t) {
    if (x + 6 * s > start + maxpx) break;
    x += glyph((u8)*t++, x, y, s, r, g, b);
  }
  return x;
}

#ifdef HOST
static void dump_ppm(const char *path)
{
  long fd = (long)open(path, O_WRONLY | O_CREAT | O_TRUNC | O_BINARY, 0644);
  char hdr[64];
  char *o = hdr;
  long x, y;
  if (fd < 0) return;
  o = app(o, "P6\n");
  o = appu(o, (u64)FW, 0);
  o = app(o, " ");
  o = appu(o, (u64)FH, 0);
  o = app(o, "\n255\n");
  write((int)fd, hdr, (size_t)(o - hdr));
  for (y = 0; y < FH; y++) {
    for (x = 0; x < FW; x++) {
      u32 v = FB[(u64)y * (u64)FSTRIDE + (u64)x];
      u8 rgb[3];
      if (FMT == 0) { rgb[0] = (u8)(v & 0xFF); rgb[1] = (u8)((v >> 8) & 0xFF); rgb[2] = (u8)((v >> 16) & 0xFF); }
      else { rgb[2] = (u8)(v & 0xFF); rgb[1] = (u8)((v >> 8) & 0xFF); rgb[0] = (u8)((v >> 16) & 0xFF); }
      write((int)fd, rgb, 3);
    }
  }
  close((int)fd);
}
#endif

/* ---- info gathering ------------------------------------------------- */

static char fb_model[96];
static char fb_kernel[96];
static char fb_cpu[64];
static char fb_mem[32];
static char fb_parts[10][64];
static int  fb_nparts;
static char fb_dev[24];
static char fb_disp[48];

static void trim(char *s)
{
  long n = slen(s);
  while (n > 0 && (s[n - 1] == 10 || s[n - 1] == 13 || s[n - 1] == 32)) s[--n] = 0;
}

static void load_model(void)
{
  char b[128];
  fb_model[0] = 0;
  if (slurp("/proc/device-tree/model", b, sizeof b) > 0) {
    trim(b);
    if (b[0]) { zcpy(fb_model, b, (u64)slen(b) + 1); return; }
  }
  zcpy(fb_model, "unknown", 8);
}

static void load_kernel(void)
{
  char b[512], *p, *q;
  fb_kernel[0] = 0;
  if (slurp("/proc/version", b, sizeof b) <= 0) return;
  for (p = b; *p; p++) {
    if (p[0] == 'v' && p[1] == 'e' && p[2] == 'r' && p[3] == 's' && p[4] == 'i') {
      p += 6;
      while (*p == ' ') p++;
      q = p;
      while (*q && *q != ' ' && *q != 10) q++;
      *q = 0;
      zcpy(fb_kernel, p, (u64)slen(p) + 1);
      return;
    }
  }
}

static void load_cpu(void)
{
  char b[8192], *p;
  long n = slurp("/proc/cpuinfo", b, sizeof b), cores = 0;
  fb_cpu[0] = 0;
  if (n <= 0) return;
  for (p = b; *p; p++) {
    if (p[0] == 'p' && p[1] == 'r' && p[2] == 'o' && p[3] == 'c' && p[4] == 'e' &&
        p[5] == 's' && p[6] == 's' && p[7] == 'o' && p[8] == 'r') cores++;
  }
  {
    char *o = fb_cpu;
    o = app(o, "aarch64  ");
    o = appu(o, (u64)cores, 0);
    o = app(o, " cpus");
    *o = 0;
  }
}

static void load_mem(void)
{
  char b[2048], *p;
  fb_mem[0] = 0;
  if (slurp("/proc/meminfo", b, sizeof b) <= 0) return;
  for (p = b; *p; p++) {
    if (p[0] == 'M' && p[1] == 'e' && p[2] == 'm' && p[3] == 'T') {
      while (*p && *p != ':') p++;
      if (*p == ':') p++;
      while (*p == ' ') p++;
      {
        u64 kb = 0;
        char *o = fb_mem;
        while (*p >= '0' && *p <= '9') { kb = kb * 10 + (u64)(*p - '0'); p++; }
        o = appu(o, kb / 1024, 0);
        o = app(o, " MB");
        *o = 0;
      }
      return;
    }
  }
}

static void load_parts(void)
{
  char b[4096], *p;
  long n = slurp("/proc/partitions", b, sizeof b), line = 0;
  fb_nparts = 0;
  if (n <= 0) return;
  p = b;
  while (*p && fb_nparts < 10) {
    char *e = p, *q, *o;
    while (*e && *e != 10) e++;
    if (*e == 10) *e = 0;
    if (line >= 2 && p[0]) {
      q = p;
      while (*q == ' ') q++;
      o = fb_parts[fb_nparts];
      while (*q && *q != ' ') { *o++ = *q++; }
      *o++ = ':';
      while (*q == ' ') q++;
      while (*q && *q != ' ') { *o++ = *q++; }
      while (*q == ' ') q++;
      while (*q && *q != ' ') q++;
      while (*q == ' ') q++;
      *o++ = ' ';
      while (*q && o < fb_parts[fb_nparts] + 60) *o++ = *q++;
      *o = 0;
      fb_nparts++;
    }
    line++;
    if (!*e) break;
    p = e + 1;
  }
}

static void load_mounts(void)
{
  char b[1024], *p;
  fb_dev[0] = 0;
  if (slurp("/proc/mounts", b, sizeof b) <= 0) return;
  for (p = b; *p; p++) {
    if (p[0] == 'd' && p[1] == 'e' && p[2] == 'v' && p[3] == 't' && p[4] == 'm') {
      zcpy(fb_dev, "devtmpfs (kernel)", 18);
      return;
    }
  }
  zcpy(fb_dev, "static nodes", 13);
}

/* ---- userland log tail ---------------------------------------------- */

#define NLOG 20
static char fb_log[NLOG][80];
static int  fb_nlog;

static void load_log(void)
{
  static char buf[6144];
  long n = slurp("/run/init.log", buf, sizeof buf), i, start, lines;
  fb_nlog = 0;
  if (n <= 0) return;
  /* count lines */
  lines = 0;
  for (i = 0; i < n; i++) if (buf[i] == 10) lines++;
  if (n > 0 && buf[n - 1] != 10) lines++;
  start = 0;
  if (lines > NLOG) {
    long skip = lines - NLOG;
    for (i = 0; i < n && skip > 0; i++) if (buf[i] == 10) skip--;
    start = i;
  }
  i = start;
  while (i < n && fb_nlog < NLOG) {
    long e2 = i, o = 0;
    while (e2 < n && buf[e2] != 10) e2++;
    while (i < e2 && o < 78) fb_log[fb_nlog][o++] = buf[i++];
    fb_log[fb_nlog][o] = 0;
    if (o) fb_nlog++;
    i = e2 + 1;
  }
}

/* ---- screen --------------------------------------------------------- */

static long S = 3, MARGIN = 24, DYN_Y, LOG_Y;

static long draw_header(long y)
{
  long th = 7 * (S * 2);
  long block = y + th + MARGIN * 2 + S * 6;
  char b[16], *o = b;
  long tw;

  rect(0, y, FW, block - y, 0x08, 0x10, 0x18);
  rect(0, block, FW, S, 0x2F, 0xD0, 0xFF);
  text(MARGIN, y + MARGIN, S * 2, 0x2F, 0xD0, 0xFF, "A54X LINUX");
  text(MARGIN, y + MARGIN + th + S * 2, S, 0x9A, 0xA4, 0xAE,
       "userland owns this panel");
  o = app(o, "PID 1");
  *o = 0;
  tw = slen(b) * 6 * S;
  text(FW - MARGIN - tw, y + MARGIN + th - 7 * S, S, 0x2F, 0xD0, 0xFF, b);
  return block;
}

static void row(long y, const char *key, const char *val)
{
  long kw = 10 * 6 * S;
  text(MARGIN, y, S, 0x5A, 0x64, 0x70, key);
  textn(MARGIN + kw, y, S, 0xE6, 0xEC, 0xF2, val, FW - MARGIN * 2 - kw);
}

static void rule(long y)
{
  rect(MARGIN, y, FW - MARGIN * 2, S, 0x2A, 0x32, 0x3C);
}

static long draw_body(long y)
{
  int i;

  y += MARGIN * 2;
  row(y, "kernel", fb_kernel);            y += 9 * S;
  row(y, "model", fb_model);              y += 9 * S;
  row(y, "cpu", fb_cpu);                  y += 9 * S;
  row(y, "memory", fb_mem);               y += 9 * S;
  row(y, "display", fb_disp);             y += 13 * S;

  rule(y);
  y += S * 4;
  text(MARGIN, y, S, 0x2F, 0xD0, 0xFF, "BLOCK DEVICES");
  y += 9 * S;
  if (fb_nparts == 0) {
    text(MARGIN, y, S, 0x9A, 0xA4, 0xAE, "(none visible from userland)");
    y += 9 * S;
  } else {
    for (i = 0; i < fb_nparts && i < 9; i++) {
      textn(MARGIN, y, S, 0xE6, 0xEC, 0xF2, fb_parts[i], FW - MARGIN * 2);
      y += 8 * S;
    }
  }
  y += 5 * S;

  rule(y);
  y += S * 4;
  text(MARGIN, y, S, 0x2F, 0xD0, 0xFF, "MOUNTS");
  y += 9 * S;
  text(MARGIN, y, S, 0xE6, 0xEC, 0xF2, "/        rootfs (ramfs, 2 MiB initramfs)");
  y += 8 * S;
  {
    char b[64], *o = b;
    o = app(o, "/dev     ");
    o = app(o, fb_dev);
    *o = 0;
    textn(MARGIN, y, S, 0xE6, 0xEC, 0xF2, b, FW - MARGIN * 2);
    y += 8 * S;
  }
  text(MARGIN, y, S, 0x9A, 0xA4, 0xAE, "/proc /sys  mounted by /init");
  y += 13 * S;

  rule(y);
  DYN_Y = y + S * 5;
  y = DYN_Y + 8 * S;
  rule(y);
  LOG_Y = y + S * 4;
  return LOG_Y;
}

static void draw_footer(const char *spin)
{
  long y = FH - MARGIN - 8 * S;
  char b[80], *o = b;
  rect(0, FH - MARGIN * 2 - 10 * S, FW, MARGIN * 2 + 10 * S, 0x08, 0x10, 0x18);
  rect(0, FH - MARGIN * 2 - 10 * S, FW, S, 0x2F, 0xD0, 0xFF);
  o = app(o, spin);
  o = app(o, "  usermode alive, drawing these pixels");
  *o = 0;
  textn(MARGIN, y, S, 0xE6, 0xEC, 0xF2, b, FW - MARGIN * 2);
}

static void draw_uptime(void)
{
  char b[64], *o;
  long fd, n;
  u64 secs = 0;

  if (DYN_Y + 7 * S > FH - MARGIN * 3 - 10 * S) return;
  fd = f_open_ro("/proc/uptime");
  if (fd >= 0) {
    n = f_read(fd, b, 63);
    f_close(fd);
    if (n > 0) {
      char *p = b;
      b[n] = 0;
      while (*p >= '0' && *p <= '9') { secs = secs * 10 + (u64)(*p - '0'); p++; }
    }
  }
  o = b;
  o = app(o, "uptime   ");
  o = appu(o, secs, 0);
  o = app(o, " s since PID 1");
  *o = 0;
  if (!DRY) rect(0, DYN_Y - 3 * S, FW, 10 * S, 0x00, 0x00, 0x00);
  text(MARGIN, DYN_Y, S, 0xFF, 0xFF, 0xFF, b);
}

static long draw_log(long y)
{
  long s = S - 1, i;
  char b[64], *o = b;
  if (s < 1) s = 1;
  o = app(o, "USERLAND LOG    /run/init.log");
  *o = 0;
  text(MARGIN, y, s, 0x2F, 0xD0, 0xFF, b);
  y += 10 * s;
  if (fb_nlog == 0) {
    text(MARGIN, y, s, 0x50, 0x5A, 0x64, "(no log captured)");
    return y + 8 * s;
  }
  for (i = 0; i < fb_nlog; i++) {
    if (y + 7 * s > FH - MARGIN * 2 - 10 * S) break;
    textn(MARGIN, y, s, 0xB4, 0xBE, 0xC8, fb_log[i], FW - MARGIN * 2);
    y += 8 * s;
  }
  return y;
}

/* a54xfb=<hex addr>,<w>,<h>,<stride>,<fmt> from the firmware cmdline */
static u64  g_fb_addr;
static long g_fb_len;

static int parse_fb(void)
{
  char b[2048], *p;
  if (slurp("/proc/cmdline", b, sizeof b) <= 0) return 0;
  for (p = b; *p; p++) {
    if (p[0] == 'a' && p[1] == '5' && p[2] == '4' && p[3] == 'x' &&
        p[4] == 'f' && p[5] == 'b' && p[6] == '=') {
      u64 v;
      int field = 0;
      p += 7;
      for (;;) {
        v = 0;
        if (field == 0) {
          if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) p += 2;
          for (;;) {
            u8 c = (u8)*p;
            if (c >= '0' && c <= '9') v = v * 16 + (u64)(c - '0');
            else if (c >= 'a' && c <= 'f') v = v * 16 + (u64)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v = v * 16 + (u64)(c - 'A' + 10);
            else break;
            p++;
          }
        } else {
          while (*p >= '0' && *p <= '9') { v = v * 10 + (u64)(*p - '0'); p++; }
        }
        if (field == 0) g_fb_addr = v;
        else if (field == 1) FW = (long)v;
        else if (field == 2) FH = (long)v;
        else if (field == 3) FSTRIDE = (long)v;
        else if (field == 4) FMT = (int)v;
        field++;
        if (field > 4) break;
        if (*p == ',') { p++; continue; }
        break;
      }
      return (field >= 4 && FW > 0 && FH > 0 && g_fb_addr != 0);
    }
  }
  return 0;
}

static void report(const char *what, u64 a, u64 b)
{
  char s[128], *o = s;
  o = app(o, "FBDRAW ");
  o = app(o, what);
  o = app(o, " 0x");
  o = apphex(o, a);
  o = app(o, " 0x");
  o = apphex(o, b);
  o = app(o, "\n");
  *o = 0;
  kmsg(s);
}

static int start_fb(void)
{
  long fd;
  u64 off, extra;
  u32 *map;
  char s[160], *o;

  if (!parse_fb()) {
    kmsg("FBDRAW no a54xfb= token in /proc/cmdline\n");
    return 0;
  }
  o = s;
  o = app(o, "FBDRAW fb=0x");
  o = apphex(o, g_fb_addr);
  o = app(o, " w=");
  o = appu(o, (u64)FW, 0);
  o = app(o, " h=");
  o = appu(o, (u64)FH, 0);
  o = app(o, " stride=");
  o = appu(o, (u64)FSTRIDE, 0);
  o = app(o, " fmt=");
  o = appu(o, (u64)(FMT + 1), 0);
  o = app(o, "\n");
  *o = 0;
  kmsg(s);

  if (FW < 240 || FH < 320 || FSTRIDE < FW) {
    kmsg("FBDRAW geometry rejected\n");
    return 0;
  }
  g_fb_len = (long)((u64)FSTRIDE * (u64)FH * 4u);
  off = g_fb_addr & 0xFFFULL;
  extra = off + (u64)g_fb_len;
  /* /dev/mem is the direct route: the token names the bytes. */
  fd = f_open_rw("/dev/mem");
  if (fd >= 0) {
    map = map_phys(fd, extra, g_fb_addr & ~0xFFFULL);
    f_close(fd);
    if ((long)map >= 0) {
      FB = (u32 *)((u8 *)map + off);
      kmsg("FBDRAW via dev/mem\n");
      return 1;
    }
    report("mmap failed rc=", (u64)(-(long)map), g_fb_addr);
  } else {
    report("no /dev/mem rc=", (u64)(-fd), 0);
  }

  /* v13.69 fallback: simple-framebuffer's node maps the same memory and
     needs no physical address at all. */
  fd = f_open_rw("/dev/fb0");
  if (fd < 0) {
    report("no /dev/fb0 rc=", (u64)(-fd), 0);
    return 0;
  }
  map = map_phys(fd, (u64)g_fb_len, 0);
  f_close(fd);
  if ((long)map < 0) {
    report("fb0 mmap failed rc=", (u64)(-(long)map), 0);
    return 0;
  }
  FB = map;
  kmsg("FBDRAW via dev/fb0\n");
  return 1;
}

static void paint(void)
{
  static const char spin[5] = "|/-\\";
  long i;
  char one[2];

  if (FW >= 1000) S = 4;
  else if (FW >= 600) S = 2;
  else S = 1;
  MARGIN = 8 * S;

  {
    long top, total;
    DRY = 1;
    total = draw_log(draw_body(draw_header(MARGIN)));
    DRY = 0;
    top = MARGIN;
    if (total < FH - MARGIN) top = MARGIN + (FH - MARGIN - total) / 2;
    rect(0, 0, FW, FH, 0x00, 0x00, 0x00);
    total = draw_body(draw_header(top));
    draw_log(total);
  }
  draw_footer("*");
  draw_uptime();
  for (i = 0;; i++) {
    nap_ms(1000);
    one[0] = spin[i & 3];
    one[1] = 0;
    draw_footer(one);
    draw_uptime();
  }
}

static void describe_geometry(void)
{
  char disp[48], *o = disp;
  o = appu(o, (u64)FW, 0);
  o = app(o, "x");
  o = appu(o, (u64)FH, 0);
  o = app(o, " 32bpp linear fb");
  *o = 0;
  zcpy(fb_disp, disp, (u64)(o - disp) + 1);
}

#ifndef FBTEXT_LIBRARY
#ifndef HOST
__attribute__((used, noreturn)) void fbtext_main(void)
{
  if (start_fb()) {
    load_model();
    load_kernel();
    load_cpu();
    load_mem();
    load_parts();
    load_mounts();
    load_log();
    describe_geometry();
    paint();
  }
  for (;;) nap_ms(60000);
}

__asm__(".global _start\n"
        "_start:\n"
        "mov x29, #0\n"
        "mov x30, #0\n"
        "bl fbtext_main\n"
        "mov x0, #0\n"
        "mov x8, #94\n"
        "svc #0\n");
#else
int main(int argc, char **argv)
{
  long i, m, top, total;

  FW = 1080; FH = 2340; FSTRIDE = 1080; FMT = 1;
  g_fb_addr = 0x9F000000ULL;
  FB = (u32 *)calloc((size_t)(FSTRIDE * FH), 4);
  if (!FB) return 1;
  zcpy(fb_model, "Samsung Galaxy A54 5G (SM-A546B)", 33);
  zcpy(fb_kernel, "5.15.180-android13-3-32001549", 30);
  zcpy(fb_cpu, "aarch64  8 cpus", 16);
  zcpy(fb_mem, "3721 MB", 8);
  zcpy(fb_dev, "devtmpfs (kernel)", 18);
  zcpy(fb_parts[0], "8:0 ram0", 9);
  zcpy(fb_parts[1], "8:1 ram1", 9);
  zcpy(fb_parts[2], "179:0 mmcblk0 30777344", 22);
  zcpy(fb_parts[3], "179:1 mmcblk0p1 204800", 22);
  fb_nparts = 4;
  zcpy(fb_log[0], "A54X INIT-0 pid 1 running", 26);
  zcpy(fb_log[1], "A54X INIT-1 mounts ok", 23);
  zcpy(fb_log[2], "A54X INIT-2 rootfs ramfs devtmpfs", 34);
  zcpy(fb_log[3], "A54X INIT-3 /dev/kmsg present", 30);
  zcpy(fb_log[4], "A54X INIT-4 cpu online c0..c7", 30);
  zcpy(fb_log[5], "A54X INIT-9 dmesg tail follows", 31);
  zcpy(fb_log[6], "A54X [ 0.000000] Booting Linux on physical", 43);
  zcpy(fb_log[7], "A54X [ 0.512001] smp: Bringing up 8 cpus", 39);
  fb_nlog = 8;
  describe_geometry();
  S = 4; MARGIN = 8 * S;
  DRY = 1;
  total = draw_log(draw_body(draw_header(MARGIN)));
  DRY = 0;
  top = MARGIN;
  if (total < FH - MARGIN) top = MARGIN + (FH - MARGIN - total) / 2;
  rect(0, 0, FW, FH, 0, 0, 0);
  total = draw_body(draw_header(top));
  draw_log(total);
  draw_footer("*");
  m = 42;
  {
    char b[64], *o = b;
    o = app(o, "uptime   ");
    o = appu(o, (u64)m, 0);
    o = app(o, " s since PID 1");
    *o = 0;
    rect(0, DYN_Y - 3 * S, FW, 10 * S, 0, 0, 0);
    text(MARGIN, DYN_Y, S, 0xFF, 0xFF, 0xFF, b);
  }
  (void)i;
  dump_ppm(argc > 1 ? argv[1] : "fbtext.ppm");
  return 0;
}
#endif
#endif /* FBTEXT_LIBRARY */
