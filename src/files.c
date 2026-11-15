#include "kernel.h"

/* Files: mouse-driven file manager for the FAT32 disk.
 * Click = select, click the selected item again (or "Open") = open.
 *   folder -> enter, .ELF -> run as a program, anything else -> Notepad. */

#define DEF_W        520
#define DEF_H        380
#define LIST_Y    68
#define ROW_H     24
#define DEF_VIS   ((DEF_H - LIST_Y) / ROW_H)
#define MAX_ENT   128

typedef struct {
    uint32_t dir;
    char path[96];
    fs_dirent_t ents[MAX_ENT];
    uint32_t edir[MAX_ENT];          /* folder that holds each listed entry (differs from dir in search results) */
    char rel[MAX_ENT][40];           /* that folder relative to the current one ("" = current) */
    int count, sel, scroll;
    int cw, ch, vis;                 /* content size and visible rows (resizable) */
    char query[16]; int qlen;        /* type-to-search filter */
    char msg[64];
    bool inputting;
    int  input_kind;                 /* 0 new file, 1 new folder */
    char input[16];
    int  input_len;
} files_t;

static const struct { const char *label; int x, w; } btns[] = {
    { "Up", 6, 44 }, { "Open", 56, 60 }, { "Delete", 122, 68 }, { "New file", 196, 84 }, { "New dir", 286, 76 },
};
#define NBTN 5

static bool has_ext(const char *name, const char *ext) {
    size_t n = kstrlen(name), e = kstrlen(ext);
    if (n < e) return false;
    for (size_t i = 0; i < e; i++) {
        char a = name[n - e + i], b = ext[i];
        if (a >= 'a' && a <= 'z') a -= 32;
        if (a != b) return false;
    }
    return true;
}

static bool name_hit(const files_t *f, const char *nm) {         /* case-insensitive substring */
    for (int a = 0; nm[a]; a++) {
        int b = 0;
        while (b < f->qlen && nm[a + b]) {
            char x = nm[a + b], y = f->query[b];
            if (x >= 'A' && x <= 'Z') x += 32;
            if (y >= 'A' && y <= 'Z') y += 32;
            if (x != y) break;
            b++;
        }
        if (b == f->qlen) return true;
    }
    return false;
}

/* Walk the subfolders below `dir` (depth <= 4, at most 64 folders in all) and append matches. */
static void search_sub(files_t *f, uint32_t dir, const char *rel, int depth, int *k, int *budget) {
    fs_dirent_t *buf = kmalloc(sizeof(fs_dirent_t) * MAX_ENT);
    if (!buf) return;
    int n = fs_list(dir, buf, MAX_ENT);
    for (int i = 0; i < n && *k < MAX_ENT; i++) {
        const fs_dirent_t *e = &buf[i];
        if (!kstrcmp(e->name, ".") || !kstrcmp(e->name, "..")) continue;
        if (name_hit(f, e->name)) { f->ents[*k] = *e; f->edir[*k] = dir; kstrcpy_n(f->rel[*k], rel, sizeof f->rel[*k]); (*k)++; }
    }
    for (int i = 0; i < n && depth < 4 && *budget > 0 && *k < MAX_ENT; i++) {
        const fs_dirent_t *e = &buf[i];
        if (!e->is_dir || !e->cluster || !kstrcmp(e->name, ".") || !kstrcmp(e->name, "..")) continue;
        char sub[40];
        if (rel[0]) ksnprintf(sub, sizeof sub, "%s/%s", rel, e->name); else kstrcpy_n(sub, e->name, sizeof sub);
        (*budget)--;
        search_sub(f, e->cluster, sub, depth + 1, k, budget);
    }
    kfree(buf);
}

