#include "kernel.h"

/* Linux GUI path: a Linux program asks for a window (gui_open), draws into its own XRGB32 buffer and
 * pushes it with gui_present; keyboard/mouse/close events come back through gui_event.
 * Syscalls run on worker threads, window-manager work happens on the main loop (gui_pump). */
#define GS_MAX 8
#define GEV_N  64
typedef struct { int type, a, b, c; } gev_t;           /* 1 key(a=ch) 2 move 3 press 4 release (a,b = x,y, c = buttons) 5 close 6 wheel(a) */

typedef struct gsurf {
    volatile int state;                                /* 0 free, 1 open requested, 2 open, 3 close requested */
    window_t *win;
    uint32_t *pix;
    int w, h;
    int owner;
    char title[32];
    gev_t ev[GEV_N]; volatile uint32_t eh, et;
    volatile bool dirty;
} gsurf_t;
static gsurf_t gs[GS_MAX];

static void push(gsurf_t *s, int type, int a, int b, int c) {
    if (s->eh - s->et >= GEV_N) return;
    gev_t *e = &s->ev[s->eh % GEV_N];
    e->type = type; e->a = a; e->b = b; e->c = c;
    s->eh++;
}

static void g_draw(window_t *w, int cx, int cy) {
    gsurf_t *s = &gs[*(int *)w->priv];
    if (s->pix) gfx_blit(cx, cy, s->w, s->h, s->pix);
}
static void g_key(window_t *w, int ch) { push(&gs[*(int *)w->priv], 1, ch, 0, 0); }
static void g_mouse(window_t *w, int lx, int ly, int buttons, int ev) { push(&gs[*(int *)w->priv], ev == 0 ? 2 : ev == 1 ? 3 : 4, lx, ly, buttons); }
static void g_wheel(window_t *w, int dz) { push(&gs[*(int *)w->priv], 6, dz, 0, 0); }
static void g_destroy(window_t *w) {                    /* the user closed the window */
    gsurf_t *s = &gs[*(int *)w->priv];
    s->win = NULL;
    push(s, 5, 0, 0, 0);
}
static bool g_poll(window_t *w) {
    gsurf_t *s = &gs[*(int *)w->priv];
    bool d = s->dirty; s->dirty = false; return d;
}

bool gui_pump(void) {                                   /* main loop */
    bool d = false;
    for (int i = 0; i < GS_MAX; i++) {
        gsurf_t *s = &gs[i];
        if (s->state == 1) {
            window_t *w = kzalloc(sizeof *w);
            int *id = kmalloc(sizeof(int));
            if (w && id) {
                *id = i;
                w->x = 200 + i * 30; w->y = BAR_H + 60 + i * 24;
                w->w = s->w + 2; w->h = s->h + TITLE_H + 1;
                kstrcpy_n(w->title, s->title, sizeof w->title);
                w->priv = id; w->draw = g_draw; w->key = g_key; w->mouse = g_mouse; w->wheel = g_wheel;
                w->destroy = g_destroy; w->poll = g_poll;
                s->win = w;
                wm_open(w);
                w->app = APP_TERMINAL;                  /* dock group: none better yet */
                w->app = -1;
                s->state = 2; d = true;
            } else { kfree(w); kfree(id); s->state = 0; kfree(s->pix); s->pix = NULL; }
        } else if (s->state == 3) {
            if (s->win) { window_t *w = s->win; s->win = NULL; wm_close(w); }
            kfree(s->pix); s->pix = NULL;
            s->state = 0; d = true;
        }
    }
    return d;
}

/* ---- syscall side ---- */
int gui_open(int owner, int w, int h, const char *title) {
    if (w < 16 || h < 16 || w > 960 || h > 700) return -22;
    for (int i = 0; i < GS_MAX; i++) {
        gsurf_t *s = &gs[i];
        if (s->state) continue;
        uint32_t *pix = kzalloc((size_t)w * h * 4);
        if (!pix) return -12;
        s->pix = pix; s->w = w; s->h = h; s->owner = owner; s->eh = s->et = 0; s->win = NULL;
        kstrcpy_n(s->title, title, sizeof s->title);
        s->state = 1;
        for (int t = 0; t < 400 && s->state == 1; t++) sched_sleep_ms(5);
        if (s->state != 2) return -12;
        return i;
    }
    return -24;
}
static gsurf_t *get(int h, int owner) {
    if (h < 0 || h >= GS_MAX || gs[h].state != 2 || gs[h].owner != owner) return NULL;
    return &gs[h];
}
int gui_present(int h, int owner, const uint32_t *src, int w, int ht) {
    gsurf_t *s = get(h, owner);
    if (!s) return -9;
    if (w > s->w) w = s->w;
    if (ht > s->h) ht = s->h;
    for (int y = 0; y < ht; y++) memcpy(s->pix + (size_t)y * s->w, src + (size_t)y * w, (size_t)w * 4);
    s->dirty = true;
    return 0;
}
int gui_event(int h, int owner, int *out, int timeout_ms) {         /* out[4]; 1 = event, 0 = none */
    gsurf_t *s = get(h, owner);
    if (!s) return -9;
    uint64_t end = ticks + (uint64_t)timeout_ms / 10;
    for (;;) {
        if (s->eh != s->et) {
            gev_t *e = &s->ev[s->et % GEV_N];
            out[0] = e->type; out[1] = e->a; out[2] = e->b; out[3] = e->c;
            s->et++;
            return 1;
        }
        if (!s->win && s->state == 2) { out[0] = 5; out[1] = out[2] = out[3] = 0; return 1; }
        if (timeout_ms == 0 || (timeout_ms > 0 && ticks >= end)) return 0;
        sched_sleep_ms(5);
    }
}
void gui_close(int h, int owner) { gsurf_t *s = get(h, owner); if (s) s->state = 3; }
void gui_close_owner(int owner) { for (int i = 0; i < GS_MAX; i++) if (gs[i].state == 2 && gs[i].owner == owner) gs[i].state = 3; }
