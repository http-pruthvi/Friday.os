#include "kernel.h"

#define MAX_WIN 16
#define SURF_W  1000
#define SURF_H  760

static window_t *z[MAX_WIN];           /* z-order, back to front */
static int zn;
static uint32_t *surf;                 /* offscreen window surface */

static window_t *dragging;
static int drag_dx, drag_dy;
static window_t *resizing; static int rs_dx, rs_dy;
static window_t *capture;              /* window receiving a held-button stroke */
static int prev_buttons;

const char *app_names[NAPPS] = { "Terminal", "Paint", "About", "Tasks", "Files", "Notepad", "Breakout", "Settings", "Photos", "Music", "Browser", "Packages", "Writer", "Sheets", "Slides", "Code", "Installer", "Friday AI" };

void wm_init(void) {
    surf = kmalloc((size_t)SURF_W * SURF_H * 4);
    desk_init();
}

void wm_open(window_t *w) {
    if (zn < MAX_WIN) { w->app = -1; w->born = ticks; z[zn++] = w; } else { if (w->destroy) w->destroy(w); kfree(w->priv); kfree(w); }
}

bool wm_alive(window_t *w) { for (int i = 0; i < zn; i++) if (z[i] == w) return true; return false; }

bool wm_poll(void) {
    bool d = false;
    for (int i = 0; i < zn; i++) if (z[i]->poll && z[i]->poll(z[i])) d = true;
    for (int i = 0; i < zn; i++) if (z[i]->close_req) { wm_close(z[i]); d = true; i = -1; }     /* windows asking to close themselves */
    return d;
}

#define ANIM_T 14                                          /* open animation length in ticks (10 ms each) */
bool wm_animating(void) {
    if (theme.anim) for (int i = 0; i < zn; i++) if (!z[i]->minimized && ticks - z[i]->born < ANIM_T + 2) return true;
    for (int i = 0; i < zn; i++) if (z[i]->animate && !z[i]->minimized) return true;
    return false;
}

window_t *wm_front(void) {
    for (int i = zn - 1; i >= 0; i--) if (!z[i]->minimized) return z[i];
    return NULL;
}

static void focus(window_t *w) {
    int i = 0;
    while (i < zn && z[i] != w) i++;
    if (i == zn) return;
    for (; i < zn - 1; i++) z[i] = z[i + 1];
    z[zn - 1] = w;
}

void wm_close(window_t *w) {
    int i = 0;
    while (i < zn && z[i] != w) i++;
    if (i == zn) return;
    for (; i < zn - 1; i++) z[i] = z[i + 1];
    zn--;
    if (dragging == w) dragging = NULL;
    if (resizing == w) resizing = NULL;
    if (capture == w) capture = NULL;
    if (w->destroy) w->destroy(w);
    kfree(w->priv);
    kfree(w);
}

void wm_launch(int app) {
    if (lock_active()) return;
    static int cascade;
    int x = 260 + (cascade % 6) * 30;
    int y = BAR_H + 190 + (cascade % 6) * 22;
    cascade++;
    window_t *w = NULL;
    if (app == APP_TERMINAL) w = app_terminal(x, y);
    else if (app == APP_PAINT) w = app_paint(x, y);
    else if (app == APP_ABOUT) w = app_about(x, y);
    else if (app == APP_TASKS) w = app_tasks(x, y);
    else if (app == APP_FILES) w = app_files(x, y);
    else if (app == APP_NOTEPAD) w = app_notepad(x, y, fs_root(), NULL);
    else if (app == APP_BREAKOUT) w = app_breakout(x, y);
    else if (app == APP_SETTINGS) w = app_settings(x, y);
    else if (app == APP_PHOTOS) w = app_photos(x, y, 0, NULL);
    else if (app == APP_PLAYER) w = app_player(x, y, 0, NULL);
    else if (app == APP_BROWSER) w = app_browser(x - 120, y - 120 < BAR_H + 10 ? BAR_H + 10 : y - 120, NULL);
    else if (app == APP_WRITER) w = app_writer(x - 60, y - 140 < BAR_H + 10 ? BAR_H + 10 : y - 140);
    else if (app == APP_SHEETS) w = app_sheets(x - 50, y - 130 < BAR_H + 10 ? BAR_H + 10 : y - 130);
    else if (app == APP_CODE) w = app_code(x - 60, y - 140 < BAR_H + 10 ? BAR_H + 10 : y - 140, fs_root(), NULL);
    else if (app == APP_SLIDES) w = app_slides(x - 50, y - 130 < BAR_H + 10 ? BAR_H + 10 : y - 130);
    else if (app == APP_INSTALLER) w = app_installer(x - 40, y - 150 < BAR_H + 10 ? BAR_H + 10 : y - 150);
    else if (app == APP_AI) w = app_ai(x - 30, y - 130 < BAR_H + 10 ? BAR_H + 10 : y - 130);
    else if (app == APP_STORE) w = app_store(x - 40, y - 120 < BAR_H + 10 ? BAR_H + 10 : y - 120);
    if (w) { wm_open(w); w->app = app; }
}

