#include "ui.h"

/* Parses the blob made by tools/genwfonts.py once and hands out font_t's that point into it. */
extern const uint8_t wfonts_blob[], wfonts_blob_end[];
const int WF_PT[WF_SIZES] = { 9, 10, 11, 12, 14, 18, 24, 36 };

static font_t fonts[4][WF_SIZES];
static bool inited, good;

static void wf_init(void) {
    inited = true;
    const uint8_t *p = wfonts_blob, *end = wfonts_blob_end;
    if (end - p < 8 || p[0] != 'W' || p[1] != 'F' || p[2] != 'N' || p[3] != 'T') return;
    int ns = p[4] | (p[5] << 8), nz = p[6] | (p[7] << 8);
    if (ns != 4 || nz != WF_SIZES) return;
    p += 8;
    for (int s = 0; s < ns; s++)
        for (int z = 0; z < nz; z++) {
            if (end - p < 8 + 95 * 12) return;
            uint32_t bl = p[4] | (p[5] << 8) | (p[6] << 16) | ((uint32_t)p[7] << 24);
            fonts[s][z].height = p[0]; fonts[s][z].ascent = p[1];
            fonts[s][z].glyphs = (const glyph_t *)(p + 8);
            fonts[s][z].bits = p + 8 + 95 * 12;
            p += 8 + 95 * 12 + bl;
            while ((uintptr_t)p & 3) p++;
            if (p > end) return;
        }
    good = true;
}

const font_t *wfont(int style, int size_idx) {
    if (!inited) wf_init();
    if (!good) return &font_ui;
    if (style < 0 || style > 3) style = 0;
    if (size_idx < 0) size_idx = 0;
    if (size_idx >= WF_SIZES) size_idx = WF_SIZES - 1;
    return &fonts[style][size_idx];
}
