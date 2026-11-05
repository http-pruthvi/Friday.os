#ifndef ULIB_H
#define ULIB_H
typedef unsigned long u64;

enum { SYS_WRITE = 1, SYS_EXIT = 2, SYS_SLEEP = 3, SYS_TICKS = 4, SYS_YIELD = 5, SYS_GETPID = 6 };

static inline long syscall3(long n, long a, long b, long c) {
    long r;
    __asm__ volatile ("int $0x80" : "=a"(r) : "a"(n), "D"(a), "S"(b), "d"(c) : "memory");
    return r;
}

static inline unsigned long ustrlen(const char *s) { unsigned long n = 0; while (s[n]) n++; return n; }
static inline long write(const char *s) { return syscall3(SYS_WRITE, 1, (long)s, (long)ustrlen(s)); }
static inline void exit(int code) { syscall3(SYS_EXIT, code, 0, 0); for (;;) {} }
static inline void sleep_ms(u64 ms) { syscall3(SYS_SLEEP, (long)ms, 0, 0); }
static inline u64 ticks(void) { return (u64)syscall3(SYS_TICKS, 0, 0, 0); }
static inline long getpid(void) { return syscall3(SYS_GETPID, 0, 0, 0); }

/* write "<prefix><number>\n" */
static inline void write_num(const char *prefix, u64 v) {
    char buf[64];
    int i = 0;
    for (; prefix[i] && i < 40; i++) buf[i] = prefix[i];
    char tmp[24]; int t = 0;
    do { tmp[t++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (t) buf[i++] = tmp[--t];
    buf[i++] = '\n'; buf[i] = 0;
    write(buf);
}
#endif
