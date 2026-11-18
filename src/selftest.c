/* Kernel self-test: `selftest` in the Terminal. Every check prints "TEST name ... PASS/FAIL"; the last line is
 * "SELFTEST: passed/total". tests/run_tests.py (make test) reads the serial mirror of that output. */
#include "kernel.h"
#include "ui.h"
#include "pki.h"
#include "crypto.h"

static int total, passed;
static void (*out)(const char *);

static void check(const char *name, bool ok) {
    char m[96];
    total++; if (ok) passed++;
    ksnprintf(m, sizeof m, "TEST %s ... %s\n", name, ok ? "PASS" : "FAIL");
    out(m);
}

static void t_strings(void) {
    char b[64];
    check("kstrlen", kstrlen("friday") == 6 && kstrlen("") == 0);
    check("kstrcmp", kstrcmp("abc", "abc") == 0 && kstrcmp("abc", "abd") < 0 && kstrcmp("b", "a") > 0);
    check("kstrncmp", kstrncmp("abcdef", "abcxyz", 3) == 0 && kstrncmp("abcdef", "abcxyz", 4) != 0);
    ksnprintf(b, sizeof b, "%d|%u|%x|%s|%c|%05d|%%", -42, 42u, 255, "ok", 'Z', 7);
    check("ksnprintf formats", !kstrcmp(b, "-42|42|ff|ok|Z|00007|%"));
    ksnprintf(b, 5, "%s", "truncated");
    check("ksnprintf truncates", kstrlen(b) == 4);
}

static void t_memory(void) {
    uint64_t before = mem_free_kb();
    void *p[100];
    bool ok = true;
    for (int i = 0; i < 100; i++) { p[i] = pmm_alloc_contig(1); if (!p[i]) ok = false; }
    for (int i = 0; i < 100 && ok; i++) for (int j = i + 1; j < 100; j++) if (p[i] == p[j]) ok = false;
    check("pmm 100 distinct pages", ok && before - mem_free_kb() == 400);
    for (int i = 0; i < 100; i++) if (p[i]) pmm_free(p[i], 1);
    check("pmm free restores count", mem_free_kb() == before);
    void *c = pmm_alloc_contig(16);
    check("pmm 16 contiguous pages", c != NULL);
    if (c) pmm_free(c, 16);
    check("pmm free after contiguous", mem_free_kb() == before);

    uint8_t *h[64];
    ok = true;
    for (int i = 0; i < 64; i++) {
        size_t n = 16 + (size_t)i * 37;
        h[i] = kmalloc(n);
        if (!h[i]) { ok = false; continue; }
        memset(h[i], i + 1, n);
    }
    for (int i = 0; i < 64; i++) {
        size_t n = 16 + (size_t)i * 37;
        if (h[i]) { for (size_t k = 0; k < n; k++) if (h[i][k] != (uint8_t)(i + 1)) ok = false; kfree(h[i]); }
    }
    check("heap alloc/fill/verify/free", ok);
    uint8_t *z = kzalloc(5000);
    bool zero = z != NULL;
    for (int i = 0; z && i < 5000; i++) if (z[i]) zero = false;
    check("kzalloc is zeroed", zero);
    kfree(z);
}

static void t_time(void) {
    uint64_t t0 = ticks;
    for (volatile uint64_t i = 0; i < 4000000 && ticks == t0; i++) __asm__ volatile ("pause");
    check("timer ticks advance", ticks != t0);
    int y, mo, d;
    rtc_date(&y, &mo, &d);
    check("rtc date sane", y >= 2024 && y < 2100 && mo >= 1 && mo <= 12 && d >= 1 && d <= 31);
}

