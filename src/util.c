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
#define PUT(c) do { char pc_ = (c); if (pos + 1 < n) buf[pos] = pc_; pos++; } while (0)     /* (c) must be evaluated even when the buffer is full: PUT(*s++) */
    for (; *fmt; fmt++) {
        if (*fmt != '%') { PUT(*fmt); continue; }
        fmt++;
        bool zero = false, left = false; int width = 0; bool lng = false;
        if (*fmt == '-') { left = true; fmt++; }                         /* left-justify (pads on the right) */
        if (*fmt == '0') { zero = true; fmt++; }
        while (*fmt >= '0' && *fmt <= '9') { width = width * 10 + (*fmt - '0'); fmt++; }
        if (*fmt == 'l') { lng = true; fmt++; }
        switch (*fmt) {
        case 's': {
            const char *s = va_arg(ap, const char *); if (!s) s = "(null)";
            int len = 0; while (s[len]) len++;
            if (!left) for (int i = len; i < width; i++) PUT(' ');
            while (*s) PUT(*s++);
            if (left) for (int i = len; i < width; i++) PUT(' ');
            break;
        }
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
            if (!left) for (int i = total; i < width; i++) PUT(zero ? '0' : ' ');
            if (neg) PUT('-');
            while (len) PUT(tmp[--len]);
            if (left) for (int i = total; i < width; i++) PUT(' ');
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

int tz_min;
static void rtc_raw(int *h, int *m, int *s) {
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

static void rtc_raw_date(int *y, int *mo, int *d) {
    uint8_t day = cmos(0x07), mon = cmos(0x08), yr = cmos(0x09), b = cmos(0x0B);
    if (!(b & 0x04)) {
        day = (day & 0x0F) + (day >> 4) * 10;
        mon = (mon & 0x0F) + (mon >> 4) * 10;
        yr  = (yr  & 0x0F) + (yr  >> 4) * 10;
    }
    *y = 2000 + yr; *mo = mon; *d = day;
}

void rtc_date(int *y, int *mo, int *d) {
    rtc_raw_date(y, mo, d);
    int rh, rm, rs; rtc_raw(&rh, &rm, &rs);
    int t = rh * 60 + rm + tz_min, shift = t >= 1440 ? 1 : t < 0 ? -1 : 0;
    if (!shift) return;
    static const int dim[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    int yy = *y, mm = *mo, dd = *d + shift;
    int leap = (yy % 4 == 0 && yy % 100 != 0) || yy % 400 == 0;
    if (dd < 1) { if (--mm < 1) { mm = 12; yy--; } leap = (yy % 4 == 0 && yy % 100 != 0) || yy % 400 == 0; dd = dim[mm - 1] + (mm == 2 && leap); }
    else if (dd > dim[mm - 1] + (mm == 2 && leap)) { dd = 1; if (++mm > 12) { mm = 1; yy++; } }
    *y = yy; *mo = mm; *d = dd;
}

void time_hm(char *out, int n, int h, int m, bool suffix) {
    if (!theme.ampm) { ksnprintf(out, (size_t)n, "%02d:%02d", h, m); return; }
    int h12 = h % 12 ? h % 12 : 12;
    if (suffix) ksnprintf(out, (size_t)n, "%d:%02d %s", h12, m, h >= 12 ? "PM" : "AM");
    else ksnprintf(out, (size_t)n, "%d:%02d", h12, m);
}

void rtc_get(int *h, int *m, int *s) {
    int rh, rm, rs; rtc_raw(&rh, &rm, &rs);
    int t = ((rh * 60 + rm + tz_min) % 1440 + 1440) % 1440;
    *h = t / 60; *m = t % 60; *s = rs;
}

/* ---------------- power ---------------- */
static void acpi_reset(void);
static void reset_cf9(void);
/* method: 0 = try everything in order, 1 = keyboard controller, 2 = ACPI reset register, 3 = port 0xCF9, 4 = triple fault (test hooks for the Terminal) */
void power_reboot_via(int method) {
    uint64_t spin;
    if (method == 0 || method == 1) {
        for (spin = 0; spin < 100000 && (inb(0x64) & 0x02); spin++) {}
        outb(0x64, 0xFE);                  /* pulse CPU reset line */
        for (spin = 0; spin < 3000000; spin++) __asm__ volatile ("pause");
    }
    if (method == 0 || method == 2) { acpi_reset(); for (spin = 0; spin < 3000000; spin++) __asm__ volatile ("pause"); }
    if (method == 0 || method == 3) { reset_cf9(); for (spin = 0; spin < 3000000; spin++) __asm__ volatile ("pause"); }
    struct { uint16_t l; uint64_t b; } __attribute__((packed)) idt0 = { 0, 0 };      /* last resort: triple fault */
    __asm__ volatile ("cli; lidt %0; int3" : : "m"(idt0));
    for (;;) __asm__ volatile ("cli; hlt");
}
void power_reboot(void) { power_reboot_via(0); }

/* ---- ACPI shutdown: RSDP -> RSDT/XSDT -> FADT (PM1a/PM1b control ports) + DSDT "_S5_" (sleep type) ---- */
static uint16_t acpi_pm1a, acpi_pm1b;
static int acpi_slp_a = -1, acpi_slp_b = -1;
static uint16_t acpi_smi; static uint8_t acpi_enable_val;      /* FADT SMI_CMD port + ACPI_ENABLE value */
static bool acpi_has_reset; static uint8_t acpi_reset_space, acpi_reset_val; static uint64_t acpi_reset_addr;   /* FADT RESET_REG */

/* Limine (base revision 3) does not map ACPI memory in the HHDM, so map each table ourselves (header first, then the whole table). */
static const uint8_t *acpi_map(uint64_t a) {
    if (a >= mem_hhdm()) a -= mem_hhdm();
    const uint8_t *h = vmm_map_mmio(a, 64);
    if (!h) return NULL;
    uint32_t len = (h[4] | (h[5] << 8) | (h[6] << 16) | ((uint32_t)h[7] << 24));
    if (len > 64 && len <= (1u << 20)) { const uint8_t *f = vmm_map_mmio(a, len); if (f) return f; }
    return h;
}
static uint32_t rd32(const uint8_t *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint64_t rd64(const uint8_t *p) { return rd32(p) | ((uint64_t)rd32(p + 4) << 32); }

static void acpi_parse_dsdt(const uint8_t *d) {
    uint32_t len = rd32(d + 4);
    if (len < 44 || len > (16u << 20)) return;
    for (uint32_t i = 36; i + 12 < len; i++) {
        if (d[i] == '_' && d[i + 1] == 'S' && d[i + 2] == '5' && d[i + 3] == '_' && d[i + 4] == 0x12) {
            uint32_t p = i + 5;
            p += ((d[p] >> 6) & 3) + 1;                 /* PkgLength */
            p++;                                        /* NumElements */
            int v[2] = { -1, -1 };
            for (int k = 0; k < 2 && p < len; k++) {
                if (d[p] == 0x0A) { v[k] = d[p + 1]; p += 2; }          /* BytePrefix */
                else if (d[p] == 0x00 || d[p] == 0x01) { v[k] = d[p]; p++; }   /* ZeroOp / OneOp */
                else break;
            }
            acpi_slp_a = v[0]; acpi_slp_b = v[1];
            return;
        }
    }
}

static int acpi_ncpu, acpi_nio, acpi_nover; static uint32_t acpi_lapic, acpi_ioapic;

/* HPET: a free-running main counter (period in femtoseconds). Used only as a fine-grained monotonic clock (clock_gettime); the scheduler tick is still the PIT. */
static volatile uint8_t *hpet_regs; static uint64_t hpet_period, hpet_phys, hpet_base, hpet_boot_ns; static bool hpet_64;
static void hpet_init(uint64_t phys) {
    volatile uint8_t *r = vmm_map_mmio(phys, 0x400);
    if (!r) return;
    uint64_t cap = *(volatile uint64_t *)r, per = cap >> 32;
    if (per == 0 || per > 100000000ULL) return;                  /* spec: at most 100 ns per tick */
    *(volatile uint64_t *)(r + 0x10) |= 1;                        /* ENABLE_CNF: start the main counter */
    hpet_regs = r; hpet_period = per; hpet_phys = phys; hpet_64 = (cap & (1u << 13)) != 0;
    hpet_base = hpet_64 ? *(volatile uint64_t *)(r + 0xF0) : *(volatile uint32_t *)(r + 0xF0);
    hpet_boot_ns = ticks * 10000000ULL;
}
/* nanoseconds since boot from the HPET counter, 0 if there is none. */
uint64_t hpet_mono_ns(void) {
    if (!hpet_regs) return 0;
    uint64_t c = hpet_64 ? *(volatile uint64_t *)(hpet_regs + 0xF0) : *(volatile uint32_t *)(hpet_regs + 0xF0);
    static uint32_t last32; static uint64_t wraps;
    if (!hpet_64) { if ((uint32_t)c < last32) wraps++; last32 = (uint32_t)c; c = (wraps << 32) | (uint32_t)c; }   /* 32-bit counter: count wraps (needs a call at least every ~5 min) */
    uint64_t d = c - hpet_base;
    return hpet_boot_ns + (d / 1000000) * hpet_period + (d % 1000000) * hpet_period / 1000000 + 1;
}


/* Local APIC probe (no interrupt routing changes): id, version and the timer frequency, measured against the HPET with the timer masked. */
static uint32_t lapic_id, lapic_ver, lapic_timer_khz; static bool lapic_seen, lapic_x2;
static void lapic_probe(void) {
    uint64_t base = rdmsr(0x1B);
    if (!(base & (1u << 11))) return;                               /* APIC globally disabled */
    lapic_seen = true;
    if (base & (1u << 10)) { lapic_x2 = true; return; }             /* x2APIC mode: registers are MSRs, not MMIO */
    volatile uint32_t *r = vmm_map_mmio(base & 0xFFFFF000ULL, 0x1000);
    if (!r) return;
    lapic_id = r[0x20 / 4] >> 24; lapic_ver = r[0x30 / 4] & 0xFF;
    if (!hpet_regs) return;                                         /* nothing precise to measure against */
    r[0x3E0 / 4] = 3;                                               /* divide by 16 */
    r[0x320 / 4] = (1u << 16) | 0xFF;                               /* one-shot, masked: it can never raise an interrupt */
    r[0x380 / 4] = 0xFFFFFFFFu;
    uint64_t t0 = hpet_mono_ns(); while (hpet_mono_ns() - t0 < 10000000ULL) { __asm__ volatile ("pause"); }
    uint32_t left = r[0x390 / 4];
    r[0x380 / 4] = 0;                                               /* stop */
    lapic_timer_khz = (uint32_t)(((uint64_t)(0xFFFFFFFFu - left) * 16) / 10);   /* counts in 10 ms, x16 divider -> kHz */
}

void acpi_init(uint64_t rsdp_addr) {
    if (!rsdp_addr) return;
    const uint8_t *r = vmm_map_mmio(rsdp_addr >= mem_hhdm() ? rsdp_addr - mem_hhdm() : rsdp_addr, 40);
    if (!r || kstrncmp((const char *)r, "RSD PTR ", 8)) return;
    bool x = r[15] >= 2;
    const uint8_t *root = acpi_map(x ? rd64(r + 24) : rd32(r + 16));
    if (!root) return;
    uint32_t esz = x ? 8 : 4, n = (rd32(root + 4) - 36) / esz;
    for (uint32_t i = 0; i < n && i < 64; i++) {
        const uint8_t *t = acpi_map(x ? rd64(root + 36 + i * 8) : rd32(root + 36 + i * 4));
        if (!t) continue;
        uint32_t tl = rd32(t + 4);
        if (!kstrncmp((const char *)t, "APIC", 4) && tl >= 44) {                 /* MADT: processors, I/O APICs, IRQ overrides */
            acpi_lapic = rd32(t + 36);
            for (uint32_t o = 44; o + 2 <= tl && t[o + 1] >= 2; o += t[o + 1]) {
                if (t[o] == 0 && t[o + 1] >= 8 && (rd32(t + o + 4) & 3)) acpi_ncpu++;
                else if (t[o] == 1 && t[o + 1] >= 12) { if (!acpi_nio) acpi_ioapic = rd32(t + o + 4); acpi_nio++; }
                else if (t[o] == 2) acpi_nover++;
            }
        } else if (!kstrncmp((const char *)t, "HPET", 4) && tl >= 56 && t[40] == 0) {   /* address space 0 = system memory */
            hpet_init(rd64(t + 44));
        } else if (!kstrncmp((const char *)t, "FACP", 4) && tl >= 72) {
            acpi_pm1a = (uint16_t)rd32(t + 64);
            acpi_pm1b = (uint16_t)rd32(t + 68);
            acpi_smi = (uint16_t)rd32(t + 48); acpi_enable_val = t[52];
            if (tl >= 129 && (rd32(t + 112) & (1u << 10)) && (t[116] == 0 || t[116] == 1)) {    /* RESET_REG_SUP, system memory or I/O */
                acpi_has_reset = true; acpi_reset_space = t[116]; acpi_reset_addr = rd64(t + 120); acpi_reset_val = t[128];
            }
            uint64_t dsdt = tl >= 148 ? rd64(t + 140) : 0;
            if (!dsdt) dsdt = rd32(t + 40);
            if (dsdt) { const uint8_t *d = acpi_map(dsdt); if (d && !kstrncmp((const char *)d, "DSDT", 4)) acpi_parse_dsdt(d); }
        }
    }
    lapic_probe();
    char m[96]; ksnprintf(m, sizeof m, "acpi: pm1a=0x%x slp=%d reset=%d cpus=%d ioapics=%d hpet=%d\n", acpi_pm1a, acpi_slp_a, acpi_has_reset ? 1 : 0, acpi_ncpu, acpi_nio, hpet_period ? 1 : 0);
    serial_puts(m);
}

/* One line for the Terminal command `acpi`. */
void acpi_describe(char *out, int max) {
    char h[80];
    if (hpet_period) ksnprintf(h, sizeof h, "HPET at 0x%x, %u fs/tick (%u kHz), %s counter", (uint32_t)hpet_phys, (uint32_t)hpet_period, (uint32_t)(1000000000000ULL / hpet_period), hpet_64 ? "64-bit" : "32-bit");
    else ksnprintf(h, sizeof h, "no HPET (clock_gettime uses the 100 Hz tick)");
    char l[120];
    if (!lapic_seen) ksnprintf(l, sizeof l, "Local APIC: disabled in IA32_APIC_BASE");
    else if (lapic_x2) ksnprintf(l, sizeof l, "Local APIC: x2APIC mode (not read)");
    else ksnprintf(l, sizeof l, "Local APIC: id %u, version 0x%x, timer %u kHz (measured against the HPET)", lapic_id, lapic_ver, lapic_timer_khz);
    ksnprintf(out, (size_t)max, "ACPI tables: %d processor(s) in MADT, local APIC at 0x%x, %d I/O APIC(s)%s, %d IRQ override(s)\n%s\n%s\nInterrupts still go through the 8259 PIC + PIT (LAPIC/IOAPIC/SMP are not used yet).\n",
              acpi_ncpu, acpi_lapic, acpi_nio, acpi_nio ? "" : " (none listed)", acpi_nover, h, l);
}

static void acpi_reset(void) {
    if (!acpi_has_reset) return;
    if (acpi_reset_space == 1) outb((uint16_t)acpi_reset_addr, acpi_reset_val);
    else { volatile uint8_t *m = vmm_map_mmio(acpi_reset_addr, 1); if (m) *m = acpi_reset_val; }
}
static void reset_cf9(void) { outb(0xCF9, 0x02); outb(0xCF9, 0x06); }      /* chipset reset control: system reset + hard reset */

void power_shutdown(void) {
    if (acpi_pm1a && acpi_smi && acpi_enable_val && !(inw(acpi_pm1a) & 1)) {      /* ACPI not enabled yet: ask the firmware (SMI) */
        outb(acpi_smi, acpi_enable_val);
        for (int i = 0; i < 300 && !(inw(acpi_pm1a) & 1); i++) for (volatile int d = 0; d < 20000; d++) {}
    }
    if (acpi_pm1a && acpi_slp_a >= 0) {
        outw(acpi_pm1a, (uint16_t)((acpi_slp_a << 10) | 0x2000));
        if (acpi_pm1b) outw(acpi_pm1b, (uint16_t)(((acpi_slp_b >= 0 ? acpi_slp_b : acpi_slp_a) << 10) | 0x2000));
    }
    outw(0x604, 0x2000);                   /* QEMU (q35) */
    outw(0xB004, 0x2000);                  /* older QEMU / Bochs */
    outw(0x4004, 0x3400);                  /* VirtualBox (classic port) */
    for (;;) __asm__ volatile ("cli; hlt");
}
