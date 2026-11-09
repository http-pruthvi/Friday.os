#ifndef SLIDES_H
#define SLIDES_H
#include "kernel.h"
#include "image.h"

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
#define SL_OBJS    12
#define SL_OTEXT   120
enum { SO_RECT, SO_ROUND, SO_ELLIPSE, SO_TEXT, SO_PIC, SO_LINE, SO_ARROW };                /* shape kinds; SO_TEXT = text box (no fill by default) */
typedef struct { uint8_t kind, fill, media; int16_t x, y, w, h; uint16_t tf; char text[SL_OTEXT]; } sobj_t;      /* media: index in deck_t.media for SO_PIC; lines/arrows: no text, tf bit0 = flipped (runs bottom-left to top-right), fill 0 = automatic ink colour */   /* x,y,w,h in 1/1000 of the slide; fill 0 = none, 1..7 = SL_TC_RGB */
typedef struct { char title[SL_TITLE]; char body[SL_BODY]; uint8_t layout, bg; uint16_t tf, bf; uint8_t nobj; sobj_t o[SL_OBJS]; } slide_t;     /* body: lines separated by '\n' */
#define SL_MEDIA   12
#define SL_MEDIA_BYTES (3u << 20)                              /* total size of embedded pictures per deck */
typedef struct { uint8_t *data; uint32_t n; uint32_t *px; int w, h; uint32_t *sc; int scw, sch; } smedia_t;   /* original file bytes (PNG / JPEG), decoded pixels, cached scaled copy */
typedef struct { slide_t s[SL_MAX]; int n; bool modified; smedia_t media[SL_MEDIA]; int nmedia; } deck_t;
extern const uint32_t SL_BG_RGB[SL_BGS], SL_FG_RGB[SL_BGS], SL_TC_RGB[8];   /* SL_TC_RGB[0] unused (automatic) */

deck_t *deck_new(void);                                  /* one empty title slide */
void    deck_free(deck_t *d);
void    deck_clear(deck_t *d);
bool    deck_add(deck_t *d, int after, int layout);      /* new slide after index `after` (inherits background), false if full */
bool    deck_dup(deck_t *d, int idx);
void    deck_del(deck_t *d, int idx);                    /* never deletes the last slide: it is reset instead */
bool    deck_move(deck_t *d, int idx, int to);
int     slide_obj_add(slide_t *s, int kind, int x, int y, int w, int h);   /* index or -1 when full */
void    slide_obj_del(slide_t *s, int i);
uint32_t sobj_text_rgb(const slide_t *s, const sobj_t *o);   /* text colour of a shape: own colour, else readable on its fill */
int     slide_obj_z(slide_t *s, int i, bool front);                          /* moves to front / back, returns the new index */
int     deck_save_native(const deck_t *d, uint8_t **out, bool with_media);   /* kmalloc'd buffer, length or -1; with_media embeds pictures (files), without = undo snapshot */
bool    deck_load_native(deck_t *d, const uint8_t *buf, int len, bool keep_media);   /* keep_media: undo snapshot (pictures stay as they are) */
void    deck_adopt(deck_t *d, deck_t *t);                       /* d takes over t incl. pictures (t keeps no pictures) */
int     deck_media_add(deck_t *d, const uint8_t *file, size_t n);   /* copies + decodes a PNG/JPEG, returns media index or -1 */
const uint32_t *media_scaled(smedia_t *m, int w, int h);          /* nearest-neighbour copy at w x h (cached), NULL on failure */
bool    pptx_export(const deck_t *d, uint8_t **out, size_t *outn);
bool    pptx_import(deck_t *d, const uint8_t *buf, size_t len);
void    office_ascii(char *dst, const char *src, int max);  /* UTF-8 -> ASCII approximation, control chars -> space (fmt_xlsx.c) */
#endif
