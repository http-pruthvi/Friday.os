#include "office.h"

#define CLIP_MAX (1u << 20)
static char *clip_buf; static int clip_len;

void clip_set(const char *data, int len) {
    if (len < 0) len = 0;
    if ((unsigned)len > CLIP_MAX) len = CLIP_MAX;
    char *nb = kmalloc((size_t)len + 1);
    if (!nb) return;
    if (len) memcpy(nb, data, (size_t)len);
    nb[len] = 0;
    if (clip_buf) kfree(clip_buf);
    clip_buf = nb; clip_len = len;
}
const char *clip_get(int *len) {
    if (len) *len = clip_len;
    return clip_buf ? clip_buf : "";
}
