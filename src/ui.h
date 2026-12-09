#ifndef UI_H
#define UI_H
#include "kernel.h"
#include "office.h"

/* ================= text editing engine (ui_edit.c) =================
 * Plain-text buffer with caret, selection, clipboard and undo/redo. Used by Notepad, the code editor
 * and the text parts of Writer. All positions are byte offsets into buf[0..len). */
#define UED_UNDO_MAX 200
typedef struct { int pos; char *del; int del_len; char *ins; int ins_len; } ued_op_t;
typedef struct {
    char *buf; int len, cap;
    int caret, anchor;                  /* selection = [min,max) when anchor != caret */
    int want_col;                       /* column kept while moving up/down */
    bool modified;
    ued_op_t undo[UED_UNDO_MAX]; int nundo;
    ued_op_t redo[UED_UNDO_MAX]; int nredo;
} ued_t;

/* "Ask Friday AI" for text editors (ai.c): state lives in the editor window */
typedef struct { bool wait, sel; int a, b; } ai_edit_t;
void ai_edit_ask(const void *owner, ued_t *e, ai_edit_t *st, bool code, char *msg, int msgmax);
bool ai_edit_poll(const void *owner, ued_t *e, ai_edit_t *st, char *msg, int msgmax);

ued_t *ued_new(int cap);
void   ued_free(ued_t *e);
void   ued_set_text(ued_t *e, const char *s, int n);          /* replaces everything, clears undo, caret at 0 */
void   ued_insert(ued_t *e, const char *s, int n);            /* replaces the selection */
bool   ued_key(ued_t *e, int ch, int page_rows);              /* typing, arrows (+Shift to select), Ctrl+A/C/X/V/Z/Y; true if handled */
void   ued_undo(ued_t *e);
void   ued_redo(ued_t *e);
void   ued_select_all(ued_t *e);
bool   ued_selection(const ued_t *e, int *a, int *b);         /* false if empty */
void   ued_rc(const ued_t *e, int pos, int *row, int *col);   /* byte offset -> row/col */
int    ued_pos(const ued_t *e, int row, int col);             /* row/col -> byte offset (clamped) */
int    ued_rows(const ued_t *e);
void   ued_click(ued_t *e, int row, int col, bool extend);    /* place caret (Shift/drag extends the selection) */
#endif

/* ================= widgets (ui_widgets.c) =================
 * Immediate-style helpers: the app keeps the small state structs, calls *_draw() from draw() and feeds
 * mouse and key events to the matching ui_*_mouse / ui_*_key functions. All coordinates are window-content coordinates unless stated. */
bool ui_hit(int x, int y, int w, int h, int px, int py);
void ui_button(int x, int y, int w, int h, const char *label, bool primary, bool hot);   /* draw only; test clicks with ui_hit */

/* vertical scrollbar (track at x,y,h; 12 px wide) */
typedef struct { int x, y, h; int total, view, pos; bool drag; int grab; } ui_vscroll_t;
void ui_vscroll_draw(const ui_vscroll_t *s);
bool ui_vscroll_mouse(ui_vscroll_t *s, int lx, int ly, int buttons, int ev);             /* true if the event was used; updates s->pos */

/* horizontal scrollbar (track at x,y,w; 12 px high). Same fields and rules as the vertical one. */
typedef struct { int x, y, w; int total, view, pos; bool drag; int grab; } ui_hscroll_t;
void ui_hscroll_draw(const ui_hscroll_t *s);
bool ui_hscroll_mouse(ui_hscroll_t *s, int lx, int ly, int buttons, int ev);

/* check box with a label: draw it, and test clicks with ui_check_hit (it covers the box and the label) */
void ui_check_draw(int x, int y, const char *label, bool on, bool hot);
bool ui_check_hit(int x, int y, const char *label, int px, int py);
#define UI_CHECK_H 20

/* radio button (same size and hit test as the check box): the app keeps the selected index and clears the others */
void ui_radio_draw(int x, int y, const char *label, bool on, bool hot);
bool ui_radio_hit(int x, int y, const char *label, int px, int py);
#define UI_RADIO_H UI_CHECK_H

/* tab bar: n equal-width tabs. ui_tabs_hit gives the tab under (px,py) or -1. */
void ui_tabs_draw(int x, int y, int w, const char *const *labels, int n, int sel, int hot);
int  ui_tabs_hit(int x, int y, int w, int n, int px, int py);
#define UI_TABS_H 30

/* drop-down list ("combo box"): draw at the END of draw() (the open list overlaps what is below).
 * ui_combo_mouse returns 1 when the selection changed, -1 when the click was used (opened/closed), 0 when it is not for the combo. */
typedef struct { const char *const *items; int n; int sel; bool open; int hot; } ui_combo_t;
#define UI_COMBO_H 28
void ui_combo_draw(const ui_combo_t *c, int x, int y, int w);
int  ui_combo_mouse(ui_combo_t *c, int x, int y, int w, int lx, int ly, int buttons, int ev);
int  ui_combo_key(ui_combo_t *c, int ch);                      /* closed: Enter/Space/Down open it. open: Up/Down move, Enter picks, Esc closes. Same return values as the mouse call */

/* menu bar with drop-downs */
typedef struct { const char *label; int id; const char *hint; } ui_menuitem_t;           /* label NULL = separator; hint e.g. "Ctrl+S" */
typedef struct { const char *title; const ui_menuitem_t *items; int n; } ui_menu_t;
typedef struct { const ui_menu_t *menus; int nmenus; int open; int hot; } ui_menubar_t;   /* open = -1 when closed */
#define UI_MENU_H 24
void ui_menubar_draw(const ui_menubar_t *b, int cx, int cy, int width);                  /* call at the very END of draw(): the open menu overlaps the content */
int  ui_menubar_mouse(ui_menubar_t *b, int lx, int ly, int buttons, int ev);             /* >=0 chosen item id, -1 ignored (not on the menu), -2 used (menu opened/closed) */

/* single-line text field */
typedef struct { char buf[96]; int len, caret; bool focus; } ui_field_t;
void ui_field_draw(const ui_field_t *f, int x, int y, int w, int h);
bool ui_field_key(ui_field_t *f, int ch);                                                 /* typing, Backspace/Delete, arrows, Home/End, Ctrl+V/A; Enter is left to the caller */
void ui_field_click(ui_field_t *f, int x, int lx);                                        /* x = field's left edge */

/* ================= file dialog (ui_filedlg.c) =================
 * Modeless Open / Save As window. When the user confirms, cb(owner, dir, name) is called (only if owner is still open).
 * dir = FAT32 directory cluster (use with fs_find / fs_write_file), name = 8.3-style name (upper case in save mode). */
typedef void (*ui_file_cb)(window_t *owner, uint32_t dir, const char *name);
void ui_filedlg(int x, int y, bool save, uint32_t dir, const char *deflt, window_t *owner, ui_file_cb cb);

/* ================= Writer font family (wfont.c, data in wfonts.bin) =================
 * style bits: 1 = bold, 2 = italic.  size index 0..WF_SIZES-1 -> WF_PT[] (point sizes shown to the user). */
#define WF_SIZES 8
extern const int WF_PT[WF_SIZES];                 /* 9 10 11 12 14 18 24 36 */
const font_t *wfont(int style, int size_idx);     /* never NULL (falls back to font_ui) */
