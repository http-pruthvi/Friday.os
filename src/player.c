#include "kernel.h"

/* Media Player: chiptune tunes built into the kernel + 16-bit PCM .WAV files from /MUSIC. */
#define DEF_PW 440                       /* default content size */
#define DEF_PH 400
#define LIST_Y 222
#define ROW 22
#define MAXI 10

typedef struct {
    uint32_t dir;
    struct { bool tune; int idx; char name[16]; } it[MAXI];
    int n, sel, drag;
    int cw, ch;                       /* content size (the window is resizable) */
} pl_t;

static void play_item(pl_t *p, int i) {
    if (i < 0 || i >= p->n) return;
    p->sel = i;
    if (p->it[i].tune) { audio_play_tune(p->it[i].idx); return; }
    fs_dirent_t e;
    if (!fs_find(p->dir, p->it[i].name, &e) || e.is_dir || e.size < 44 || e.size > (8u << 20)) return;
    uint8_t *buf = kmalloc(e.size);
    if (!buf) return;
    if (fs_read_file(e.cluster, e.size, buf, e.size) != (int)e.size) { kfree(buf); return; }
    audio_play_wav(buf, e.size, p->it[i].name);
}

static bool is_wav(const char *s) {
    size_t n = kstrlen(s);
    return n > 4 && s[n-4] == '.' && (s[n-3] | 32) == 'w' && (s[n-2] | 32) == 'a' && (s[n-1] | 32) == 'v';
}

static void scan(pl_t *p) {
    p->n = 0;
    for (int i = 0; i < tune_count() && p->n < MAXI; i++) { p->it[p->n].tune = true; p->it[p->n].idx = i; p->n++; }
    static fs_dirent_t ents[48];
    int c = fs_list(p->dir, ents, 48);
    for (int i = 0; i < c && p->n < MAXI; i++)
        if (!ents[i].is_dir && is_wav(ents[i].name)) {
            p->it[p->n].tune = false; kstrcpy_n(p->it[p->n].name, ents[i].name, 16); p->n++;
        }
}

static void fmt_time(char *o, int ms) { ksnprintf(o, 12, "%d:%02d", ms / 60000, ms / 1000 % 60); }

static void circle_btn(int cx, int cy, int r, uint32_t col) { gfx_circle(cx, cy, r, col, 255); }

static void pl_resize(window_t *w, int cw, int ch) {
    pl_t *p = w->priv;
    p->cw = cw; p->ch = ch;
}

static void pl_draw(window_t *w, int cx, int cy) {
    pl_t *p = w->priv;
    const int PW = p->cw, PH = p->ch, vx = PW - 170;           /* vx = left end of the volume slider */
    w->animate = audio_playing();
    if (audio_ended()) play_item(p, (p->sel + 1) % p->n);
    gfx_fill_rect(cx, cy, PW, PH, COL_WIN);

    /* visualiser */
    gfx_rrect_v(cx + 14, cy + 14, PW - 28, 84, 14, 0x005E5CE6, 0x001C1F4A, 255);
    for (int i = 0; i < 16; i++) {
        int lv = audio_level(15 - i); if (lv > 100) lv = 100;
        int h = 6 + lv * 62 / 100;
        int bx = cx + 30 + i * ((PW - 60) / 16);
        gfx_rrect_v(bx, cy + 90 - h, 14, h, 5, 0x0064D2FF, 0x00BF5AF2, 255);
    }
    if (!audio_ready()) {
        gfx_rrect(cx + 14, cy + 14, PW - 28, 84, 14, 0x00000000, 150);
        gfx_text_c(&font_ub, cx + PW / 2, cy + 34, "No audio device found", 0x00FFFFFE);
        gfx_text_c(&font_ui, cx + PW / 2, cy + 58, "VirtualBox: Settings > Audio > Intel HD Audio or ICH AC97", 0x00D4DCEE);
    }

    /* title and progress */
    gfx_text(&font_med, cx + 16, cy + 108, audio_title(), COL_INK);
    int pos = audio_pos_ms(), len = audio_len_ms();
    char t1[12], t2[12], tt[28];
    fmt_time(t1, pos);
    gfx_rrect(cx + 16, cy + 142, PW - 32, 6, 3, 0x00DCDEE3, 255);
    if (len > 0) {
        int fw = (PW - 32) * (pos < len ? pos : len) / len; if (fw < 6) fw = 6;
        gfx_rrect(cx + 16, cy + 142, fw, 6, 3, COL_ACC, 255);
        fmt_time(t2, len); ksnprintf(tt, sizeof tt, "%s / %s", t1, t2);
    } else ksnprintf(tt, sizeof tt, "%s", t1);
    gfx_text(&font_sm, cx + 16, cy + 154, tt, COL_INK2);

    /* transport */
    int mx = cx + 130, my = cy + 188;
    circle_btn(mx - 56, my, 16, 0x00E6E8EE);
    gfx_text_c(&font_ub, mx - 55, my - 8, "<<", COL_INK);
    circle_btn(mx, my, 22, COL_ACC);
    if (audio_playing()) { gfx_rrect(mx - 8, my - 9, 5, 18, 2, 0x00FFFFFF, 255); gfx_rrect(mx + 3, my - 9, 5, 18, 2, 0x00FFFFFF, 255); }
    else for (int i = 0; i < 20; i++) gfx_fill_rect(mx - 5, my - 10 + i, 15 - (i < 10 ? 10 - i : i - 10) * 15 / 10, 1, 0x00FFFFFF);
    circle_btn(mx + 56, my, 16, 0x00E6E8EE);
    gfx_text_c(&font_ub, mx + 57, my - 8, ">>", COL_INK);

    /* volume */
    gfx_text(&font_sm, cx + vx, cy + 168, "Volume", COL_INK2);
    gfx_rrect(cx + vx, cy + 190, 150, 6, 3, 0x00DCDEE3, 255);
    int vw = 150 * audio_volume() / 100; if (vw < 6) vw = 6;
    gfx_rrect(cx + vx, cy + 190, vw, 6, 3, COL_ACC, 255);
    gfx_circle(cx + vx + vw - 3, cy + 193, 8, 0x00FFFFFF, 255);
    gfx_rrect_border(cx + vx + vw - 11, cy + 185, 16, 16, 8, 0x00000000, 40);

    /* list */
    gfx_fill_rect(cx, cy + LIST_Y - 10, PW, 1, COL_LINE);
    for (int i = 0; i < p->n; i++) {
        int y = cy + LIST_Y + i * ROW;
        if (y + ROW > cy + PH) break;                          /* clipped by the window height */
        bool cur = (i == p->sel);
        if (cur) gfx_rrect(cx + 8, y, PW - 16, ROW - 2, 7, COL_PILL, 255);
        const char *nm = p->it[i].tune ? tune_name(p->it[i].idx) : p->it[i].name;
        gfx_text(&font_ui, cx + 20, y + 2, nm, COL_INK);
        gfx_text(&font_sm, cx + PW - 20 - gfx_text_w(&font_sm, p->it[i].tune ? "chiptune" : "WAV"), y + 4,
                 p->it[i].tune ? "chiptune" : "WAV", COL_INK2);
    }
}

