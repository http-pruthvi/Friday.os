#include "kernel.h"
#include <stdarg.h>

size_t kstrlen(const char *s) { size_t n = 0; while (s[n]) n++; return n; }

int kstrcmp(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return (uint8_t)*a - (uint8_t)*b;
}

int kstrncmp(const char *a, const char *b, size_t n) {
    for (; n; n--, a++, b++) {
        if (*a != *b) return (uint8_t)*a - (uint8_t)*b;
        if (!*a) return 0;
    }
    return 0;
}

void kstrcpy_n(char *d, const char *s, size_t n) {
    size_t i = 0;
    if (!n) return;
    for (; i + 1 < n && s[i]; i++) d[i] = s[i];
    d[i] = 0;
}

int ksnprintf(char *buf, size_t n, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    size_t pos = 0;
#define PUT(c) do { if (pos + 1 < n) buf[pos] = (c); pos++; } while (0)
    for (; *fmt; fmt++) {
        if (*fmt != '%') { PUT(*fmt); continue; }
        fmt++;
        bool zero = false; int width = 0; bool lng = false;
        if (*fmt == '0') { zero = true; fmt++; }
        while (*fmt >= '0' && *fmt <= '9') { width = width * 10 + (*fmt - '0'); fmt++; }
        if (*fmt == 'l') { lng = true; fmt++; }
        switch (*fmt) {
        case 's': { const char *s = va_arg(ap, const char *); if (!s) s = "(null)"; while (*s) PUT(*s++); break; }
        case 'c': PUT((char)va_arg(ap, int)); break;
        case '%': PUT('%'); break;
        case 'd': case 'u': case 'x': {
            uint64_t v; bool neg = false;
            if (*fmt == 'd') {
                int64_t sv = lng ? va_arg(ap, long) : va_arg(ap, int);
                if (sv < 0) { neg = true; v = (uint64_t)(-sv); } else v = (uint64_t)sv;
            } else {
                v = lng ? va_arg(ap, unsigned long) : va_arg(ap, unsigned int);
            }
            uint64_t base = (*fmt == 'x') ? 16 : 10;
            char tmp[24]; int len = 0;
            do { tmp[len++] = "0123456789abcdef"[v % base]; v /= base; } while (v);
            int total = len + (neg ? 1 : 0);
            if (neg && zero) { PUT('-'); neg = false; }
            for (int i = total; i < width; i++) PUT(zero ? '0' : ' ');
            if (neg) PUT('-');
            while (len) PUT(tmp[--len]);
            break;
        }
        default: PUT('?');
        }
    }
#undef PUT
    if (n) buf[pos < n ? pos : n - 1] = 0;
    va_end(ap);
    return (int)pos;
}

/* ---------------- RTC ---------------- */
static uint8_t cmos(uint8_t r) { outb(0x70, r); io_wait(); return inb(0x71); }

void rtc_get(int *h, int *m, int *s) {
    for (int i = 0; i < 10000 && (cmos(0x0A) & 0x80); i++) {}
    uint8_t sec = cmos(0x00), min = cmos(0x02), hr = cmos(0x04), b = cmos(0x0B);
    if (!(b & 0x04)) {                     /* BCD -> binary */
        sec = (sec & 0x0F) + (sec >> 4) * 10;
        min = (min & 0x0F) + (min >> 4) * 10;
        hr  = ((hr & 0x0F) + (((hr & 0x70) >> 4) * 10)) | (hr & 0x80);
    }
    if (!(b & 0x02) && (hr & 0x80)) hr = ((hr & 0x7F) + 12) % 24;
    *h = hr; *m = min; *s = sec;
}

void rtc_date(int *y, int *mo, int *d) {
    uint8_t day = cmos(0x07), mon = cmos(0x08), yr = cmos(0x09), b = cmos(0x0B);
    if (!(b & 0x04)) {
        day = (day & 0x0F) + (day >> 4) * 10;
        mon = (mon & 0x0F) + (mon >> 4) * 10;
        yr  = (yr  & 0x0F) + (yr  >> 4) * 10;
    }
    *y = 2000 + yr; *mo = mon; *d = day;
}

/* ---------------- power ---------------- */
void power_reboot(void) {
    for (int i = 0; i < 100000 && (inb(0x64) & 0x02); i++) {}
    outb(0x64, 0xFE);                      /* pulse CPU reset line */
    for (;;) __asm__ volatile ("cli; hlt");
}

void power_shutdown(void) {
    outw(0x604, 0x2000);                   /* QEMU (q35) */
    outw(0xB004, 0x2000);                  /* older QEMU / Bochs */
    outw(0x4004, 0x3400);                  /* VirtualBox */
    for (;;) __asm__ volatile ("cli; hlt");
}