static void reload(files_t *f) {
    int n = fs_ready() ? fs_list(f->dir, f->ents, MAX_ENT) : -1;
    f->count = n < 0 ? 0 : n;
    for (int i = 0; i < f->count; i++) { f->edir[i] = f->dir; f->rel[i][0] = 0; }
    if (f->qlen) {                                           /* type-to-search: this folder first, then every subfolder */
        int k = 0;
        for (int i = 0; i < f->count; i++)
            if (name_hit(f, f->ents[i].name)) { f->ents[k] = f->ents[i]; f->edir[k] = f->dir; f->rel[k][0] = 0; k++; }
        int budget = 64;
        if (fs_ready()) {
            fs_dirent_t *top = kmalloc(sizeof(fs_dirent_t) * MAX_ENT);
            if (top) {
                int tn = fs_list(f->dir, top, MAX_ENT);
                for (int i = 0; i < tn && budget > 0 && k < MAX_ENT; i++) {
                    if (!top[i].is_dir || !top[i].cluster || !kstrcmp(top[i].name, ".") || !kstrcmp(top[i].name, "..")) continue;
                    budget--;
                    search_sub(f, top[i].cluster, top[i].name, 1, &k, &budget);
                }
                kfree(top);
            }
        }
        f->count = k;
    }
    if (f->sel >= f->count) f->sel = f->count - 1;
    if (f->scroll > f->count - f->vis) f->scroll = f->count - f->vis;
    if (f->scroll < 0) f->scroll = 0;
}

static void say(files_t *f, const char *m) { kstrcpy_n(f->msg, m, sizeof f->msg); }

static void go_into(files_t *f, const fs_dirent_t *e, const char *rel) {
    f->qlen = 0; f->query[0] = 0;
    if (rel && rel[0]) {                                      /* entered from a search result: step down to its parent first */
        size_t n = kstrlen(f->path);
        if (n + kstrlen(rel) + 2 < sizeof f->path) {
            if (n > 1) f->path[n++] = '/';
            kstrcpy_n(f->path + n, rel, sizeof f->path - n);
        }
    }
    if (!kstrcmp(e->name, "..")) {
        char *slash = NULL;
        for (char *p = f->path; *p; p++) if (*p == '/') slash = p;
        if (slash && slash != f->path) *slash = 0; else kstrcpy_n(f->path, "/", sizeof f->path);
    } else {
        size_t n = kstrlen(f->path);
        if (n + kstrlen(e->name) + 2 < sizeof f->path) {
            if (n > 1) f->path[n++] = '/';
            kstrcpy_n(f->path + n, e->name, sizeof f->path - n);
        }
    }
    f->dir = e->cluster ? e->cluster : fs_root();
    f->sel = -1; f->scroll = 0;
    reload(f);
}

static void open_selected(files_t *f) {
    if (f->sel < 0 || f->sel >= f->count) return;
    fs_dirent_t *e = &f->ents[f->sel];
    if (e->is_dir) { go_into(f, e, f->rel[f->sel]); return; }
    uint32_t fdir = f->edir[f->sel];

    if (has_ext(e->name, ".ELF")) {
        if (e->size == 0 || e->size > (1u << 20)) { say(f, "bad ELF size"); return; }
        uint8_t *img = kmalloc(e->size);
        if (!img) { say(f, "out of memory"); return; }
        if (fs_read_file(e->cluster, e->size, img, e->size) != (int)e->size) say(f, "read error");
        else {
            int id = proc_spawn_image(e->name, img, e->size);
            char m[64];
            if (id >= 0) ksnprintf(m, sizeof m, "started pid %d (see Tasks)", id);
            else         ksnprintf(m, sizeof m, "could not run program");
            say(f, m);
        }
        kfree(img);
        return;
    }
    if (has_ext(e->name, ".HTM") || has_ext(e->name, ".HTML")) {
        char u[24]; ksnprintf(u, sizeof u, "file:%s", e->name);
        window_t *bw = app_browser(60, 50, u);
        if (bw) wm_open(bw); else say(f, "could not open");
        return;
    }
    if (has_ext(e->name, ".WAV")) {
        window_t *pl = app_player(120, 70, fdir, e->name);
        if (pl) wm_open(pl); else say(f, "could not open");
        return;
    }
    if (has_ext(e->name, ".BMP") || has_ext(e->name, ".PNG") || has_ext(e->name, ".JPG") || has_ext(e->name, ".JPEG")) {
        window_t *ph = app_photos(100, 60, fdir, e->name);
        if (ph) wm_open(ph); else say(f, "could not open image");
        return;
    }
    {   /* Office documents and code go to their own apps */
        window_t *ow = NULL; const char *nm = e->name;
        if (has_ext(nm, ".DOCX") || has_ext(nm, ".FWD")) ow = app_writer_file(70, 50, fdir, nm);
        else if (has_ext(nm, ".XLSX") || has_ext(nm, ".FSH") || has_ext(nm, ".CSV")) ow = app_sheets_file(70, 50, fdir, nm);
        else if (has_ext(nm, ".PPTX") || has_ext(nm, ".FSL")) ow = app_slides_file(60, 40, fdir, nm);
        else if (e->size <= 65536 && (has_ext(nm, ".C") || has_ext(nm, ".H") || has_ext(nm, ".CC") || has_ext(nm, ".CPP") || has_ext(nm, ".HPP") || has_ext(nm, ".PY") || has_ext(nm, ".LUA") || has_ext(nm, ".JS") || has_ext(nm, ".ASM") || has_ext(nm, ".S") || has_ext(nm, ".INC") || has_ext(nm, ".JSON") || has_ext(nm, ".MK") || has_ext(nm, ".SH") || !kstrcmp(nm, "Makefile"))) ow = app_code(80, 50, fdir, nm);
        if (ow) { wm_open(ow); ow->app = has_ext(nm, ".DOCX") || has_ext(nm, ".FWD") ? APP_WRITER : (has_ext(nm, ".XLSX") || has_ext(nm, ".FSH") || has_ext(nm, ".CSV")) ? APP_SHEETS : (has_ext(nm, ".PPTX") || has_ext(nm, ".FSL")) ? APP_SLIDES : APP_CODE; return; }
    }
    if (e->size > 32768) { say(f, "too big for Notepad (32 KB max)"); return; }
    window_t *np = app_notepad(80, 50, fdir, e->name);
    if (np) wm_open(np); else say(f, "could not open");
}