static void set_vol(pl_t *p, int lx) { audio_set_volume((lx - (p->cw - 170)) * 100 / 150); }

static void pl_mouse(window_t *w, int lx, int ly, int buttons, int ev) {
    pl_t *p = w->priv; (void)buttons;
    if (p->drag) { set_vol(p, lx); if (ev == 2) p->drag = 0; return; }
    if (ev != 1) return;
    int mx = 130, my = 188 - 0;
    if (ly >= 176 && ly < 204 && lx >= p->cw - 178) { p->drag = 1; set_vol(p, lx); return; }
    int dx = lx - mx, dy = ly - my;
    if (dx * dx + dy * dy <= 22 * 22) {                       /* play / pause */
        if (!audio_playing() && audio_pos_ms() == 0 && !audio_paused()) play_item(p, p->sel);
        else audio_pause(!audio_paused());
        return;
    }
    dx = lx - (mx - 56);
    if (dx * dx + dy * dy <= 16 * 16) { play_item(p, (p->sel + p->n - 1) % p->n); return; }
    dx = lx - (mx + 56);
    if (dx * dx + dy * dy <= 16 * 16) { play_item(p, (p->sel + 1) % p->n); return; }
    if (ly >= LIST_Y && ly < p->ch) { int i = (ly - LIST_Y) / ROW; if (i < p->n) play_item(p, i); }
}

static void pl_key(window_t *w, int ch) {
    pl_t *p = w->priv;
    if (ch == ' ') audio_pause(!audio_paused());
    else if (ch == KEY_DOWN || ch == KEY_RIGHT) play_item(p, (p->sel + 1) % p->n);
    else if (ch == KEY_UP || ch == KEY_LEFT) play_item(p, (p->sel + p->n - 1) % p->n);
    else if (ch == '+' || ch == '=') audio_set_volume(audio_volume() + 10);
    else if (ch == '-') audio_set_volume(audio_volume() - 10);
}

window_t *app_player(int x, int y, uint32_t dir, const char *name) {
    window_t *w = kzalloc(sizeof *w);
    pl_t *p = kzalloc(sizeof *p);
    if (!w || !p) { kfree(w); kfree(p); return NULL; }
    p->dir = dir;
    if (!dir) {
        fs_dirent_t e;
        p->dir = fs_root();
        if (fs_find(fs_root(), "MUSIC", &e) && e.is_dir) p->dir = e.cluster;
    }
    scan(p);
    if (name) for (int i = 0; i < p->n; i++) if (!p->it[i].tune && !kstrcmp(p->it[i].name, name)) { play_item(p, i); break; }
    p->cw = DEF_PW; p->ch = DEF_PH;
    w->x = x; w->y = y; w->w = DEF_PW + 2; w->h = DEF_PH + TITLE_H + 1;
    w->resize = pl_resize; w->minw = 400; w->minh = LIST_Y + 2 * ROW;
    kstrcpy_n(w->title, "Music", sizeof w->title);
    w->draw = pl_draw; w->mouse = pl_mouse; w->key = pl_key; w->priv = p;
    return w;
}
