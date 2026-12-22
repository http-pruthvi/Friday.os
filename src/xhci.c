#include "kernel.h"

/* USB 3 (xHCI) host controller + HID boot keyboard / mouse, fully polled (no interrupts).
 *   xhci_init()  : find the controller, reset it, enumerate devices on the ROOT ports, set up keyboards and mice
 *   xhci_poll()  : call from the main loop; handles events and feeds kbd_inject() / mouse_move()
 * Not supported: hubs (devices behind a hub), hot-plug after boot. */

#define MAXSLOT 6
#define MAXEP   2
#define NTRB    256

typedef struct { uint32_t p0, p1, st, ctl; } trb_t;
typedef struct { trb_t *base; int enq, cycle; uint64_t phys; } ring_t;
/* what a HID report descriptor told us about a pointer that is not a boot mouse (tablet = absolute X/Y, or a relative mouse in report protocol) */
typedef struct { uint8_t ok, abs, rid, ws, xs, ys; bool wsig; uint16_t xo, yo, wo, bo[3]; int32_t xmax, ymax; } tab_t;
typedef struct { uint8_t dci, kind, valid, iface; ring_t ring; uint8_t *buf; uint64_t bphys; int mps, rlen; tab_t tab; } hep_t;   /* kind 1 keyboard, 2 mouse, 3 bulk IN, 4 bulk OUT (mass storage), 5 tablet / report-protocol pointer */
typedef struct udev {
    bool used; int slot, port, speed, mps0;
    uint8_t *devctx, *inctx; uint64_t devphys, inphys;
    ring_t ep0; uint8_t *cbuf; uint64_t cphys;
    hep_t ep[MAXEP]; int nep;
} udev_t;

static volatile uint32_t *cap, *op, *rt, *db;
static int csz, nports, maxslots;
static bool ready;
static uint64_t *dcbaa;
static ring_t cmdr;
static trb_t *evr; static int evdeq, evcycle; static uint64_t evphys;
static udev_t dev[MAXSLOT + 1];
static volatile int xdone[MAXSLOT + 1][32];        /* transfer completion code per slot/endpoint, 0 = pending */
static volatile int cmd_code, cmd_slot; static volatile bool cmd_done;
static uint8_t *arena; static int arena_used, arena_pages;
static char info[256];
static bool tried;
static void msc_attach(struct udev *d);

static uint64_t hhdm_;
static uint64_t phys_of(const void *v) { return (uint64_t)v - hhdm_; }
static void *page_alloc(void) {
    if (arena_used >= arena_pages) return NULL;
    void *p = arena + (size_t)arena_used * 4096; arena_used++;
    memset(p, 0, 4096);
    return p;
}
static void msleep(int ms) {
    uint64_t fl; __asm__ volatile ("pushfq; pop %0" : "=r"(fl));
    if (fl & 0x200) {                                                       /* interrupts on: the 100 Hz timer is running */
        uint64_t t = ticks + (uint64_t)(ms + 9) / 10 + 1;
        for (long guard = 0; ticks < t && guard < 80000000L; guard++) __asm__ volatile ("pause");
    } else {                                                                /* early boot: ~1 us per ISA port-80 write */
        for (long i = 0; i < (long)ms * 1000; i++) outb(0x80, 0);
    }
}
static void slog(const char *s) { serial_puts("xhci: "); serial_puts(s); serial_puts("\n"); }

/* ---- rings ---- */
static void ring_init(ring_t *r, trb_t *base) {
    r->base = base; r->enq = 0; r->cycle = 1; r->phys = phys_of(base);
    memset(base, 0, NTRB * sizeof(trb_t));
    base[NTRB - 1].p0 = (uint32_t)r->phys; base[NTRB - 1].p1 = (uint32_t)(r->phys >> 32);
    base[NTRB - 1].ctl = (6u << 10) | 2u;                                   /* link back to start, toggle cycle */
}
static void ring_put(ring_t *r, uint32_t p0, uint32_t p1, uint32_t st, uint32_t ctl) {
    trb_t *t = &r->base[r->enq];
    t->p0 = p0; t->p1 = p1; t->st = st;
    __asm__ volatile ("" ::: "memory");
    t->ctl = ctl | (uint32_t)r->cycle;
    r->enq++;
    if (r->enq == NTRB - 1) {
        r->base[NTRB - 1].ctl = (6u << 10) | 2u | (uint32_t)r->cycle;       /* hand the link TRB to the controller */
        r->enq = 0; r->cycle ^= 1;
    }
}

/* ---- events ---- */
static void erdp_update(void) {
    uint64_t p = evphys + (uint64_t)evdeq * sizeof(trb_t);
    rt[0x20 / 4 + 6] = (uint32_t)p | 8u; rt[0x20 / 4 + 7] = (uint32_t)(p >> 32);
}