static void do_delete(files_t *f) {
    if (f->sel < 0 || f->sel >= f->count) return;
    fs_dirent_t *e = &f->ents[f->sel];
    if (!kstrcmp(e->name, "..")) return;
    /* never let a stray click remove the boot files */
    if (!kstrcmp(e->name, "kernel.elf") || (f->edir[f->sel] == fs_root() &&
        (!kstrcmp(e->name, "EFI") || !kstrcmp(e->name, "boot") || !kstrcmp(e->name, "limine.conf")))) {
        say(f, "protected: needed to boot");
        return;
    }
    if (fs_delete(f->edir[f->sel], e->name)) say(f, "deleted");
    else if (sysprot_last_denied()) say(f, "protected system file (Terminal: sysprot off)");
    else say(f, e->is_dir ? "folder not empty" : "delete failed");
    reload(f);
}

static void files_resize(window_t *w, int cw, int ch) {
    files_t *f = w->priv;
    f->cw = cw; f->ch = ch;
    f->vis = (ch - LIST_Y) / ROW_H;
    if (f->vis < 1) f->vis = 1;
    if (f->scroll > f->count - f->vis) f->scroll = f->count - f->vis;
    if (f->scroll < 0) f->scroll = 0;
}

static void files_draw(window_t *w, int cx, int cy) {
    files_t *f = w->priv;
    gfx_fill_rect(cx, cy, f->cw, f->ch, COL_WIN);

    /* toolbar */
    gfx_fill_rect(cx, cy, f->cw, 36, COL_SIDEBAR);
    gfx_fill_rect(cx, cy + 35, f->cw, 1, COL_LINE);
    for (int i = 0; i < NBTN; i++) {
        bool primary = (i == 1);
        gfx_rrect(cx + btns[i].x, cy + 6, btns[i].w, 24, 7, primary ? COL_ACC : 0x00FFFFFF, 255);
        if (!primary) gfx_rrect_border(cx + btns[i].x, cy + 6, btns[i].w, 24, 7, 0x00000000, 36);
        uint32_t tc = primary ? 0x00FFFFFF : (i == 2 ? COL_RED : COL_INK);
        gfx_text_c(&font_ui, cx + btns[i].x + btns[i].w / 2, cy + 10, btns[i].label, tc);
    }

    /* path / status line */
    if (f->inputting) {
        char line[48];
        ksnprintf(line, sizeof line, "%s name: %s", f->input_kind ? "Folder" : "File", f->input);
        gfx_rrect(cx + 6, cy + 40, f->cw - 12, 24, 7, COL_PILL, 255);
        int ex = gfx_text(&font_ui, cx + 14, cy + 44, line, COL_INK);
        gfx_fill_rect(ex + 1, cy + 44, 2, 15, COL_ACC);
        gfx_text(&font_sm, cx + f->cw - 14 - gfx_text_w(&font_sm, "Enter = ok   Esc = cancel"), cy + 46, "Enter = ok   Esc = cancel", COL_INK2);
    } else {
        if (f->qlen) {
            char sl[40]; ksnprintf(sl, sizeof sl, "Search: %s", f->query);
            int ex = gfx_text(&font_ub, cx + 12, cy + 44, sl, COL_ACC_D);
            gfx_fill_rect(ex + 1, cy + 44, 2, 15, COL_ACC);
        } else gfx_text(&font_ub, cx + 12, cy + 44, f->path, COL_INK);
        if (f->msg[0])
            gfx_text(&font_ui, cx + f->cw - 12 - gfx_text_w(&font_ui, f->msg), cy + 44, f->msg, COL_ORANGE);
    }

    if (!fs_ready()) {
        gfx_text(&font_ui, cx + 14, cy + LIST_Y + 10, "No FAT32 disk found.", COL_INK2);
        return;
    }

    for (int r = 0; r < f->vis; r++) {
        int i = f->scroll + r;
        if (i >= f->count) break;
        const fs_dirent_t *e = &f->ents[i];
        int y = cy + LIST_Y + r * ROW_H;
        if (i == f->sel) gfx_rrect(cx + 6, y, f->cw - 12, ROW_H - 2, 8, COL_PILL, 255);
        else if (r & 1)  gfx_fill_rect_a(cx + 6, y, f->cw - 12, ROW_H - 2, 0x00000000, 6);
        int ix = cx + 14, iy = y + 4;
        if (e->is_dir) {
            gfx_rrect(ix, iy, 8, 5, 2, 0x0050B4F5, 255);
            gfx_rrect_v(ix, iy + 2, 16, 11, 3, 0x0070C8FF, 0x000A84FF, 255);
        } else if (has_ext(e->name, ".ELF")) {
            gfx_rrect_v(ix + 1, iy, 14, 14, 4, 0x0055E07A, 0x001E8E3E, 255);
            gfx_line(ix + 5, iy + 4, ix + 9, iy + 7, 0x00FFFFFF, 2);
            gfx_line(ix + 9, iy + 7, ix + 5, iy + 10, 0x00FFFFFF, 2);
        } else {
            gfx_rrect_v(ix + 2, iy, 12, 14, 2, 0x00FFFFFF, 0x00E4E7EE, 255);
            gfx_rrect_border(ix + 2, iy, 12, 14, 2, 0x00000000, 50);
            gfx_fill_rect(ix + 5, iy + 5, 6, 1, 0x00A0A6B4);
            gfx_fill_rect(ix + 5, iy + 8, 6, 1, 0x00A0A6B4);
        }
        int nx = gfx_text(&font_ui, cx + 40, y + 3, e->name, COL_INK);
        if (f->rel[i][0]) {                                   /* search hit in a subfolder: show where */
            char where[44]; ksnprintf(where, sizeof where, "in %s", f->rel[i]);
            int wx = nx + 10;
            if (wx + gfx_text_w(&font_sm, where) < cx + f->cw - 80) gfx_text(&font_sm, wx, y + 5, where, COL_INK2);
        }
        if (!e->is_dir) {
            char sz[24];
            if (e->size >= 1024) ksnprintf(sz, sizeof sz, "%lu KB", (unsigned long)((e->size + 1023) / 1024));
            else                 ksnprintf(sz, sizeof sz, "%lu B", (unsigned long)e->size);
            gfx_text(&font_ui, cx + f->cw - 16 - gfx_text_w(&font_ui, sz), y + 3, sz, COL_INK2);
        } else gfx_text(&font_ui, cx + f->cw - 16 - gfx_text_w(&font_ui, "Folder"), y + 3, "Folder", COL_INK2);
    }
}