void wm_launch_user(int i) {                           /* apps registered in u_apps.c (id 2000+i) */
    static int cascade;
    if (i < 0 || i >= u_napps) return;
    window_t *w = u_apps[i].open(260 + (cascade % 6) * 30, BAR_H + 190 + (cascade % 6) * 22);
    cascade++;
    if (w) { wm_open(w); w->app = 2000 + i; }
}

int wm_app_windows(int app) {
    int n = 0;
    for (int i = 0; i < zn; i++) if (z[i]->app == app) n++;
    return n;
}

bool wm_app_front(int app) { window_t *f = wm_front(); return f && f->app == app; }

void wm_toggle_app(int app) {
    int n = wm_app_windows(app);
    if (!n) { wm_launch(app); return; }
    if (wm_app_front(app)) {                              /* already on top: minimise */
        for (int i = 0; i < zn; i++) if (z[i]->app == app) z[i]->minimized = true;
        return;
    }
    window_t *top = NULL;
    for (int i = 0; i < zn; i++) if (z[i]->app == app) { z[i]->minimized = false; top = z[i]; }
    if (top) focus(top);
}

static bool in_rect(int px, int py, int x, int y, int w, int h) {
    return px >= x && px < x + w && py >= y && py < y + h;
}

static window_t *window_at(int px, int py) {
    for (int i = zn - 1; i >= 0; i--)
        if (!z[i]->minimized && in_rect(px, py, z[i]->x, z[i]->y, z[i]->w, z[i]->h)) return z[i];
    return NULL;
}

/* traffic lights, top-right: green (decorative), yellow (minimise), red (close) */
static int tl_cx(window_t *w, int k) { return w->x + w->w - 18 - k * 20; }   /* k: 0 red, 1 yellow, 2 green */