static void t_fs(void) {
    fs_dirent_t e;
    uint32_t u = 0;
    if (fs_find(fs_root(), "U", &e) && e.is_dir) u = e.cluster;
    check("fs: /U exists", u != 0);
    if (!u) return;
    static const char data[] = "friday os self test file 0123456789";
    uint8_t *big = kmalloc(20000);                           /* spans several clusters */
    for (int i = 0; big && i < 20000; i++) big[i] = (uint8_t)(i * 7 + 3);

    check("fs: create short name", fs_write_file(u, "SELFTEST.TMP", data, sizeof data));
    bool found = fs_find(u, "SELFTEST.TMP", &e) && e.size == sizeof data;
    char rd[64] = { 0 };
    check("fs: read back", found && fs_read_file(e.cluster, e.size, rd, sizeof rd - 1) == (int)sizeof data && !kstrcmp(rd, data));

    check("fs: create long name", fs_write_file(u, "Self Test Long Name.tmp", data, sizeof data));
    check("fs: find long name (case-insensitive)", fs_find(u, "self test long name.TMP", &e) && e.size == sizeof data);

    bool bigok = big && fs_write_file(u, "SELFBIG.TMP", big, 20000);
    uint8_t *rb = kmalloc(20000);
    bool cmp = bigok && rb && fs_find(u, "SELFBIG.TMP", &e) && e.size == 20000 && fs_read_file(e.cluster, e.size, rb, 20000) == 20000;
    for (int i = 0; cmp && i < 20000; i++) if (rb[i] != big[i]) cmp = false;
    check("fs: 20 KB multi-cluster round trip", cmp);

    check("fs: overwrite smaller", fs_write_file(u, "SELFBIG.TMP", data, sizeof data) && fs_find(u, "SELFBIG.TMP", &e) && e.size == sizeof data);

    check("fs: delete short", fs_delete(u, "SELFTEST.TMP") && !fs_find(u, "SELFTEST.TMP", &e));
    check("fs: delete long", fs_delete(u, "Self Test Long Name.tmp") && !fs_find(u, "Self Test Long Name.tmp", &e));
    check("fs: delete big", fs_delete(u, "SELFBIG.TMP") && !fs_find(u, "SELFBIG.TMP", &e));
    check("fs: refuses bad name", !fs_write_file(u, "bad:name?.txt", data, sizeof data));
    kfree(big); kfree(rb);
}

static void t_crypto(void) {                                  /* RFC 8439 section 2.8.2 vector */
    uint8_t key[32], nonce[12] = { 7, 0, 0, 0, 0x40, 0x41, 0x42, 0x43, 0x44, 0x45, 0x46, 0x47 };
    static const uint8_t aad[12] = { 0x50, 0x51, 0x52, 0x53, 0xc0, 0xc1, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7 };
    static const uint8_t pt[] = "Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the future, sunscreen would be it.";
    static const uint8_t c0[8] = { 0xd3, 0x1a, 0x8d, 0x34, 0x64, 0x8e, 0x60, 0xdb };
    static const uint8_t tg[16] = { 0x1a, 0xe1, 0x0b, 0x59, 0x4f, 0x09, 0xe2, 0x6a, 0x7e, 0x90, 0x2e, 0xcb, 0xd0, 0x60, 0x06, 0x91 };
    uint8_t ct[sizeof pt], tag[16], back[sizeof pt];
    for (int i = 0; i < 32; i++) key[i] = (uint8_t)(0x80 + i);
    chapoly_seal(key, nonce, aad, 12, pt, sizeof pt - 1, ct, tag);
    check("crypto: ChaCha20-Poly1305 matches RFC 8439 vector", !memcmp(ct, c0, 8) && !memcmp(tag, tg, 16));
    check("crypto: ChaCha20-Poly1305 open round-trips", chapoly_open(key, nonce, aad, 12, ct, sizeof pt - 1, back, tag) && !memcmp(back, pt, sizeof pt - 1));
    ct[5] ^= 1;
    check("crypto: ChaCha20-Poly1305 rejects tampering", !chapoly_open(key, nonce, aad, 12, ct, sizeof pt - 1, back, tag));
}