static void files_mouse(window_t *w, int lx, int ly, int buttons, int ev) {
    files_t *f = w->priv;
    (void)buttons;
    if (ev != 1) return;
    f->msg[0] = 0;

    if (ly >= 6 && ly < 30) {
        for (int i = 0; i < NBTN; i++) {
            if (lx < btns[i].x || lx >= btns[i].x + btns[i].w) continue;
            f->inputting = false;
            switch (i) {
            case 0: if (f->qlen) { f->qlen = 0; f->query[0] = 0; reload(f); }
                    for (int k = 0; k < f->count; k++)
                        if (!kstrcmp(f->ents[k].name, "..")) { go_into(f, &f->ents[k], NULL); break; }
                    break;
            case 1: open_selected(f); break;
            case 2: do_delete(f); break;
            case 3: case 4: f->inputting = true; f->input_kind = i - 3; f->input[0] = 0; f->input_len = 0; break;
            }
            return;
        }
        return;
    }
    if (ly >= LIST_Y) {
        int i = f->scroll + (ly - LIST_Y) / ROW_H;
        if (i >= 0 && i < f->count) {
            if (i == f->sel) open_selected(f); else f->sel = i;
        }
    }
}

static void files_wheel(window_t *w, int dz) {
    files_t *f = w->priv;
    f->scroll += dz * 3;
    int max = f->count - f->vis;
    if (f->scroll > max) f->scroll = max;
    if (f->scroll < 0) f->scroll = 0;
}

