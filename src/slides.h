#ifndef SLIDES_H
#define SLIDES_H
#include "kernel.h"

/* Friday Slides: presentation model (slides.c), native .FSL files, .pptx import/export (fmt_pptx.c). ASCII text only. */
#define SL_MAX     60
#define SL_TITLE   128
#define SL_BODY    1024
#define SL_BGS     6
enum { SL_LAY_TITLE = 0, SL_LAY_BULLETS = 1, SL_LAY_TITLEONLY = 2, SL_LAYOUTS = 3 };
/* field style word: bit0 bold, bit1 italic, bits2-4 size step+2 (0..7 = -2..+5), bits5-6 align (0 default, 1 left, 2 centre, 3 right), bits7-9 colour (0 automatic, 1..7 SL_TC_RGB) */
#define SLF_BOLD   1
#define SLF_ITALIC 2
#define SLF_STEP(f)   ((int)(((f) >> 2) & 7) - 2)
#define SLF_ALIGN(f)  (((f) >> 5) & 3)
#define SLF_COL(f)    (((f) >> 7) & 7)
#define SLF_MK(b, i, st, al, col) ((uint16_t)((b) | ((i) << 1) | (((st) + 2) << 2) | ((al) << 5) | ((col) << 7)))
#define SLF_DEFAULT_TITLE SLF_MK(1, 0, 0, 0, 0)
#define SLF_DEFAULT_BODY  SLF_MK(0, 0, 0, 0, 0)
typedef struct { char title[SL_TITLE]; char body[SL_BODY]; uint8_t layout, bg; uint16_t tf, bf; } slide_t;     /* body: lines separated by '\n' */
typedef struct { slide_t s[SL_MAX]; int n; bool modified; } deck_t;
extern const uint32_t SL_BG_RGB[SL_BGS], SL_FG_RGB[SL_BGS], SL_TC_RGB[8];   /* SL_TC_RGB[0] unused (automatic) */

deck_t *deck_new(void);                                  /* one empty title slide */
void    deck_free(deck_t *d);
void    deck_clear(deck_t *d);
bool    deck_add(deck_t *d, int after, int layout);      /* new slide after index `after` (inherits background), false if full */
bool    deck_dup(deck_t *d, int idx);
void    deck_del(deck_t *d, int idx);                    /* never deletes the last slide: it is reset instead */
bool    deck_move(deck_t *d, int idx, int to);
int     deck_save_native(const deck_t *d, uint8_t **out);   /* malloc'd (kmalloc) buffer, length or -1 */
bool    deck_load_native(deck_t *d, const uint8_t *buf, int len);
bool    pptx_export(const deck_t *d, uint8_t **out, size_t *outn);
bool    pptx_import(deck_t *d, const uint8_t *buf, size_t len);
void    office_ascii(char *dst, const char *src, int max);  /* UTF-8 -> ASCII approximation, control chars -> space (fmt_xlsx.c) */
#endif
