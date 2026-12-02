// A54x: first userspace process after the UEFI -> Linux handoff.
// Freestanding, no libc: only the syscalls needed to prove userspace runs.
// Build: aarch64-none-linux-gnu-gcc -static -nostdlib -O2 -o init init.c
typedef unsigned long u64;

static inline long sc0(long n) {
  register long x0 __asm__("x0") = 0;
  register long x8 __asm__("x8") = n;
  __asm__ volatile ("svc #0" : "+r"(x0) : "r"(x8) : "memory", "cc");
  return x0;
}
static inline long sc1(long n, long a) {
  register long x0 __asm__("x0") = a;
  register long x8 __asm__("x8") = n;
  __asm__ volatile ("svc #0" : "+r"(x0) : "r"(x8) : "memory", "cc");
  return x0;
}
static inline long sc2(long n, long a, long b) {
  register long x0 __asm__("x0") = a;
  register long x1 __asm__("x1") = b;
  register long x8 __asm__("x8") = n;
  __asm__ volatile ("svc #0" : "+r"(x0) : "r"(x1), "r"(x8) : "memory", "cc");
  return x0;
}
static inline long sc3(long n, long a, long b, long c) {
  register long x0 __asm__("x0") = a;
  register long x1 __asm__("x1") = b;
  register long x2 __asm__("x2") = c;
  register long x8 __asm__("x8") = n;
  __asm__ volatile ("svc #0" : "+r"(x0) : "r"(x1), "r"(x2), "r"(x8) : "memory", "cc");
  return x0;
}
static inline long sc4(long n, long a, long b, long c, long d) {
  register long x0 __asm__("x0") = a;
  register long x1 __asm__("x1") = b;
  register long x2 __asm__("x2") = c;
  register long x3 __asm__("x3") = d;
  register long x8 __asm__("x8") = n;
  __asm__ volatile ("svc #0" : "+r"(x0) : "r"(x1), "r"(x2), "r"(x3), "r"(x8) : "memory", "cc");
  return x0;
}
static inline long sc5(long n, long a, long b, long c, long d, long e) {
  register long x0 __asm__("x0") = a;
  register long x1 __asm__("x1") = b;
  register long x2 __asm__("x2") = c;
  register long x3 __asm__("x3") = d;
  register long x4 __asm__("x4") = e;
  register long x8 __asm__("x8") = n;
  __asm__ volatile ("svc #0" : "+r"(x0) : "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x8) : "memory", "cc");
  return x0;
}

#define NR_WRITE 64
#define NR_OPENAT 56
#define NR_MOUNT 40
#define NR_NANOSLEEP 101
#define NR_REBOOT 142

static long slen(const char *s) { long n = 0; while (s[n]) n++; return n; }
static void puts1(const char *s) { sc3(NR_WRITE, 1, (long)s, slen(s)); }
static void puts2(const char *s) { sc3(NR_WRITE, 2, (long)s, slen(s)); }
static void putu(const char *tag, unsigned long v) {
  char b[32]; int i = 31; b[i] = 0;
  if (v == 0) b[--i] = '0';
  while (v) { b[--i] = (char)('0' + (v % 10)); v /= 10; }
  puts1(tag); puts1(&b[i]); puts1("\n");
}
static void mount_at(const char *src, const char *dst, const char *type) {
  long r = sc5(NR_MOUNT, (long)src, (long)dst, (long)type, 0, 0);
  puts1("A54X-INIT-MOUNT "); puts1(dst); putu(" rc=", (unsigned long)r);
}
static void sleep_sec(long s) {
  long ts[2]; ts[0] = s; ts[1] = 0;
  sc2(NR_NANOSLEEP, (long)ts, 0);
}

__attribute__((used, noreturn)) void init_main(void) {
  long kmsg;
  puts1("A54X-INIT-1 userspace entered\n");
  kmsg = sc4(NR_OPENAT, -100, (long)"/dev/kmsg", 1, 0);
  if (kmsg >= 0) {
    sc3(NR_WRITE, kmsg, (long)"A54X-INIT-1 userspace entered\n", 30);
    puts1("A54X-INIT-2 /dev/kmsg opened\n");
  } else {
    putu("A54X-INIT-2 no /dev/kmsg rc=", (unsigned long)kmsg);
  }
  mount_at("proc", "/proc", "proc");
  mount_at("sysfs", "/sys", "sysfs");
  mount_at("devtmpfs", "/dev", "devtmpfs");
  puts1("A54X-INIT-3 mounts attempted\n");
  for (int i = 1; i <= 30; i++) {
    putu("A54X-INIT-HB ", (unsigned long)i);
    sleep_sec(5);
  }
  puts1("A54X-INIT-OK userspace alive, idling\n");
  for (;;) sleep_sec(60);
}

__asm__(".global _start\n"
        "_start:\n"
        "mov x29, #0\n"
        "mov x30, #0\n"
        "bl init_main\n"
        "mov x0, #0\n"
        "mov x8, #94\n"
        "svc #0\n");