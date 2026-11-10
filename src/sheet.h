#ifndef SHEET_H
#define SHEET_H
#include "kernel.h"
/* Spreadsheet engine (sheet.c): cells, formulas, recalculation. Integer-only: numbers are int64 scaled by 1,000,000. */
#define SH_COLS 26
#define SH_ROWS 500
#define SH_S 1000000LL

enum { SV_EMPTY, SV_NUM, SV_TEXT, SV_BOOL, SV_ERR };
typedef struct { uint8_t t; int64_t n; char s[28]; } sval_t;      /* SV_ERR: s = "#DIV/0!" etc.; SV_BOOL: n = 0/1 */

/* conditional formatting: rules over a range, evaluated while drawing (nothing is written into the cells) */
enum { CF_GT = 1, CF_LT, CF_EQ, CF_HAS, CF_BLANK, CF_SCALE };      /* CF_SCALE: red-yellow-green between a (min) and b (max) */
typedef struct { uint16_t c1, r1, c2, r2; uint8_t op, fill; int64_t a, b; char s[24]; } scf_t;   /* fill = index into SF_FILL_RGB; a = threshold (scaled) */
#define SH_NCF 16
typedef struct { char *txt; uint8_t kind; uint16_t fmt; uint32_t gen; sval_t v; } scell_t;   /* kind: 0 empty, 1 number, 2 text, 3 formula */
typedef struct { scell_t *c; uint32_t gen; int used_cols, used_rows; bool modified; int chart_type; int chart_rng[4]; uint16_t colw[SH_COLS]; scf_t cf[SH_NCF]; int ncf; } sheet_t;   /* chart_type: 0 none, 1 column, 2 line, 3 pie; chart_rng = c1,r1,c2,r2 */

/* cell format word: bit0 bold, bit1 italic (kept in files, not drawn), bits2-3 align (0 auto,1 left,2 centre,3 right),
 * bits4-6 text colour, bits7-9 fill colour, bits10-12 number format (0 general,1 0 dp,2 2 dp,3 percent,4 currency $,5 thousands) */
#define SF_BOLD   1
#define SF_ITALIC 2
#define SF_ALIGN(f) (((f) >> 2) & 3)
#define SF_TCOL(f)  (((f) >> 4) & 7)
#define SF_FILL(f)  (((f) >> 7) & 7)
#define SF_NUM(f)   (((f) >> 10) & 7)
#define SF_MK(b, i, al, tc, fl, nf) ((uint16_t)((b) | ((i) << 1) | ((al) << 2) | ((tc) << 4) | ((fl) << 7) | ((nf) << 10)))
#define SH_DEFW 90
extern const uint32_t SF_TEXT_RGB[8], SF_FILL_RGB[8];           /* index 0 = default (text) / none (fill) */

sheet_t *sheet_new(void);
void     sheet_free(sheet_t *s);
void     sheet_clear(sheet_t *s);
bool     sheet_set(sheet_t *s, int col, int row, const char *text);      /* "" clears; recalculates everything; false on out-of-memory/range */
bool     sheet_put(sheet_t *s, int col, int row, const char *text);      /* like sheet_set but WITHOUT recalculating: call sheet_recalc() after a batch */
uint16_t sheet_getfmt(const sheet_t *s, int col, int row);
bool     sheet_setfmt(sheet_t *s, int col, int row, uint16_t fmt);        /* no recalculation needed */
const char *sheet_text(const sheet_t *s, int col, int row);              /* raw input ("" if empty) */
const sval_t *sheet_val(const sheet_t *s, int col, int row);             /* evaluated value (after sheet_set / sheet_recalc) */
void     sheet_recalc(sheet_t *s);
void     sheet_cf_add(sheet_t *s, const scf_t *r);                       /* newest rule wins; the oldest is dropped when full */
void     sheet_cf_clear(sheet_t *s);
bool     sheet_cf_style(const sheet_t *s, int col, int row, uint32_t *fill_rgb);   /* true if a rule colours this cell */
void     sheet_fmt(const sval_t *v, char *out, int max);
void     sheet_display(const sheet_t *s, int col, int row, char *out, int max);   /* text shown in the grid / written to CSV (long text in full, no leading ') */                 /* display text */
bool     sheet_parse_num(const char *s, int64_t *out);                   /* "-12.5" -> scaled; false if not a plain number */
int      sheet_cellname(int col, int row, char *out, int max);           /* "B7" */
bool     sheet_parse_ref(const char *s, int *col, int *row);             /* "B7" (also $B$7) must consume the whole string */
bool     sheet_sort(sheet_t *s, int c1, int r1, int c2, int r2, int key, bool desc);   /* sorts rows r1..r2 of columns c1..c2 by column `key` (stable; formulas get their row-relative refs shifted); false on error */
void     sheet_shift(const char *src, int dc, int dr, char *out, int max);   /* formula text with relative refs moved by dc/dr (copy/fill) */

/* files */
int      sheet_save_native(const sheet_t *s, uint8_t **out);             /* kmalloc'd, caller kfree; size or -1 */
bool     sheet_load_native(sheet_t *s, const uint8_t *buf, int n);
int      sheet_export_csv(const sheet_t *s, uint8_t **out);              /* evaluated values */
bool     sheet_import_csv(sheet_t *s, const uint8_t *buf, int n);
bool     xlsx_export(const sheet_t *s, uint8_t **out, size_t *n);        /* fmt_xlsx.c: kmalloc'd .xlsx, caller kfree's */
bool     xlsx_import(sheet_t *s, const uint8_t *buf, size_t len);
#endif