static void t_p256(void) {                                    /* RFC 5903 section 8.1 (256-bit random ECP group) */
    static const uint8_t i_[32] = { 0xc8, 0x8f, 0x01, 0xf5, 0x10, 0xd9, 0xac, 0x3f, 0x70, 0xa2, 0x92, 0xda, 0xa2, 0x31, 0x6d, 0xe5, 0x44, 0xe9, 0xaa, 0xb8, 0xaf, 0xe8, 0x40, 0x49, 0xc6, 0x2a, 0x9c, 0x57, 0x86, 0x2d, 0x14, 0x33 };
    static const uint8_t r_[32] = { 0xc6, 0xef, 0x9c, 0x5d, 0x78, 0xae, 0x01, 0x2a, 0x01, 0x11, 0x64, 0xac, 0xb3, 0x97, 0xce, 0x20, 0x88, 0x68, 0x5d, 0x8f, 0x06, 0xbf, 0x9b, 0xe0, 0xb2, 0x83, 0xab, 0x46, 0x47, 0x6b, 0xee, 0x53 };
    static const uint8_t gix[32] = { 0xda, 0xd0, 0xb6, 0x53, 0x94, 0x22, 0x1c, 0xf9, 0xb0, 0x51, 0xe1, 0xfe, 0xca, 0x57, 0x87, 0xd0, 0x98, 0xdf, 0xe6, 0x37, 0xfc, 0x90, 0xb9, 0xef, 0x94, 0x5d, 0x0c, 0x37, 0x72, 0x58, 0x11, 0x80 };
    static const uint8_t grx[32] = { 0xd1, 0x2d, 0xfb, 0x52, 0x89, 0xc8, 0xd4, 0xf8, 0x12, 0x08, 0xb7, 0x02, 0x70, 0x39, 0x8c, 0x34, 0x22, 0x96, 0x97, 0x0a, 0x0b, 0xcc, 0xb7, 0x4c, 0x73, 0x6f, 0xc7, 0x55, 0x44, 0x94, 0xbf, 0x63 };
    static const uint8_t zz[32] = { 0xd6, 0x84, 0x0f, 0x6b, 0x42, 0xf6, 0xed, 0xaf, 0xd1, 0x31, 0x16, 0xe0, 0xe1, 0x25, 0x65, 0x20, 0x2f, 0xef, 0x8e, 0x9e, 0xce, 0x7d, 0xce, 0x03, 0x81, 0x24, 0x64, 0xd0, 0x4b, 0x94, 0x42, 0xde };
    uint8_t pa[65], pb[65], sa[32], sb[32], bad[65];
    bool ok1 = p256_ecdh(i_, NULL, pa, sa), ok2 = p256_ecdh(r_, NULL, pb, sb);
    check("p256: public keys match RFC 5903", ok1 && ok2 && pa[0] == 4 && !memcmp(pa + 1, gix, 32) && !memcmp(pb + 1, grx, 32));
    ok1 = p256_ecdh(i_, pb, pa, sa); ok2 = p256_ecdh(r_, pa, pb, sb);
    check("p256: ECDH shared secret matches RFC 5903 on both sides", ok1 && ok2 && !memcmp(sa, zz, 32) && !memcmp(sb, zz, 32));
    memcpy(bad, pb, 65); bad[40] ^= 1;
    check("p256: point not on the curve is rejected", !p256_ecdh(i_, bad, pa, sa));
}

static void t_hpet(void) {
    uint64_t h0 = hpet_mono_ns();
    if (!h0) { check("hpet: absent on this machine (skipped)", true); return; }
    uint64_t t0 = ticks; while (ticks < t0 + 11) { __asm__ volatile ("pause"); }      /* 10-11 ticks = 100-110 ms */
    uint64_t h1 = hpet_mono_ns();
    check("hpet: counter runs and agrees with the 100 Hz tick (90..160 ms for 10 ticks)", h1 > h0 && h1 - h0 >= 90000000ULL && h1 - h0 <= 160000000ULL);
    uint64_t a = hpet_mono_ns(), b = hpet_mono_ns(), c = hpet_mono_ns();
    check("hpet: monotonic, finer than a tick", b >= a && c >= b && c - a < 1000000ULL);
}

