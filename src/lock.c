#include "kernel.h"
#include "crypto.h"

/* Lock screen / login. A password (optional) is stored salted + iterated SHA-256 in /LOCK.CFG (16-byte salt + 32-byte hash).
 * With a password set the OS starts locked. Ctrl+Shift+L or Settings locks it. Forgot it: delete LOCK.CFG from another OS. */

enum { LK_OFF, LK_LOCKED, LK_SET1, LK_SET2 };
#define PW_MAX 32
#define CFG "LOCK.CFG"

static int mode = LK_OFF;
static bool have_pw, loaded;
static uint8_t salt[16], hash[32];
static char buf[PW_MAX + 1], first[PW_MAX + 1];
static int len, fails;
static uint64_t wait_until;
static const char *msg = "";

static void derive(const char *pw, uint8_t out[32]) {
    sha256_t c; sha256_init(&c);
    sha256_update(&c, salt, 16); sha256_update(&c, pw, kstrlen(pw)); sha256_final(&c, out);
    for (int i = 0; i < 2000; i++) { sha256_init(&c); sha256_update(&c, out, 32); sha256_update(&c, salt, 16); sha256_final(&c, out); }
}

static void load(void) {
    if (loaded) return;
    loaded = true;
    fs_dirent_t e;
    if (!fs_find(fs_root(), CFG, &e) || e.is_dir || e.size != 48) return;
    uint8_t tmp[48];
    if (fs_read_file(e.cluster, e.size, tmp, sizeof tmp) != 48) return;
    memcpy(salt, tmp, 16); memcpy(hash, tmp + 16, 32);
    have_pw = true;
}

static void store(const char *pw) {                      /* empty password = remove */
    if (!pw[0]) {
        fs_dirent_t e;
        if (fs_find(fs_root(), CFG, &e)) fs_delete(fs_root(), CFG);
        have_pw = false; return;
    }
    uint64_t t; __asm__ volatile ("rdtsc; shl $32, %%rdx; or %%rdx, %%rax" : "=a"(t) : : "rdx");
    int h, m, s; rtc_get(&h, &m, &s);
    for (int i = 0; i < 16; i++) { t = t * 6364136223846793005ULL + 1442695040888963407ULL + (uint64_t)(h * 3600 + m * 60 + s) + ticks; salt[i] = (uint8_t)(t >> 33); }
    derive(pw, hash);
    uint8_t tmp[48]; memcpy(tmp, salt, 16); memcpy(tmp + 16, hash, 32);
    fs_write_file(fs_root(), CFG, tmp, sizeof tmp);
    have_pw = true;
}

void lock_write_config(const char *pw) { store(pw); }
bool lock_active(void) { return mode != LK_OFF; }
bool lock_has_password(void) { load(); return have_pw; }

static void reset_input(void) { len = 0; buf[0] = 0; }

void lock_now(void) {
    load();
    mode = LK_LOCKED; reset_input(); msg = ""; fails = 0; wait_until = 0;
    wm_damage_all();
}
void lock_idle_check(void) {
    static const int mins[4] = { 0, 1, 5, 15 };
    if (!theme.lkidle || mode != LK_OFF) return;
    load();
    if (have_pw && ticks - last_input_tick > (uint64_t)mins[theme.lkidle] * 6000u) lock_now();
}
void lock_boot(void) { load(); if (have_pw) lock_now(); }
void lock_set_password(void) { load(); mode = LK_SET1; reset_input(); msg = ""; wm_damage_all(); }