static void draw_window(window_t *w, bool focused) {
    bool direct = !surf || w->w > SURF_W || w->h > SURF_H;
    if (direct) { /* too large for the surface: plain, square window */
        gfx_fill_rect(w->x, w->y, w->w, w->h, COL_WIN);
        gfx_fill_rect(w->x, w->y, w->w, TITLE_H, 0x00E9EBEF);
        if (w->draw) w->draw(w, w->x + 1, w->y + TITLE_H);
        return;
    }
    if (theme.shadow == 1) gfx_shadow(w->x, w->y, w->w, w->h, theme.radius, focused ? 16 : 10, focused ? 70 : 40);
    else if (theme.shadow == 2) gfx_shadow(w->x, w->y, w->w, w->h, theme.radius, focused ? 28 : 18, focused ? 120 : 80);

    bool dk = theme.dark && !theme_dark_skip(w->title);
    if (dk) theme_dark_begin();
    gfx_surface_push(surf, w->w, w->h);
    gfx_fill_rect(0, 0, w->w, w->h, COL_WIN);
    for (int j = 0; j < TITLE_H; j++)
        gfx_fill_rect(0, j, w->w, 1, gfx_lerp(0x00F8F9FB, 0x00E6E8EC, j, TITLE_H));
    gfx_fill_rect(0, TITLE_H - 1, w->w, 1, COL_LINE);
    gfx_text(&font_ub, 14, (TITLE_H - 17) / 2, w->title, focused ? COL_INK : 0x00A0A2A8);
    static const uint32_t tl[3] = { COL_RED, COL_ORANGE, COL_GREEN };
    for (int k = 0; k < 3; k++) {
        int cx = w->w - 18 - k * 20, cy = TITLE_H / 2;
        gfx_circle(cx, cy, 7, focused ? tl[k] : 0x00C8CACF, 255);
        gfx_rrect_border(cx - 7, cy - 7, 14, 14, 7, 0x00000000, 30);
    }
    if (w->draw) w->draw(w, 1, TITLE_H);
    if (w->resize) for (int k = 0; k < 3; k++) {                 /* resize grip */
        int o = 4 + k * 4;
        gfx_line(w->w - o, w->h - 4, w->w - 4, w->h - o, 0x00000000, 1);
    }
    if (dk) { theme_dark_end(); theme_dark_filter(surf, w->w, w->w, w->h); }
    gfx_surface_pop();

    uint64_t age = ticks - w->born;
    if (theme.anim && age < ANIM_T) {                            /* open: grow from 90 % and fade in */
        int p = 90 + (int)age * 10 / ANIM_T, al = 110 + (int)age * 145 / ANIM_T;
        int dw = w->w * p / 100, dh = w->h * p / 100, dx = w->x + (w->w - dw) / 2, dy = w->y + (w->h - dh) / 2;
        for (int j = 0; j < dh; j += 1) {
            int yy = dy + j; if (yy < 0 || yy >= (int)fb.height) continue;
            const uint32_t *row = surf + (size_t)(j * w->h / dh) * w->w;
            for (int i = 0; i < dw; i++) {
                int xx = dx + i; if (xx < 0 || xx >= (int)fb.width) continue;
                gfx_blend_px(xx, yy, row[i * w->w / dw], al);
            }
        }
        return;
    }
    gfx_blit_round(w->x, w->y, w->w, w->h, surf, theme.radius);
    gfx_rrect_border(w->x, w->y, w->w, w->h, 12, 0x00000000, focused ? 60 : 36);
}

/* ---- damage tracking: a window drag redraws only the area it touched ---- */
#define DMG_M 32                                        /* shadow margin around a window */
static int dm_x0, dm_y0, dm_x1, dm_y1;
static bool dm_has, dm_full = true;
void wm_damage_all(void) { dm_full = true; }
static void dm_add(int x0, int y0, int x1, int y1) {
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > (int)fb.width) x1 = (int)fb.width;
    if (y1 > (int)fb.height) y1 = (int)fb.height;
    if (x1 <= x0 || y1 <= y0) return;
    if (!dm_has) { dm_x0 = x0; dm_y0 = y0; dm_x1 = x1; dm_y1 = y1; dm_has = true; return; }
    if (x0 < dm_x0) dm_x0 = x0;
    if (y0 < dm_y0) dm_y0 = y0;
    if (x1 > dm_x1) dm_x1 = x1;
    if (y1 > dm_y1) dm_y1 = y1;
}
static void dm_win(window_t *w) { dm_add(w->x - DMG_M, w->y - DMG_M, w->x + w->w + DMG_M, w->y + w->h + DMG_M); }
static bool overlap(int ax0, int ay0, int ax1, int ay1, int bx0, int by0, int bx1, int by1) { return ax0 < bx1 && bx0 < ax1 && ay0 < by1 && by0 < ay1; }

/* Cheap fingerprint of everything that decides what is on screen besides one window's own content (window list, order, geometry, titles).
 * If a key press leaves it unchanged, only the front window has to be redrawn. */
uint32_t wm_state_sig(void) {
    uint32_t h = 2166136261u + (uint32_t)zn;
    for (int i = 0; i < zn; i++) {
        window_t *q = z[i];
        h = (h ^ (uint32_t)(uintptr_t)q) * 16777619u;
        h = (h ^ (uint32_t)q->x) * 16777619u; h = (h ^ (uint32_t)q->y) * 16777619u;
        h = (h ^ (uint32_t)q->w) * 16777619u; h = (h ^ (uint32_t)q->h) * 16777619u;
        h = (h ^ (q->minimized ? 7u : 3u)) * 16777619u;
        for (const char *c = q->title; *c; c++) h = (h ^ (uint8_t)*c) * 16777619u;
    }
    return h;
}
/* Animation that comes only from windows with `animate` set (games): redraw just those windows instead of the whole screen. */
bool wm_only_animate(void) {
    if (theme.anim) for (int i = 0; i < zn; i++) if (!z[i]->minimized && ticks - z[i]->born < ANIM_T + 2) return false;     /* an open animation moves the shadow/scale: full redraw */
    return true;
}
void wm_damage_animated(void) { for (int i = 0; i < zn; i++) if (z[i]->animate && !z[i]->minimized) dm_win(z[i]); }
void wm_damage_front(void) { window_t *w = wm_front(); if (w) dm_win(w); else dm_full = true; }
static uint64_t last_full_tick;
bool wm_full_recent(void) { return ticks - last_full_tick < 100; }     /* a full redraw happened within the last second */