static void hid_report(udev_t *d, hep_t *e, int len);
static void process_events(void) {
    bool any = false;
    for (int guard = 0; guard < 64; guard++) {
        trb_t *t = &evr[evdeq];
        if ((t->ctl & 1u) != (uint32_t)evcycle) break;
        uint32_t type = (t->ctl >> 10) & 63, code = t->st >> 24;
        if (type == 33) { cmd_code = (int)code; cmd_slot = (int)(t->ctl >> 24); cmd_done = true; }
        else if (type == 32) {
            int slot = (int)(t->ctl >> 24), dci = (int)((t->ctl >> 16) & 31);
            if (slot >= 1 && slot <= MAXSLOT && dci < 32) {
                xdone[slot][dci] = (int)code ? (int)code : 1;
                udev_t *d = &dev[slot];
                if (d->used && dci != 1)
                    for (int i = 0; i < d->nep; i++) if (d->ep[i].valid && d->ep[i].dci == dci && (d->ep[i].kind <= 2 || d->ep[i].kind == 5)) {
                        hep_t *e = &d->ep[i];
                        int got = e->rlen - (int)(t->st & 0xFFFFFF); if (got < 0) got = 0;
                        if (code == 1 || code == 13) hid_report(d, e, got);
                        if (code == 1 || code == 13 || code == 3 /*babble*/ ) {
                            ring_put(&e->ring, (uint32_t)e->bphys, (uint32_t)(e->bphys >> 32), (uint32_t)e->rlen, (1u << 10) | (1u << 5) | (1u << 2));   /* Normal TRB, IOC, ISP */
                            db[slot] = (uint32_t)dci;
                        }
                    }
            }
        }
        evdeq++; if (evdeq == NTRB) { evdeq = 0; evcycle ^= 1; }
        any = true;
    }
    if (any) erdp_update();
}
static bool wait_cmd(int ms) {
    for (int i = 0; i < ms * 10; i++) { process_events(); if (cmd_done) return true; for (int k = 0; k < 2000; k++) __asm__ volatile ("pause"); }
    return false;
}
static int command(uint32_t p0, uint32_t p1, uint32_t ctl) {       /* returns completion code, 0 on timeout; slot id in cmd_slot */
    cmd_done = false;
    ring_put(&cmdr, p0, p1, 0, ctl);
    db[0] = 0;
    if (!wait_cmd(500)) return 0;
    return cmd_code;
}

/* ---- control transfers on endpoint 0 ---- */
static bool ctrl(udev_t *d, uint8_t bm, uint8_t req, uint16_t val, uint16_t idx, uint16_t len) {
    ring_t *r = &d->ep0;
    bool in = bm & 0x80;
    xdone[d->slot][1] = 0;
    uint32_t trt = len == 0 ? 0 : in ? 3 : 2;
    ring_put(r, (uint32_t)bm | ((uint32_t)req << 8) | ((uint32_t)val << 16), (uint32_t)idx | ((uint32_t)len << 16), 8, (2u << 10) | (1u << 6) | (trt << 16));
    if (len) ring_put(r, (uint32_t)d->cphys, (uint32_t)(d->cphys >> 32), len, (3u << 10) | (in ? (1u << 16) : 0));
    ring_put(r, 0, 0, 0, (4u << 10) | (1u << 5) | ((!len || !in) ? (1u << 16) : 0));
    db[d->slot] = 1;
    for (int i = 0; i < 5000; i++) {
        process_events();
        if (xdone[d->slot][1]) return xdone[d->slot][1] == 1 || xdone[d->slot][1] == 13;
        for (int k = 0; k < 2000; k++) __asm__ volatile ("pause");
    }
    return false;
}

