/* gdraw: a small drawing app written against friday_gui.h (a dynamically linked glibc program) */
#include <stdio.h>
#include "friday_gui.h"

#define W 480
#define H 320
int main(void) {
    fg_win *w = fg_open(W, H, "GDraw (Linux app)");
    if (!w) { puts("no GUI available"); return 1; }
    static const uint32_t pal[8] = { 0x202020, 0xE03030, 0xF0A020, 0xF0E030, 0x30B050, 0x3090E0, 0x8050D0, 0xFFFFFF };
    uint32_t col = pal[1];
    int size = 3, down = 0, lx = 0, ly = 0, strokes = 0;
    fg_fill(w, 0, 0, W, H, 0xF4F4F0);
    fg_fill(w, 0, 0, W, 34, 0xDDDDE4);
    for (int i = 0; i < 8; i++) fg_fill(w, 8 + i * 28, 7, 22, 22, pal[i]);
    fg_text(w, 250, 9, "Click+drag to draw", 0x404040);
    fg_text(w, 200, 296, "keys: + - size, c clear, q quit", 0x606060);
    fg_present(w);
    for (;;) {
        fg_event e;
        if (!fg_event_wait(w, &e, -1)) continue;
        if (e.type == FG_CLOSE) break;
        if (e.type == FG_KEY) {
            if (e.a == 'q') break;
            if (e.a == '+') size = size < 12 ? size + 1 : size;
            if (e.a == '-') size = size > 1 ? size - 1 : size;
            if (e.a == 'c') { fg_fill(w, 0, 34, W, H - 34 - 24, 0xF4F4F0); fg_present(w); }
        } else if (e.type == FG_PRESS) {
            if (e.b < 34) { int i = (e.a - 8) / 28; if (i >= 0 && i < 8) col = pal[i]; }
            else { down = 1; lx = e.a; ly = e.b; fg_fill(w, lx - size / 2, ly - size / 2, size, size, col); fg_present(w); }
        } else if (e.type == FG_RELEASE) { if (down) strokes++; down = 0; }
        else if (e.type == FG_MOVE && down && e.b > 34) {
            for (int k = -size / 2; k <= size / 2; k++) fg_line(w, lx + k, ly, e.a + k, e.b, col);
            lx = e.a; ly = e.b; fg_present(w);
        }
    }
    printf("gdraw: %d strokes\n", strokes);
    fg_close(w);
    return 0;
}
