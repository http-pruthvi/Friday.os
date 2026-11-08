#ifndef SHEET_H
#define SHEET_H
#include "kernel.h"
/* Spreadsheet engine (sheet.c): cells, formulas, recalculation. Integer-only: numbers are int64 scaled by 1,000,000. */
#define SH_COLS 26
#define SH_ROWS 500
#define SH_S 1000000LL

enum { SV_EMPTY, SV_NUM, SV_TEXT, SV_BOOL, SV_ERR };
typedef struct { uint8_t t; int64_t n; char s[28]; } sval_t;      /* SV_ERR: s = "#DIV/0!" etc.; SV_BOOL: n = 0/1 */

typedef struct { char *txt; uint8_t kind; uint32_t gen; sval_t v; } scell_t;   /* kind: 0 empty, 1 number, 2 text, 3 formula */
typedef struct { scell_t *c; uint32_t gen; int used_cols, used_rows; bool modified; int chart_type; int chart_rng[4]; } sheet_t;   /* chart_type: 0 none, 1 column, 2 line, 3 pie; chart_rng = c1,r1,c2,r2 */

sheet_t *sheet_new(void);
void     sheet_free(sheet_t *s);
void     sheet_clear(sheet_t *s);
bool     sheet_set(sheet_t *s, int col, int row, const char *text);      /* "" clears; recalculates everything; false on out-of-memory/range */
bool     sheet_put(sheet_t *s, int col, int row, const char *text);      /* like sheet_set but WITHOUT recalculating: call sheet_recalc() after a batch */
const char *sheet_text(const sheet_t *s, int col, int row);              /* raw input ("" if empty) */
const sval_t *sheet_val(const sheet_t *s, int col, int row);             /* evaluated value (after sheet_set / sheet_recalc) */
void     sheet_recalc(sheet_t *s);
void     sheet_fmt(const sval_t *v, char *out, int max);
void     sheet_display(const sheet_t *s, int col, int row, char *out, int max);   /* text shown in the grid / written to CSV (long text in full, no leading ') */                 /* display text */
bool     sheet_parse_num(const char *s, int64_t *out);                   /* "-12.5" -> scaled; false if not a plain number */
int      sheet_cellname(int col, int row, char *out, int max);           /* "B7" */
bool     sheet_parse_ref(const char *s, int *col, int *row);             /* "B7" (also $B$7) must consume the whole string */
void     sheet_shift(const char *src, int dc, int dr, char *out, int max);   /* formula text with relative refs moved by dc/dr (copy/fill) */

/* files */
int      sheet_save_native(const sheet_t *s, uint8_t **out);             /* kmalloc'd, caller kfree; size or -1 */
bool     sheet_load_native(sheet_t *s, const uint8_t *buf, int n);
int      sheet_export_csv(const sheet_t *s, uint8_t **out);              /* evaluated values */
bool     sheet_import_csv(sheet_t *s, const uint8_t *buf, int n);
bool     xlsx_export(const sheet_t *s, uint8_t **out, size_t *n);        /* fmt_xlsx.c: kmalloc'd .xlsx, caller kfree's */
bool     xlsx_import(sheet_t *s, const uint8_t *buf, size_t len);
#endif