/* ---- HID reports -> kbd / mouse ---- */
static const char usage_n[] = "abcdefghijklmnopqrstuvwxyz1234567890\n\033\b\t -=[]\\#;'`,./";
static const char usage_s[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ!@#$%^&*()\n\033\b\t _+{}|~:\"~<>?";
static uint8_t prev_keys[6]; static uint8_t held; static uint64_t next_rep;
static uint16_t usage_to_key(uint8_t u, bool sh, bool ct) {
    if (u >= 0x04 && u <= 0x1D) { char c = (char)('a' + (u - 4)); if (ct) return (uint16_t)(KEY_CTRL | (uint8_t)c); return (uint8_t)(sh ? c - 32 : c); }
    if (u >= 0x1E && u <= 0x38 && u != 0x32) { int i = u - 0x04; char c = sh ? usage_s[i] : usage_n[i]; return (uint8_t)c; }
    if (u == 0x2C) return ' ';
    switch (u) {
    case 0x4F: return KEY_RIGHT; case 0x50: return KEY_LEFT; case 0x51: return KEY_DOWN; case 0x52: return KEY_UP;
    case 0x4A: return KEY_HOME; case 0x4D: return KEY_END; case 0x4B: return KEY_PGUP; case 0x4E: return KEY_PGDN; case 0x4C: return KEY_DEL;
    default: return 0;
    }
}
static void kbd_report(const uint8_t *r) {
    bool sh = r[0] & 0x22, ct = r[0] & 0x11;
    kbd_set_mods(sh, ct);
    for (int i = 2; i < 8; i++) {
        uint8_t u = r[i]; if (u < 4) continue;
        bool was = false; for (int k = 0; k < 6; k++) if (prev_keys[k] == u) was = true;
        if (was) continue;
        uint16_t key = usage_to_key(u, sh, ct);
        if (key) { kbd_inject(key); held = u; next_rep = ticks + 50; }
    }
    bool still = false;
    for (int i = 2; i < 8; i++) { prev_keys[i - 2] = r[i]; if (r[i] == held) still = true; }
    if (!still) held = 0;
    if (held) { /* keep repeat state */ }
}
/* Minimal HID report descriptor reader: finds X / Y (absolute or relative), the wheel and the first three buttons of the first report that has X and Y. */
static uint32_t hid_bits(const uint8_t *r, int len, unsigned off, unsigned size) {
    uint32_t v = 0;
    if (size > 32 || off + size > (unsigned)len * 8) return 0;
    for (unsigned i = 0; i < size; i++) if (r[(off + i) >> 3] & (1u << ((off + i) & 7))) v |= 1u << i;
    return v;
}
static bool hid_parse_pointer(const uint8_t *d, int n, tab_t *t) {
    memset(t, 0, sizeof *t);
    t->bo[0] = t->bo[1] = t->bo[2] = 0xFFFF;
    uint32_t page = 0, rsize = 0, rcount = 0, off = 0, rid = 0;
    int32_t lmin = 0, lmax = 0;
    uint32_t us[8]; int nus = 0; bool range = false; uint32_t umin = 0, umax = 0;
    bool gx = false, gy = false;
    for (int i = 0; i < n;) {
        uint8_t pf = d[i];
        if (pf == 0xFE) { if (i + 1 >= n) break; i += 3 + d[i + 1]; continue; }
        int sz = pf & 3; if (sz == 3) sz = 4;
        int type = (pf >> 2) & 3, tag = pf >> 4;
        if (i + 1 + sz > n) break;
        uint32_t v = 0;
        for (int k = 0; k < sz; k++) v |= (uint32_t)d[i + 1 + k] << (8 * k);
        int32_t sv = sz == 1 ? (int8_t)v : sz == 2 ? (int16_t)v : (int32_t)v;
        i += 1 + sz;
        if (type == 1) {
            if (tag == 0) page = v;
            else if (tag == 1) lmin = sv;
            else if (tag == 2) lmax = lmin >= 0 ? (int32_t)v : sv;
            else if (tag == 7) rsize = v;
            else if (tag == 8) { if (gx && gy) break; rid = v; off = 8; }
            else if (tag == 9) rcount = v;
        } else if (type == 2) {
            if (tag == 0) { if (nus < 8) us[nus++] = v & 0xFFFF; }
            else if (tag == 1) { umin = v; range = true; }
            else if (tag == 2) umax = v;
        } else if (type == 0) {
            if (tag == 8) {                                                    /* Input */
                for (uint32_t k = 0; k < rcount && k < 64; k++) {
                    uint32_t u = range ? (umin + k > umax ? umax : umin + k) : nus ? us[k < (uint32_t)nus ? k : (uint32_t)nus - 1] : 0;
                    if (!(v & 1)) {
                        uint32_t o = off + k * rsize;
                        if (page == 9 && rsize == 1 && u >= 1 && u <= 3) t->bo[u - 1] = (uint16_t)o;
                        else if (page == 1 && u == 0x30 && !gx) { gx = true; t->xo = (uint16_t)o; t->xs = (uint8_t)rsize; t->xmax = lmax; t->abs = !(v & 4); t->rid = (uint8_t)rid; }
                        else if (page == 1 && u == 0x31 && !gy) { gy = true; t->yo = (uint16_t)o; t->ys = (uint8_t)rsize; t->ymax = lmax; }
                        else if (page == 1 && u == 0x38 && !t->ws) { t->wo = (uint16_t)o; t->ws = (uint8_t)rsize; t->wsig = lmin < 0; }
                    }
                }
                off += rsize * rcount;
            }
            nus = 0; range = false;
        }
    }
    t->ok = gx && gy && t->xs && t->ys && t->xs <= 16 && t->ys <= 16 && (!t->abs || (t->xmax > 0 && t->ymax > 0));
    return t->ok;
}
static void tab_report(const tab_t *t, const uint8_t *r, int len) {
    if (t->rid && (len < 1 || r[0] != t->rid)) return;
    int b = 0;
    for (int i = 0; i < 3; i++) if (t->bo[i] != 0xFFFF && hid_bits(r, len, t->bo[i], 1)) b |= 1 << i;
    int w = 0;
    if (t->ws) { uint32_t raw = hid_bits(r, len, t->wo, t->ws); w = t->wsig ? (t->ws == 8 ? (int8_t)raw : t->ws == 16 ? (int16_t)raw : (int)raw) : (int)raw; if (w > 8) w = 0; if (w < -8) w = 0; }
    uint32_t x = hid_bits(r, len, t->xo, t->xs), y = hid_bits(r, len, t->yo, t->ys);
    if (t->abs) {
        if ((int32_t)x > t->xmax) x = (uint32_t)t->xmax;
        if ((int32_t)y > t->ymax) y = (uint32_t)t->ymax;
        int sx = (int)((uint64_t)x * (uint64_t)(fb.width - 1) / (uint64_t)t->xmax), sy = (int)((uint64_t)y * (uint64_t)(fb.height - 1) / (uint64_t)t->ymax);
        mouse_trace_raw((int)x, (int)y, sx, sy);
        mouse_abs(sx, sy, b, -w);
    } else {
        int dx = t->xs == 8 ? (int8_t)x : (int16_t)x, dy = t->ys == 8 ? (int8_t)y : (int16_t)y;
        mouse_move(dx, dy, b, -w);
    }
}
static void hid_report(udev_t *d, hep_t *e, int len) {
    (void)d;
    const uint8_t *r = e->buf;
    if (!fb.width) return;                                                  /* screen not up yet (early USB storage probe) */
    if (e->kind == 1 && len >= 8) kbd_report(r);
    else if (e->kind == 5) tab_report(&e->tab, r, len);
    else if (e->kind == 2 && len >= 3) mouse_move((int8_t)r[1], (int8_t)r[2], r[0] & 7, len >= 4 ? -(int8_t)r[3] : 0);
}

/* ---- enumeration ---- */
static uint32_t *ctx_at(uint8_t *base, int n) { return (uint32_t *)(base + (size_t)n * (size_t)csz); }

static bool address_device(udev_t *d) {
    memset(d->inctx, 0, 4096);
    uint32_t *ic = ctx_at(d->inctx, 0); ic[1] = 3;                        /* add slot + ep0 */
    uint32_t *sc = ctx_at(d->inctx, 1);
    sc[0] = (uint32_t)(1u << 27) | ((uint32_t)d->speed << 20);
    sc[1] = (uint32_t)(d->port + 1) << 16;
    uint32_t *ec = ctx_at(d->inctx, 2);
    ec[1] = (3u << 1) | (4u << 3) | ((uint32_t)d->mps0 << 16);
    ec[2] = (uint32_t)d->ep0.phys | 1u; ec[3] = (uint32_t)(d->ep0.phys >> 32);
    ec[4] = 8;
    int c = command((uint32_t)d->inphys, (uint32_t)(d->inphys >> 32), (11u << 10) | ((uint32_t)d->slot << 24));
    return c == 1;
}

static void setup_hid(udev_t *d) {
    const uint8_t *b = d->cbuf;
    if (!ctrl(d, 0x80, 6, 0x0100, 0, 8)) { slog("get device descriptor failed"); return; }
    int mps = b[7];
    if (d->speed != 4 && d->speed != 3 && mps >= 8 && mps != d->mps0) {                   /* full/low speed: real ep0 packet size */
        d->mps0 = mps;
        memset(d->inctx, 0, 4096);
        uint32_t *ic = ctx_at(d->inctx, 0); ic[1] = 2;
        uint32_t *ec = ctx_at(d->inctx, 2);
        ec[1] = (3u << 1) | (4u << 3) | ((uint32_t)mps << 16);
        command((uint32_t)d->inphys, (uint32_t)(d->inphys >> 32), (13u << 10) | ((uint32_t)d->slot << 24));
    }
    if (!ctrl(d, 0x80, 6, 0x0200, 0, 9)) { slog("get config descriptor failed"); return; }
    int total = b[2] | (b[3] << 8), cfgval = b[5];
    if (total > 255) total = 255;
    if (total > 9 && !ctrl(d, 0x80, 6, 0x0200, 0, (uint16_t)total)) { slog("get full config failed"); return; }
    uint8_t cfg[256]; memcpy(cfg, b, (size_t)total);
    int kind = 0, iface = 0, msc = 0, cls3 = 0, hidlen = 0; d->nep = 0;
    for (int i = 0; i + 2 <= total;) {
        int l = cfg[i];
        if (l < 2 || i + l > total) break;
        if (cfg[i + 1] == 4 && l >= 9) { msc = cfg[i + 5] == 8 && cfg[i + 6] == 6 && cfg[i + 7] == 0x50; kind = (cfg[i + 5] == 3 && cfg[i + 6] == 1 && (cfg[i + 7] == 1 || cfg[i + 7] == 2)) ? cfg[i + 7] : 0; iface = cfg[i + 2]; cls3 = cfg[i + 5] == 3; hidlen = 0; }
        else if (cfg[i + 1] == 0x21 && l >= 9 && cfg[i + 6] == 0x22) hidlen = cfg[i + 7] | (cfg[i + 8] << 8);
        else if (cfg[i + 1] == 5 && l >= 7 && kind && d->nep < MAXEP && (cfg[i + 3] & 3) == 3 && (cfg[i + 2] & 0x80)) {
            hep_t *e = &d->ep[d->nep];
            e->kind = (uint8_t)kind; e->dci = (uint8_t)((cfg[i + 2] & 15) * 2 + 1); e->mps = cfg[i + 4] | ((cfg[i + 5] & 7) << 8);
            e->valid = 1;
            int iv = cfg[i + 6];
            if (d->speed <= 2) { int ms8 = iv * 8, x = 3; while ((1 << x) < ms8 && x < 10) x++; e->ring.enq = x; }    /* temp: interval exponent */
            else e->ring.enq = iv > 0 ? iv - 1 : 0;
            e->iface = (uint8_t)iface;
            d->nep++; kind = 0;
        }
        else if (cfg[i + 1] == 5 && l >= 7 && !kind && cls3 && hidlen > 0 && !msc && d->nep < MAXEP && (cfg[i + 3] & 3) == 3 && (cfg[i + 2] & 0x80)) {
            /* HID interface without boot protocol: a tablet (absolute pointer) or a mouse that only speaks report protocol. Read its report descriptor. */
            static uint8_t rd[512];
            int rl = hidlen > 512 ? 512 : hidlen;
            hep_t *e = &d->ep[d->nep];
            if (ctrl(d, 0x81, 6, 0x2200, (uint16_t)iface, (uint16_t)rl)) {
                memcpy(rd, d->cbuf, (size_t)rl);
                if (hid_parse_pointer(rd, rl, &e->tab)) {
                    e->kind = 5; e->dci = (uint8_t)((cfg[i + 2] & 15) * 2 + 1); e->mps = cfg[i + 4] | ((cfg[i + 5] & 7) << 8);
                    e->valid = 1; e->iface = (uint8_t)iface;
                    int iv = cfg[i + 6];
                    if (d->speed <= 2) { int ms8 = iv * 8, x = 3; while ((1 << x) < ms8 && x < 10) x++; e->ring.enq = x; }
                    else e->ring.enq = iv > 0 ? iv - 1 : 0;
                    d->nep++;
                }
            }
        }
        else if (cfg[i + 1] == 5 && l >= 7 && msc && d->nep < MAXEP && (cfg[i + 3] & 3) == 2) {           /* bulk endpoint of a mass-storage interface */
            hep_t *e = &d->ep[d->nep];
            bool in = cfg[i + 2] & 0x80;
            e->kind = in ? 3 : 4; e->dci = (uint8_t)((cfg[i + 2] & 15) * 2 + (in ? 1 : 0)); e->mps = cfg[i + 4] | ((cfg[i + 5] & 7) << 8);
            e->valid = 1; e->ring.enq = 0; e->iface = (uint8_t)iface;
            d->nep++;
        }
        i += l;
    }
    if (!d->nep) return;
    /* give every endpoint its ring + report buffer, then configure them */
    memset(d->inctx, 0, 4096);
    uint32_t *ic = ctx_at(d->inctx, 0);
    int maxdci = 1;
    uint32_t add = 1;
    for (int i = 0; i < d->nep; i++) {
        hep_t *e = &d->ep[i];
        int ex = e->ring.enq;
        trb_t *rb = page_alloc(); uint8_t *buf = page_alloc();
        if (!rb || !buf) { e->valid = 0; continue; }
        ring_init(&e->ring, rb); e->buf = buf; e->bphys = phys_of(buf);
        e->rlen = e->kind == 5 ? (e->mps < 8 ? 8 : e->mps > 64 ? 64 : e->mps) : 8;
        e->ring.cycle = 1;
        uint32_t *ec = ctx_at(d->inctx, 1 + e->dci);
        ec[0] = (uint32_t)ex << 16;
        ec[1] = (3u << 1) | ((e->kind == 3 ? 6u : e->kind == 4 ? 2u : 7u) << 3) | ((uint32_t)e->mps << 16);   /* interrupt IN / bulk IN / bulk OUT */
        ec[2] = (uint32_t)e->ring.phys | 1u; ec[3] = (uint32_t)(e->ring.phys >> 32);
        ec[4] = (uint32_t)e->mps | ((uint32_t)e->mps << 16);
        add |= 1u << e->dci;
        if (e->dci > maxdci) maxdci = e->dci;
    }
    ic[1] = add;
    uint32_t *sc = ctx_at(d->inctx, 1);
    sc[0] = ((uint32_t)maxdci << 27) | ((uint32_t)d->speed << 20);
    sc[1] = (uint32_t)(d->port + 1) << 16;
    int c = command((uint32_t)d->inphys, (uint32_t)(d->inphys >> 32), (12u << 10) | ((uint32_t)d->slot << 24));   /* controller first, then the device (as Linux does) */
    if (c != 1) { char m[48]; ksnprintf(m, sizeof m, "configure endpoint failed (%d)", c); slog(m); return; }
    if (!ctrl(d, 0x00, 9, (uint16_t)cfgval, 0, 0)) { slog("set configuration failed"); return; }
    if (msc) { msc_attach(d); return; }
    /* boot protocol + no idle, then start listening */
    for (int i = 0; i < d->nep; i++) {
        if (!d->ep[i].valid || d->ep[i].kind > 2) continue;
        ctrl(d, 0x21, 0x0B, 0, d->ep[i].iface, 0);
        ctrl(d, 0x21, 0x0A, 0, d->ep[i].iface, 0);
    }
    for (int i = 0; i < d->nep; i++) {
        hep_t *e = &d->ep[i]; if (!e->valid) continue;
        ring_put(&e->ring, (uint32_t)e->bphys, (uint32_t)(e->bphys >> 32), (uint32_t)e->rlen, (1u << 10) | (1u << 5) | (1u << 2));
        db[d->slot] = e->dci;
        char m[64]; ksnprintf(m, sizeof m, "HID %s ready (slot %d, ep %d)", e->kind == 1 ? "keyboard" : e->kind == 5 ? (e->tab.abs ? "tablet" : "mouse") : "mouse", d->slot, e->dci);
        slog(m);
        if (e->kind == 5) { char m2[120]; ksnprintf(m2, sizeof m2, "  pointer report: abs %d rid %d x@%d/%d max %d y@%d/%d max %d btn@%d wheel@%d/%d len %d", e->tab.abs, e->tab.rid, e->tab.xo, e->tab.xs, e->tab.xmax, e->tab.yo, e->tab.ys, e->tab.ymax, e->tab.bo[0], e->tab.wo, e->tab.ws, e->rlen); slog(m2); }
        int l = (int)kstrlen(info); ksnprintf(info + l, sizeof info - (size_t)l, "%s on port %d\n", e->kind == 1 ? "keyboard" : e->kind == 5 ? (e->tab.abs ? "tablet" : "mouse") : "mouse", d->port + 1);
    }
}

static void enumerate_port(int p) {
    volatile uint32_t *sc = &op[0x400 / 4 + p * 4];
    uint32_t v = *sc;
    if (!(v & 1)) return;                                                   /* nothing connected */
    if (!(v & 2)) {                                                         /* not enabled yet: reset the port (USB 2) */
        *sc = (v & ~0x00FE0002u) | (1u << 4);
        for (int i = 0; i < 60; i++) { msleep(10); if (*sc & (1u << 21)) break; }
        *sc = (*sc & ~0x00FE0002u) | (1u << 21);
        msleep(20);
        v = *sc;
        if (!(v & 2)) { char m[40]; ksnprintf(m, sizeof m, "port %d did not enable", p + 1); slog(m); return; }
    }
    int speed = (int)((v >> 10) & 15);
    udev_t *d = NULL; int slot = 0;
    int c = command(0, 0, 9u << 10);
    if (c != 1) { slog("enable slot failed"); return; }
    slot = cmd_slot;
    if (slot < 1 || slot > MAXSLOT) { slog("slot out of range"); return; }
    d = &dev[slot]; memset(d, 0, sizeof *d);
    d->used = true; d->slot = slot; d->port = p; d->speed = speed;
    d->mps0 = speed == 4 ? 512 : speed == 3 ? 64 : 8;
    d->devctx = page_alloc(); d->inctx = page_alloc(); d->cbuf = page_alloc();
    trb_t *r0 = page_alloc();
    if (!d->devctx || !d->inctx || !d->cbuf || !r0) { slog("out of DMA memory"); d->used = false; return; }
    d->devphys = phys_of(d->devctx); d->inphys = phys_of(d->inctx); d->cphys = phys_of(d->cbuf);
    ring_init(&d->ep0, r0);
    dcbaa[slot] = d->devphys;
    if (!address_device(d)) { slog("address device failed"); d->used = false; return; }
    msleep(10);
    char m[64]; ksnprintf(m, sizeof m, "port %d: device addressed (slot %d, speed %d)", p + 1, slot, speed); slog(m);
    setup_hid(d);
}

/* ---- USB mass storage: bulk-only transport + SCSI (READ/WRITE(10), 512-byte blocks) ---- */
#define MAXMSC 2
#define MSC_CHUNK 64                                    /* sectors per command (32 KB bounce buffer) */
typedef struct { udev_t *d; hep_t *in, *out; uint64_t nblocks; bool ok; } msc_t;
static msc_t msc_dev[MAXMSC]; static int n_msc, sel_msc;
static uint8_t *mbuf; static uint64_t mphys;            /* 32 KB aligned bounce buffer (a TRB must not cross 64 KB) */
static uint8_t *cmdb; static uint64_t cmdp;             /* CBW at +0, CSW at +64 */
static uint32_t msc_tag;

static bool bulk(udev_t *d, hep_t *e, uint64_t ph, uint32_t len) {
    xdone[d->slot][e->dci] = 0;
    ring_put(&e->ring, (uint32_t)ph, (uint32_t)(ph >> 32), len, (1u << 10) | (1u << 5));
    db[d->slot] = e->dci;
    for (long i = 0; i < 40000000L; i++) {
        process_events();
        int c = xdone[d->slot][e->dci];
        if (c) return c == 1 || c == 13;
        __asm__ volatile ("pause");
    }
    return false;
}
static void ep_recover(udev_t *d, hep_t *e) {                            /* after a STALL: reset endpoint, skip the TD, clear HALT */
    command(0, 0, (14u << 10) | ((uint32_t)e->dci << 16) | ((uint32_t)d->slot << 24));
    uint64_t p = e->ring.phys + (uint64_t)e->ring.enq * sizeof(trb_t);
    command((uint32_t)p | (uint32_t)e->ring.cycle, (uint32_t)(p >> 32), (16u << 10) | ((uint32_t)e->dci << 16) | ((uint32_t)d->slot << 24));
    ctrl(d, 0x02, 1, 0, (uint16_t)((e->dci >> 1) | ((e->dci & 1) << 7)), 0);
}
static bool scsi(msc_t *m, const uint8_t *cb, int cbl, bool in, uint64_t ph, uint32_t len) {
    uint8_t *w = cmdb; memset(w, 0, 64);
    uint32_t sig = 0x43425355, tag = ++msc_tag, fl = in ? 0x80 : 0;
    memcpy(w, &sig, 4); memcpy(w + 4, &tag, 4); memcpy(w + 8, &len, 4); w[12] = (uint8_t)fl; w[14] = (uint8_t)cbl; memcpy(w + 15, cb, (size_t)cbl);
    if (!bulk(m->d, m->out, cmdp, 31)) { ep_recover(m->d, m->out); return false; }
    bool dok = true;
    if (len) { hep_t *de = in ? m->in : m->out; dok = bulk(m->d, de, ph, len); if (!dok) ep_recover(m->d, de); }
    bool got = false;
    for (int t = 0; t < 2 && !got; t++) { got = bulk(m->d, m->in, cmdp + 64, 13); if (!got) ep_recover(m->d, m->in); }
    if (!got) return false;
    uint32_t csig, ctag; memcpy(&csig, cmdb + 64, 4); memcpy(&ctag, cmdb + 68, 4);
    return dok && csig == 0x53425355 && ctag == tag && cmdb[64 + 12] == 0;
}
static void msc_attach(udev_t *d) {
    if (n_msc >= MAXMSC || !mbuf) return;
    msc_t *m = &msc_dev[n_msc]; memset(m, 0, sizeof *m); m->d = d;
    for (int i = 0; i < d->nep; i++) { if (d->ep[i].kind == 3) m->in = &d->ep[i]; else if (d->ep[i].kind == 4) m->out = &d->ep[i]; }
    if (!m->in || !m->out) { slog("mass storage: bulk endpoints missing"); return; }
    ctrl(d, 0xA1, 0xFF, 0, 0, 1);                                         /* GET_MAX_LUN (many sticks stall: ignored) */
    if (xdone[d->slot][1] != 1) {                                          /* stalled: reset the control endpoint, skip the TD */
        command(0, 0, (14u << 10) | (1u << 16) | ((uint32_t)d->slot << 24));
        uint64_t p = d->ep0.phys + (uint64_t)d->ep0.enq * sizeof(trb_t);
        command((uint32_t)p | (uint32_t)d->ep0.cycle, (uint32_t)(p >> 32), (16u << 10) | (1u << 16) | ((uint32_t)d->slot << 24));
    }
    bool ready_ = false;
    for (int t = 0; t < 12 && !ready_; t++) {
        uint8_t tur[6] = { 0 };
        if (scsi(m, tur, 6, false, 0, 0)) { ready_ = true; break; }
        uint8_t rs[6] = { 0x03, 0, 0, 0, 18, 0 };
        scsi(m, rs, 6, true, mphys, 18);
        msleep(100);
    }
    if (!ready_) { slog("mass storage: not ready"); return; }
    uint8_t rc[10] = { 0x25 };
    if (!scsi(m, rc, 10, true, mphys, 8)) { slog("mass storage: read capacity failed"); return; }
    uint32_t last = ((uint32_t)mbuf[0] << 24) | ((uint32_t)mbuf[1] << 16) | ((uint32_t)mbuf[2] << 8) | mbuf[3];
    uint32_t bs = ((uint32_t)mbuf[4] << 24) | ((uint32_t)mbuf[5] << 16) | ((uint32_t)mbuf[6] << 8) | mbuf[7];
    if (bs != 512) { char x[56]; ksnprintf(x, sizeof x, "mass storage: block size %u not supported (need 512)", (unsigned)bs); slog(x); return; }
    m->nblocks = (uint64_t)last + 1; m->ok = true; n_msc++;
    char x[64]; ksnprintf(x, sizeof x, "mass storage ready: %u MB", (unsigned)(m->nblocks >> 11)); slog(x);
    int l = (int)kstrlen(info); ksnprintf(info + l, sizeof info - (size_t)l, "usb storage %d: %u MB on port %d\n", n_msc, (unsigned)(m->nblocks >> 11), d->port + 1);
}
int  usb_storage_count(void) { return n_msc; }
uint64_t usb_storage_sectors(int i) { return i >= 0 && i < n_msc ? msc_dev[i].nblocks : 0; }
void usb_storage_select(int i) { if (i >= 0 && i < n_msc) sel_msc = i; }
static bool msc_rw(uint64_t lba, uint32_t count, void *buf, bool write) {
    if (!n_msc || !msc_dev[sel_msc].ok) return false;
    msc_t *m = &msc_dev[sel_msc];
    if (lba + count > m->nblocks || lba + count > 0xFFFFFFFFull) return false;
    uint64_t fl = irq_save(); bool ok = true; uint8_t *p = buf;
    while (count && ok) {
        uint32_t n = count > MSC_CHUNK ? MSC_CHUNK : count;
        uint8_t cb[10] = { write ? 0x2A : 0x28, 0, (uint8_t)(lba >> 24), (uint8_t)(lba >> 16), (uint8_t)(lba >> 8), (uint8_t)lba, 0, (uint8_t)(n >> 8), (uint8_t)n, 0 };
        if (write) memcpy(mbuf, p, (size_t)n * 512);
        ok = scsi(m, cb, 10, !write, mphys, n * 512);
        if (ok && !write) memcpy(p, mbuf, (size_t)n * 512);
        lba += n; p += (size_t)n * 512; count -= n;
    }
    irq_restore(fl);
    return ok;
}
bool usb_read(uint64_t lba, uint32_t count, void *buf) { return msc_rw(lba, count, buf, false); }
bool usb_write(uint64_t lba, uint32_t count, const void *buf) { return msc_rw(lba, count, (void *)buf, true); }

bool xhci_init(void) {
    if (tried) return ready;
    tried = true;
    uint8_t b, dv, f;
    if (!pci_find_class(0x0C, 0x03, 0x30, &b, &dv, &f)) { slog("no xHCI controller"); return false; }
    hhdm_ = mem_hhdm();
    uint32_t cmdreg = pci_read32(b, dv, f, 0x04);
    pci_write32(b, dv, f, 0x04, cmdreg | 0x6);                              /* memory space + bus master */
    uint32_t bar0 = pci_read32(b, dv, f, 0x10), bar1 = pci_read32(b, dv, f, 0x14);
    uint64_t phys = bar0 & ~0xFULL;
    if ((bar0 & 6) == 4) phys |= (uint64_t)bar1 << 32;
    if (!phys) { slog("controller has no BAR"); return false; }
    volatile uint32_t *m = vmm_map_mmio(phys, 0x1000);
    if (!m) return false;
    uint32_t caplen = m[0] & 0xFF, hcs1 = m[1], hcs2 = m[2], hcc = m[4], dboff = m[5] & ~3u, rtsoff = m[6] & ~0x1Fu;
    nports = (int)(hcs1 >> 24); maxslots = (int)(hcs1 & 255);
    size_t need = (size_t)caplen + 0x400 + (size_t)nports * 16 + 0x40;
    if (need < (size_t)dboff + 0x400) need = (size_t)dboff + 0x400;
    if (need < (size_t)rtsoff + 0x60) need = (size_t)rtsoff + 0x60;
    cap = vmm_map_mmio(phys, (need + 0xFFF) & ~0xFFFul);
    if (!cap) return false;
    op = (volatile uint32_t *)((volatile uint8_t *)cap + caplen);
    rt = (volatile uint32_t *)((volatile uint8_t *)cap + rtsoff);
    db = (volatile uint32_t *)((volatile uint8_t *)cap + dboff);
    csz = (hcc & 4) ? 64 : 32;
    /* take the controller from the BIOS (USB legacy support capability) */
    for (uint32_t xp = (hcc >> 16) & 0xFFFF; xp;) {
        volatile uint32_t *x = cap + xp;
        if ((*x & 0xFF) == 1) {
            if (*x & (1u << 16)) { *x |= (1u << 24); for (int i = 0; i < 100 && (*x & (1u << 16)); i++) msleep(10); }
            break;
        }
        uint32_t nx = (*x >> 8) & 0xFF; if (!nx) break; xp += nx;
    }
    op[0] &= ~1u;                                                           /* stop, then reset */
    for (int i = 0; i < 100 && !(op[1] & 1u); i++) msleep(10);
    op[0] |= 2u;
    for (int i = 0; i < 100 && (op[0] & 2u); i++) msleep(10);
    for (int i = 0; i < 100 && (op[1] & (1u << 11)); i++) msleep(10);
    if (op[1] & (1u << 11)) { slog("controller stuck in reset"); return false; }
    int ms = maxslots < MAXSLOT ? maxslots : MAXSLOT;
    uint32_t nsp = ((hcs2 >> 21) & 31) << 5 | ((hcs2 >> 27) & 31);
    if (nsp > 64) nsp = 64;
    arena_pages = 24 + (int)nsp + 1 + MAXSLOT * 5 + 16 + 1;
    arena = pmm_alloc_contig((size_t)arena_pages);
    if (!arena) { slog("no memory for DMA"); return false; }
    op[0x14 / 4] = 0;
    op[0x38 / 4] = (uint32_t)ms;                                            /* CONFIG: enabled slots */
    dcbaa = page_alloc();
    if (nsp) {
        uint64_t *arr = page_alloc();
        for (uint32_t i = 0; i < nsp; i++) { void *pg = page_alloc(); if (!pg) break; arr[i] = phys_of(pg); }
        dcbaa[0] = phys_of(arr);
    }
    uint64_t dp = phys_of(dcbaa);
    op[0x30 / 4] = (uint32_t)dp; op[0x34 / 4] = (uint32_t)(dp >> 32);
    ring_init(&cmdr, page_alloc());
    op[0x18 / 4] = (uint32_t)cmdr.phys | 1u; op[0x1C / 4] = (uint32_t)(cmdr.phys >> 32);
    evr = page_alloc(); evphys = phys_of(evr); evdeq = 0; evcycle = 1;
    uint64_t *erst = page_alloc();
    erst[0] = evphys; erst[1] = NTRB;
    rt[0x20 / 4 + 2] = 1;                                                   /* ERSTSZ */
    rt[0x20 / 4 + 6] = (uint32_t)evphys; rt[0x20 / 4 + 7] = (uint32_t)(evphys >> 32);
    uint64_t ep_ = phys_of(erst);
    rt[0x20 / 4 + 4] = (uint32_t)ep_; rt[0x20 / 4 + 5] = (uint32_t)(ep_ >> 32);   /* ERSTBA last */
    op[0] |= 1u;                                                            /* run */
    for (int i = 0; i < 100 && (op[1] & 1u); i++) msleep(10);
    {   /* mass-storage bounce buffer: 16 pages, 32 KB-aligned window inside it */
        uint8_t *blk = arena + (size_t)arena_used * 4096; arena_used += 16; memset(blk, 0, 16 * 4096);
        uint64_t bp = phys_of(blk); mphys = (bp + 0x7FFF) & ~0x7FFFull; mbuf = blk + (mphys - bp);
        cmdb = page_alloc(); cmdp = phys_of(cmdb);
    }
    ready = true;
    char msg[80]; ksnprintf(msg, sizeof msg, "controller up: %d ports, %d slots, ctx %d bytes", nports, ms, csz); slog(msg);
    msleep(100);                                                            /* let ports settle after power */
    for (int p = 0; p < nports && p < 32; p++) enumerate_port(p);
    if (!info[0]) kstrcpy_n(info, "no USB keyboard/mouse found on the root ports\n", sizeof info);
    return true;
}

void xhci_poll(void) {
    if (!ready) return;
    process_events();
    if (held && ticks >= next_rep) {                                        /* USB has no typematic: repeat in software */
        uint16_t k = usage_to_key(held, kbd_shift_down(), kbd_ctrl_down());
        if (k) kbd_inject(k);
        next_rep = ticks + 4;
    }
}
const char *xhci_info(void) { return ready ? info : "no xHCI controller\n"; }