uint64_t prof_scene, prof_win, prof_shell, prof_clip_n, prof_clip_t, prof_full_n, prof_full_t;
static inline uint64_t tsc_now(void) { uint32_t lo, hi; __asm__ volatile ("rdtsc" : "=a"(lo), "=d"(hi)); return ((uint64_t)hi << 32) | lo; }
void wm_draw(void) {
    if (lock_active()) { dm_full = false; dm_has = false; desk_draw_scene(); lock_draw(); return; }
    bool full = dm_full || !dm_has;
    int rx0 = dm_x0, ry0 = dm_y0, rx1 = dm_x1, ry1 = dm_y1;
    dm_full = false; dm_has = false;
    if (!full) {                                         /* grow the area until every window touching it lies inside */
        bool grew = true;
        while (grew) {
            grew = false;
            for (int i = 0; i < zn; i++) {
                window_t *q = z[i];
                if (q->minimized) continue;
                int x0 = q->x - DMG_M, y0 = q->y - DMG_M, x1 = q->x + q->w + DMG_M, y1 = q->y + q->h + DMG_M;
                if (x0 < 0) x0 = 0;
                if (y0 < 0) y0 = 0;
                if (x1 > (int)fb.width) x1 = (int)fb.width;
                if (y1 > (int)fb.height) y1 = (int)fb.height;
                if (!overlap(rx0, ry0, rx1, ry1, x0, y0, x1, y1)) continue;
                if (x0 < rx0 || y0 < ry0 || x1 > rx1 || y1 > ry1) {
                    if (x0 < rx0) rx0 = x0;
                    if (y0 < ry0) ry0 = y0;
                    if (x1 > rx1) rx1 = x1;
                    if (y1 > ry1) ry1 = y1;
                    grew = true;
                }
            }
        }
        if (desk_shell_overlaps(rx0, ry0, rx1, ry1) || !desk_scene_rect(rx0, ry0, rx1, ry1)) full = true;
    }
    if (!full) {
        uint64_t a = tsc_now();
        for (int i = 0; i < zn; i++) {
            window_t *q = z[i];
            if (q->minimized) continue;
            if (overlap(rx0, ry0, rx1, ry1, q->x - DMG_M, q->y - DMG_M, q->x + q->w + DMG_M, q->y + q->h + DMG_M))
                draw_window(q, i == zn - 1 && wm_front() == q);
        }
        prof_clip_n++; prof_clip_t += tsc_now() - a;
        return;
    }
    last_full_tick = ticks;
    uint64_t a = tsc_now();
    desk_draw_scene();
    uint64_t b = tsc_now();
    for (int i = 0; i < zn; i++) if (!z[i]->minimized) draw_window(z[i], i == zn - 1 && wm_front() == z[i]);
    uint64_t c = tsc_now();
    desk_draw_shell();
    uint64_t d = tsc_now();
    prof_scene += b - a; prof_win += c - b; prof_shell += d - c;
    prof_full_n++; prof_full_t += d - a;
}

static void win_resize_to(window_t *w, int ow, int oh) {
    if (ow < w->minw) ow = w->minw;
    if (oh < w->minh) oh = w->minh;
    if (ow > SURF_W) ow = SURF_W;
    if (oh > SURF_H) oh = SURF_H;
    if (ow == w->w && oh == w->h) return;
    w->w = ow; w->h = oh;
    w->resize(w, ow - 2, oh - TITLE_H - 1);
}

static void win_toggle_max(window_t *w) {
    if (!w->resize) return;
    if (w->maxed) {
        w->maxed = false;
        w->x = w->sx; w->y = w->sy;
        win_resize_to(w, w->sw, w->sh);
    } else {
        w->sx = w->x; w->sy = w->y; w->sw = w->w; w->sh = w->h;
        w->maxed = true;
        int mw = (int)fb.width - 40, mh = (int)fb.height - BAR_H - 96;
        if (mw > SURF_W) mw = SURF_W;
        if (mh > SURF_H) mh = SURF_H;
        w->x = ((int)fb.width - mw) / 2; w->y = BAR_H + 6;
        win_resize_to(w, mw, mh);
    }
}