bool lock_key(int ch) {
    if (mode == LK_OFF) return false;
    if (mode != LK_LOCKED && ch == 27) { mode = LK_OFF; wm_damage_all(); return true; }       /* cancel while changing the password */
    if (ch == 8) { if (len) buf[--len] = 0; }
    else if (ch == 10 || ch == 13) {
        if (mode == LK_LOCKED) {
            if (ticks < wait_until) { msg = "Too many attempts, please wait"; return true; }
            uint8_t h[32]; bool ok = true;
            if (have_pw) { derive(buf, h); for (int i = 0; i < 32; i++) if (h[i] != hash[i]) ok = false; }
            if (ok) { mode = LK_OFF; fails = 0; msg = ""; }
            else {
                fails++; msg = "Wrong password";
                if (fails >= 3) wait_until = ticks + (uint64_t)(fails - 2 > 6 ? 6 : fails - 2) * 500;   /* 5 s, 10 s ... capped at 30 s */
            }
            reset_input();
        } else if (mode == LK_SET1) {
            memcpy(first, buf, sizeof first); reset_input(); mode = LK_SET2; msg = "";
        } else {
            if (kstrcmp(first, buf)) { msg = "Passwords do not match"; mode = LK_SET1; reset_input(); }
            else {
                store(buf); mode = LK_OFF;
                notify("Lock screen", have_pw ? "Password set" : "Password removed");
            }
            memset(first, 0, sizeof first);
        }
    } else if (ch >= 32 && ch < 127 && len < PW_MAX) { buf[len++] = (char)ch; buf[len] = 0; }
    wm_damage_all();
    return true;
}

void lock_draw(void) {
    int W = (int)fb.width, H = (int)fb.height;
    gfx_fill_rect_a(0, 0, W, H, 0x00101018, theme.lkdim ? 235 : 120);
    int tw;
    if (theme.lkclock && (theme.lkdim || !theme.bigclk)) {      /* the desktop clock already shows through when it is on and the background is Dim */
        int h, m, sec; rtc_get(&h, &m, &sec);
        char tb[8]; ksnprintf(tb, sizeof tb, "%02d:%02d", h, m);
        tw = gfx_text_w(&font_huge, tb);
        gfx_text(&font_huge, (W - tw) / 2, H / 2 - 262, tb, 0x00FFFFFE);
    }
    if (theme.lkname) {
        const char *nm = theme.user[0] ? theme.user : "Friday";
        int ax = W / 2, ay = H / 2 - 125;
        gfx_circle(ax, ay, 22, 0x00FFFFFF, 70);
        char ini[2] = { nm[0] >= 'a' && nm[0] <= 'z' ? (char)(nm[0] - 32) : nm[0], 0 };
        gfx_text(&font_med, ax - gfx_text_w(&font_med, ini) / 2, ay - 9, ini, 0x00FFFFFE);
        gfx_text(&font_ub, ax - gfx_text_w(&font_ub, nm) / 2, H / 2 - 98, nm, 0x00FFFFFE);
    }
    const char *title = mode == LK_LOCKED ? "Friday OS is locked" : mode == LK_SET1 ? "Choose a new password" : "Type it again to confirm";
    tw = gfx_text_w(&font_med, title);
    gfx_text(&font_med, (W - tw) / 2, H / 2 - 70, title, 0x00FFFFFE);
    int fw = 300, fx = (W - fw) / 2, fy = H / 2 - 30;
    gfx_rrect(fx, fy, fw, 44, 22, 0x00FFFFFF, 60);
    gfx_rrect_border(fx, fy, fw, 44, 22, 0x00FFFFFF, 140);
    int n = len > 20 ? 20 : len;
    for (int i = 0; i < n; i++) gfx_circle(fx + 24 + i * 13, fy + 22, 4, 0x00FFFFFF, 255);
    if ((ticks / 50) & 1) gfx_fill_rect(fx + 22 + n * 13, fy + 12, 2, 20, 0x00FFFFFF);
    const char *hint = mode == LK_LOCKED ? (have_pw ? "Enter password, then press Enter" : "No password set, press Enter") : "Enter to continue (empty = no password), Esc to cancel";
    char wbuf[48];
    if (mode == LK_LOCKED && ticks < wait_until) { ksnprintf(wbuf, sizeof wbuf, "Try again in %d s", (int)((wait_until - ticks + 99) / 100)); hint = wbuf; }
    tw = gfx_text_w(&font_ui, hint);
    gfx_text(&font_ui, (W - tw) / 2, fy + 62, hint, 0x00D0D0E0);
    if (msg[0]) { tw = gfx_text_w(&font_ub, msg); gfx_text(&font_ub, (W - tw) / 2, fy + 90, msg, 0x00FF8A80); }
}