static void files_key(window_t *w, int ch) {
    files_t *f = w->priv;
    if (f->inputting) {
        if (ch == '\n') {
            if (f->input_len) {
                bool ok = f->input_kind ? fs_mkdir(f->dir, f->input) : fs_write_file(f->dir, f->input, "", 0);
                say(f, ok ? "created" : "could not create");
                reload(f);
            }
            f->inputting = false;
        } else if (ch == 27) f->inputting = false;
        else if (ch == '\b') { if (f->input_len) f->input[--f->input_len] = 0; }
        else if (ch >= 32 && ch < 127 && f->input_len < 12) { f->input[f->input_len++] = (char)ch; f->input[f->input_len] = 0; }
        return;
    }
    if (ch == 27 && f->qlen) { f->qlen = 0; f->query[0] = 0; f->sel = -1; reload(f); }
    else if (ch >= 32 && ch < 127 && f->qlen < 15) { f->query[f->qlen++] = (char)ch; f->query[f->qlen] = 0; f->sel = -1; f->scroll = 0; reload(f); }
    else if (ch == '\b' && f->qlen) { f->query[--f->qlen] = 0; f->sel = -1; reload(f); }
    else if (ch == KEY_UP && f->sel > 0) f->sel--;
    else if (ch == KEY_DOWN && f->sel + 1 < f->count) f->sel++;
    else if (ch == '\n') open_selected(f);
    else if (ch == KEY_DEL) do_delete(f);
    else if (ch == '\b') { for (int k = 0; k < f->count; k++) if (!kstrcmp(f->ents[k].name, "..")) { go_into(f, &f->ents[k], NULL); break; } }
    if (f->sel < f->scroll) f->scroll = f->sel < 0 ? 0 : f->sel;
    if (f->sel >= f->scroll + f->vis) f->scroll = f->sel - f->vis + 1;
}

window_t *app_files(int x, int y) {
    window_t *w = kzalloc(sizeof *w);
    files_t *f = kzalloc(sizeof *f);
    if (!w || !f) { kfree(w); kfree(f); return NULL; }
    w->x = x; w->y = y; f->cw = DEF_W; f->ch = DEF_H; f->vis = DEF_VIS;
    w->w = DEF_W + 2; w->h = DEF_H + TITLE_H + 1;
    w->resize = files_resize; w->minw = 360; w->minh = 220;
    kstrcpy_n(w->title, "Files", sizeof w->title);
    w->draw = files_draw; w->mouse = files_mouse; w->key = files_key; w->wheel = files_wheel;
    w->priv = f;
    f->dir = fs_root();
    kstrcpy_n(f->path, "/", sizeof f->path);
    f->sel = -1;
    reload(f);
    return w;
}