bool wm_mouse(int mx, int my, int buttons, int dz) {
    if (lock_active()) return false;
    bool dirty = desk_hover(mx, my);
    if (dirty || !(dragging && (buttons & 1))) wm_damage_all();     /* only a pure window drag gets a small damage area */
    if (desk_modal() && !dragging) {                      /* menus / launcher swallow everything */
        bool press = buttons && !prev_buttons;
        prev_buttons = buttons;
        if (dz) desk_wheel(dz);
        if (press) desk_press(mx, my);
        return true;
    }
    if (dz && !dragging) {
        window_t *ww = window_at(mx, my);
        if (ww && ww->wheel) { ww->wheel(ww, dz); dirty = true; }
    }
    bool press   = buttons && !prev_buttons;
    bool release = !buttons && prev_buttons;
    bool left_held = buttons & 1;

    if (resizing) {
        if (left_held) win_resize_to(resizing, mx - resizing->x + rs_dx, my - resizing->y + rs_dy);
        else resizing = NULL;
        dirty = true;
    } else if (dragging) {
        if (left_held) {
            int nx = mx - drag_dx, ny = my - drag_dy;
            int maxy = (int)fb.height - TITLE_H - 10;
            if (ny < BAR_H) ny = BAR_H;
            if (ny > maxy) ny = maxy;
            if (nx < 80 - dragging->w) nx = 80 - dragging->w;
            if (nx > (int)fb.width - 80) nx = (int)fb.width - 80;
            dm_win(dragging);
            dragging->x = nx; dragging->y = ny;
            dm_win(dragging);
        } else dragging = NULL;
        dirty = true;
    } else if (capture) {
        int ev = release ? 2 : 0;
        capture->mouse(capture, mx - (capture->x + 1), my - (capture->y + TITLE_H), buttons, ev);
        if (release) capture = NULL;
        dirty = true;
    } else if (!buttons) {                                /* plain pointer move: hover for windows that ask for it */
        window_t *hw = window_at(mx, my);
        if (hw && hw->want_hover && hw->mouse && my >= hw->y + TITLE_H) { hw->mouse(hw, mx - (hw->x + 1), my - (hw->y + TITLE_H), 0, 0); dirty = true; }
    } else if (press) {
        dirty = true;
        if (desk_press(mx, my)) { prev_buttons = buttons; return true; }
        window_t *w = window_at(mx, my);
        if (w) {
            focus(w);
            if (my < w->y + TITLE_H) {
                int cy = w->y + TITLE_H / 2;
                bool hit[3];
                for (int k = 0; k < 3; k++) {
                    int dx = mx - tl_cx(w, k), dy = my - cy;
                    hit[k] = dx * dx + dy * dy <= 8 * 8;
                }
                if (hit[0]) { if (!w->can_close || w->can_close(w)) wm_close(w); }
                else if (hit[1]) w->minimized = true;
                else if (hit[2]) win_toggle_max(w);
                else if (buttons & 1) {
                    dragging = w;
                    drag_dx = mx - w->x;
                    drag_dy = my - w->y;
                }
            } else if (w->resize && mx >= w->x + w->w - 18 && my >= w->y + w->h - 18) {
                resizing = w; w->maxed = false;
                rs_dx = w->x + w->w - mx; rs_dy = w->y + w->h - my;
            } else if (w->mouse) {
                capture = w;
                w->mouse(w, mx - (w->x + 1), my - (w->y + TITLE_H), buttons, 1);
            }
        } else desk_bg_press(mx, my);
    }

    prev_buttons = buttons;
    return dirty;
}

bool wm_key(int ch) {
    if (lock_active()) return lock_key(ch);
    if (ch == (KEY_CTRL | 'l') && kbd_shift_down()) { lock_now(); return true; }
    if (desk_modal() || ch == 27) { if (desk_key(ch)) return true; }
    window_t *w = wm_front();
    if (w && w->key) { w->key(w, ch); return true; }
    return false;
}
