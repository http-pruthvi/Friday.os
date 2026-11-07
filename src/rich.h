#ifndef RICH_H
#define RICH_H
#include "kernel.h"
#include "ui.h"
/* Rich text document engine (ui_rich.c): the model behind Writer (and later Sheets cells / Slides text boxes).
 * Every character has a 16-bit style; every paragraph (text between '\n') has alignment / list / indent. */

#define RS_B 1
#define RS_I 2
#define RS_U 4
#define RS_S 8
#define RS_SIZE(s)  (((s) >> 4) & 7)           /* index into WF_PT */
#define RS_COLOR(s) (((s) >> 7) & 15)          /* index into the palette */
#define RS_HI(s)    (((s) >> 11) & 7)          /* highlight colour, 0 = none */
#define RS_MK(flags, size, color, hi) ((uint16_t)((flags) | ((size) << 4) | ((color) << 7) | ((hi) << 11)))
#define RS_DEFAULT  RS_MK(0, 3, 0, 0)          /* 12 pt black */

enum { RA_LEFT, RA_CENTER, RA_RIGHT, RA_JUSTIFY };
enum { RL_NONE, RL_BULLET, RL_NUMBER };
typedef struct { uint8_t align, list, indent; } rpara_t;        /* indent: 0..8 levels of 24 px */
typedef struct { int start, end, y, h, asc, w, para, ordinal; } rline_t;   /* [start,end) excludes the '\n'; w = visible width */

typedef struct { char *t; uint16_t *s; rpara_t *pa; int len, npa, caret, anchor; uint16_t cur; } rsnap_t;
#define RD_UNDO_MAX 64

typedef struct {
    char *t; uint16_t *s; int len, cap;
    rpara_t *pa; int npa, pacap;
    int caret, anchor, want_x; uint16_t cur;
    rline_t *ln; int nln, lncap; int layout_w, total_h; bool dirty;
    rsnap_t undo[RD_UNDO_MAX]; int nundo;
    rsnap_t redo[RD_UNDO_MAX]; int nredo;
    int last_group; uint64_t last_t;
    bool modified;
} rdoc_t;

rdoc_t *rdoc_new(void);
void    rdoc_free(rdoc_t *d);
void    rdoc_clear(rdoc_t *d);
void    rdoc_set_plain(rdoc_t *d, const char *s, int n);        /* replace everything with plain text, no undo */
int     rdoc_plain(const rdoc_t *d, char *out, int max);        /* plain text copy, returns length */
void    rdoc_insert(rdoc_t *d, const char *s, int n);           /* at caret, replacing the selection; typed chars use d->cur */
bool    rdoc_key(rdoc_t *d, int ch);                            /* typing, navigation, Ctrl+A/C/X/V/Z/Y/B/I/U; true if handled */
void    rdoc_undo(rdoc_t *d);
void    rdoc_redo(rdoc_t *d);
void    rdoc_select_all(rdoc_t *d);
bool    rdoc_selection(const rdoc_t *d, int *a, int *b);
void    rdoc_copy(rdoc_t *d, bool cut);
void    rdoc_paste(rdoc_t *d);

/* formatting (applies to the selection, or to the typing style when nothing is selected) */
void    rdoc_toggle(rdoc_t *d, int flag);                       /* RS_B / RS_I / RS_U / RS_S */
void    rdoc_set_size(rdoc_t *d, int size_idx);
void    rdoc_set_color(rdoc_t *d, int color_idx);
void    rdoc_set_hi(rdoc_t *d, int hi);
void    rdoc_set_align(rdoc_t *d, int align);                   /* selected paragraphs */
void    rdoc_set_list(rdoc_t *d, int list);                     /* toggles when already that list */
void    rdoc_indent(rdoc_t *d, int delta);
bool    rdoc_flag_active(const rdoc_t *d, int flag);            /* for toolbar toggle state */
rpara_t rdoc_para_at(const rdoc_t *d, int pos);

/* layout + drawing + hit testing */
void    rdoc_layout(rdoc_t *d, int width);                      /* call after edits / resize (never from draw) */
void    rdoc_draw(rdoc_t *d, int x, int y, int w, int h, int scroll, bool focus);   /* paints into the rectangle (clipped) */
int     rdoc_hit(const rdoc_t *d, int x, int y);                /* doc-space point -> char position */
void    rdoc_click(rdoc_t *d, int x, int y, bool extend);
void    rdoc_caret_xy(const rdoc_t *d, int *x, int *y, int *h); /* doc-space caret position */
int     rdoc_find(rdoc_t *d, const char *needle, int from, bool select);   /* case-insensitive; returns pos or -1 */

/* native file format (FWD1) */
int     rdoc_save_native(const rdoc_t *d, uint8_t **out);       /* kmalloc'd buffer, caller kfree's; returns size or -1 */
bool    rdoc_load_native(rdoc_t *d, const uint8_t *buf, int n);
/* building a document from an importer (docx etc.) */
void    rdoc_import_text(rdoc_t *d, const char *s, int n, uint16_t style);   /* append at the end (no undo) */
void    rdoc_import_break(rdoc_t *d, rpara_t pa_of_finished, uint16_t mark_style);   /* finish the current paragraph, start a new one */
void    rdoc_import_done(rdoc_t *d, rpara_t pa_of_last);
int     rdoc_pick_size(int pt);                                  /* nearest WF_PT index */
int     rdoc_pick_color(uint32_t rgb);                           /* nearest palette index */

/* Word documents (fmt_docx.c) */
bool    docx_export(const rdoc_t *d, uint8_t **out, size_t *n);  /* kmalloc'd .docx file, caller kfree's */
bool    docx_import(rdoc_t *d, const uint8_t *buf, size_t len);
bool    pdf_export(const rdoc_t *d, uint8_t **out, size_t *n);   /* fmt_pdf.c: A4 PDF, kmalloc'd, caller kfree's */

extern const uint32_t RD_PALETTE[16];
#endif
