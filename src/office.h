#ifndef OFFICE_H
#define OFFICE_H
#include "kernel.h"

/* ---- ZIP container (zip.c): .docx / .xlsx / .pptx are zip files of XML parts ---- */
uint32_t crc32_calc(uint32_t crc, const void *data, size_t n);        /* start with 0 */
int  raw_inflate(const uint8_t *src, size_t n, uint8_t *dst, size_t cap);   /* inflate.c */

#define ZIP_MAXENT 512
typedef struct { char name[96]; uint32_t crc, csize, usize, off; uint16_t method; } zip_ent_t;
typedef struct { const uint8_t *buf; size_t len; int n; zip_ent_t *e; } zip_t;
bool   zip_open(zip_t *z, const uint8_t *buf, size_t len);            /* buf must stay valid while z is used */
void   zip_close(zip_t *z);
int    zip_find(const zip_t *z, const char *name);                    /* index or -1 */
uint8_t *zip_read(const zip_t *z, int idx, size_t *outlen);           /* kmalloc'd, NUL-terminated, CRC-checked; kfree() it */

typedef struct { uint8_t *buf; size_t len, cap; int n; struct { char name[96]; uint32_t crc, size, off; } *e; bool bad; } zipw_t;
void   zipw_init(zipw_t *w);
bool   zipw_add(zipw_t *w, const char *name, const void *data, size_t len);   /* stored (uncompressed) entry */
uint8_t *zipw_finish(zipw_t *w, size_t *outlen);                      /* kmalloc'd zip file; kfree() it; NULL on error */

/* ---- small XML DOM (xml.c) ---- */
typedef struct xattr { char name[40]; char *val; struct xattr *next; } xattr_t;
typedef struct xnode {
    char name[48]; char *text;                          /* text = direct character data (entities decoded) */
    xattr_t *attrs; struct xnode *child, *last, *next, *parent;
} xnode_t;
xnode_t *xml_parse(const char *s, size_t n);            /* NULL on malformed input; returns the root element */
void     xml_free(xnode_t *n);
xnode_t *xml_child(const xnode_t *n, const char *name); /* first child; name "w:p" exact, or "p" matches any prefix */
xnode_t *xml_next(const xnode_t *n, const char *name);  /* next sibling with that name (NULL name = any) */
const char *xml_attr(const xnode_t *n, const char *name);   /* NULL if absent; same prefix rule */
const char *xml_text(const xnode_t *n);                 /* "" if none */

/* ---- clipboard (clip.c): text for now; apps can also stash a typed blob ---- */
void  clip_set(const char *data, int len);
const char *clip_get(int *len);                         /* NUL-terminated copy owned by the clipboard */
#endif