static void t_ui(void) {
    ui_hscroll_t h = { .x = 10, .y = 100, .w = 300, .total = 600, .view = 300, .pos = 0 };
    ui_hscroll_mouse(&h, 290, 105, 1, 1);                                 /* press on the track near the right end: thumb jumps there */
    bool right = h.pos == 300;
    ui_hscroll_mouse(&h, 10, 105, 1, 0);                                  /* drag to the far left */
    bool left = h.pos == 0;
    bool end = ui_hscroll_mouse(&h, 10, 105, 0, 2) && !h.drag;            /* release ends the drag */
    ui_hscroll_t none = { .x = 0, .y = 0, .w = 300, .total = 100, .view = 300 };
    check("ui: horizontal scrollbar jumps, drags, releases; ignores content that fits", right && left && end && !ui_hscroll_mouse(&none, 5, 5, 1, 1));
    { char fb[48]; ksnprintf(fb, sizeof fb, "[%-5s][%5s][%-4d][%4d][%s]", "ab", "cd", 7, 8, "x");
      check("ksnprintf: %-5s %5s %-4d left/right justify", !kstrcmp(fb, "[ab   ][   cd][7   ][   8][x]")); }
    check("ui: tabs: equal widths, hit outside gives -1", ui_tabs_hit(0, 0, 300, 3, 5, 10) == 0 && ui_tabs_hit(0, 0, 300, 3, 150, 10) == 1 && ui_tabs_hit(0, 0, 300, 3, 299, 10) == 2 && ui_tabs_hit(0, 0, 300, 3, 300, 10) == -1 && ui_tabs_hit(0, 0, 300, 3, 5, UI_TABS_H) == -1 && ui_tabs_hit(0, 0, 300, 0, 5, 5) == -1);
    static const char *const cit[3] = { "a", "b", "c" };
    ui_combo_t cb = { .items = cit, .n = 3, .sel = 0, .open = false, .hot = -1 };
    int r1 = ui_combo_mouse(&cb, 10, 10, 100, 20, 20, 1, 1);               /* click on the box opens the list */
    bool opened = r1 == -1 && cb.open;
    int r2 = ui_combo_mouse(&cb, 10, 10, 100, 20, 10 + UI_COMBO_H + 2 + 4 + 24 * 2 + 5, 1, 1);   /* click on the third row picks it */
    bool picked = r2 == 1 && cb.sel == 2 && !cb.open;
    int r3 = ui_combo_mouse(&cb, 10, 10, 100, 20, 20, 1, 1); int r4 = ui_combo_mouse(&cb, 10, 10, 100, 300, 300, 1, 1);   /* open, then click elsewhere: closes, swallowed */
    bool closed = r3 == -1 && r4 == -1 && !cb.open && cb.sel == 2;
    bool outside = ui_combo_mouse(&cb, 10, 10, 100, 300, 300, 1, 1) == 0;     /* closed list ignores clicks elsewhere */
    check("ui: combo opens, picks, closes on outside click, ignores clicks when closed", opened && picked && closed && outside);
    ui_combo_t kc = { .items = cit, .n = 3, .sel = 0, .open = false, .hot = -1 };
    bool k1 = ui_combo_key(&kc, 'x') == 0 && ui_combo_key(&kc, KEY_DOWN) == -1 && kc.open && kc.hot == 0;
    ui_combo_key(&kc, KEY_DOWN); ui_combo_key(&kc, KEY_DOWN); ui_combo_key(&kc, KEY_DOWN);           /* stops at the last row */
    bool k2 = kc.hot == 2 && ui_combo_key(&kc, 10) == 1 && kc.sel == 2 && !kc.open;
    ui_combo_key(&kc, 10); ui_combo_key(&kc, KEY_UP); bool k3 = kc.hot == 1 && ui_combo_key(&kc, 27) == -1 && !kc.open && kc.sel == 2;
    check("ui: combo keyboard: open, move (clamped), pick, escape keeps the selection", k1 && k2 && k3);
    check("ui: radio hit area covers button and label", ui_radio_hit(10, 10, "Label", 12, 12) && ui_radio_hit(10, 10, "Label", 40, 20) && !ui_radio_hit(10, 10, "Label", 9, 12));
    check("ui: check box hit area covers box and label", ui_check_hit(10, 10, "Label", 12, 12) && ui_check_hit(10, 10, "Label", 40, 20) && !ui_check_hit(10, 10, "Label", 9, 12) && !ui_check_hit(10, 10, "Label", 12, 31));
}

static void t_disk(void) {
    unsigned h0, m0, h1, m1;
    static uint8_t a[512], b[512];
    disk_cache_stats(&h0, &m0);
    bool r1 = disk_read(0, 1, a), r2 = disk_read(0, 1, b);
    disk_cache_stats(&h1, &m1);
    check("disk: read sector 0 twice, same data", r1 && r2 && !memcmp(a, b, 512));
    check("disk: second read hits the block cache", h1 > h0);
    check("disk: sector 0 has boot signature 55AA", a[510] == 0x55 && a[511] == 0xAA);
}

static void t_sched(void) {
    thread_info_t info[16];
    int n = sched_snapshot(info, 16);
    check("sched: snapshot lists threads", n >= 1);
    check("sched: kernel thread is normal priority", n >= 1 && info[0].pri == 0);
    check("sched: set priority on missing thread fails", !sched_set_pri(99999, 1));
}

int selftest_run(void (*output)(const char *)) {
    out = output; total = passed = 0;
    out("SELFTEST: start\n");
    t_strings(); t_memory(); t_time(); t_fs(); t_crypto(); t_p256(); t_hpet(); t_ui(); t_disk(); t_sched();
    char m[64];
    ksnprintf(m, sizeof m, "SELFTEST: %d/%d passed\n", passed, total);
    out(m);
    return total - passed;
}
