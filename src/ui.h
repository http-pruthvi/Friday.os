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
