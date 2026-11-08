#include "kernel.h"

/* Custom launcher icons for the user apps (u_apps.c). uapp_icon() draws a gradient tile plus a small vector glyph and returns false for
 * names it does not know (pkg_icon then falls back to the generated letter icon). */
#define Q(v) ((v) * s / 44)
#define W 0x00FFFFFF

typedef struct { const char *name; uint32_t top, bot; } ic_t;
static const ic_t ICS[] = {
    { "App Hub", 0x0064D2FF, 0x005E5CE6 }, { "Snake", 0x0066E08A, 0x00128C4A }, { "Calculator", 0x00555A66, 0x001E2026 }, { "Unit Converter", 0x0060A5FF, 0x00264DB0 },
    { "2048", 0x00FFC857, 0x00E8590C }, { "Minesweeper", 0x00A8AEBB, 0x00585D69 }, { "Tetris", 0x00B58CFF, 0x005E5CE6 }, { "Chess", 0x00C79A6B, 0x005A3A22 },
    { "Todo", 0x0066E08A, 0x001E8E3E }, { "Pomodoro", 0x00FF7A6B, 0x00C2251C }, { "Sticky Notes", 0x00FFE066, 0x00F5A800 }, { "World Clock", 0x0064D2FF, 0x000A58CA },
    { "Flashcards", 0x00FF9EC0, 0x00C2255C }, { "Logic Gates", 0x0040464F, 0x0016181E }, { "K-Map Solver", 0x00B58CFF, 0x006B3FC0 }, { "Algorithms", 0x0064D2FF, 0x00128C9A },
    { "Hex Viewer", 0x00555A66, 0x0016181E }, { "Function Plotter", 0x00F2F3F7, 0x00B9BDC9 }, { "Markdown Notes", 0x00F5F5F7, 0x00C9CBD2 }, { "Spreadsheet", 0x0054D98C, 0x00158A3E },
    { "System Monitor", 0x0040464F, 0x0016181E }, { "Contacts", 0x00A8AEBB, 0x00585D69 }, { "Piano", 0x00F2F3F7, 0x00B9BDC9 }, { "Pixel Art", 0x00FF9EC0, 0x00B58CFF },
    { "Sound Lab", 0x00B58CFF, 0x003A2A8F },
    { "GDraw", 0x0064D2FF, 0x000A84FF }, { "Python", 0x0060A5FF, 0x00264DB0 }, { "Lua", 0x00556BFF, 0x001C2A8F }, { "BusyBox", 0x00555A66, 0x0016181E },
};
#define NIC ((int)(sizeof ICS / sizeof ICS[0]))

static void bar(int x, int y, int w, int h, uint32_t c) { gfx_rrect(x, y, w < 1 ? 1 : w, h < 1 ? 1 : h, h > 4 ? 2 : 1, c, 255); }

static void glyph(int k, int x, int y, int s) {
    switch (k) {
    case 0:                                                           /* App Hub: 2x2 tiles */
        for (int i = 0; i < 4; i++) gfx_rrect(x + Q(9) + (i % 2) * Q(14), y + Q(9) + (i / 2) * Q(14), Q(12), Q(12), 3, W, i == 3 ? 150 : 255);
        break;
    case 1:                                                           /* Snake */
        gfx_line(x + Q(8), y + Q(30), x + Q(8), y + Q(14), W, Q(5)); gfx_line(x + Q(8), y + Q(14), x + Q(24), y + Q(14), W, Q(5)); gfx_line(x + Q(24), y + Q(14), x + Q(24), y + Q(30), W, Q(5));
        gfx_circle(x + Q(34), y + Q(30), Q(4) + 1, 0x00FF453A, 255);
        gfx_circle(x + Q(22), y + Q(12), 2, 0x00128C4A, 255); gfx_circle(x + Q(26), y + Q(12), 2, 0x00128C4A, 255);
        break;
    case 2:                                                           /* Calculator */
        gfx_rrect(x + Q(10), y + Q(8), Q(24), Q(8), 2, 0x0090D8A0, 255);
        for (int i = 0; i < 9; i++) gfx_rrect(x + Q(10) + (i % 3) * Q(9), y + Q(20) + (i / 3) * Q(7), Q(6), Q(5), 1, i == 8 ? 0x00FF9F0A : 0x00C9CBD2, 255);
        break;
    case 3:                                                           /* Unit converter: two arrows */
        gfx_line(x + Q(9), y + Q(16), x + Q(33), y + Q(16), W, 3); gfx_line(x + Q(33), y + Q(16), x + Q(27), y + Q(11), W, 3); gfx_line(x + Q(33), y + Q(16), x + Q(27), y + Q(21), W, 3);
        gfx_line(x + Q(35), y + Q(29), x + Q(11), y + Q(29), W, 3); gfx_line(x + Q(11), y + Q(29), x + Q(17), y + Q(24), W, 3); gfx_line(x + Q(11), y + Q(29), x + Q(17), y + Q(34), W, 3);
        break;
    case 4:                                                           /* 2048 */
        gfx_rrect(x + Q(7), y + Q(9), Q(30), Q(26), 4, 0x00FFF3E0, 255);
        gfx_text_c(s >= 56 ? &font_med : &font_ub, x + s / 2, y + (s >= 56 ? s / 2 - 12 : s / 2 - 9), "2048", 0x00E8590C);
        break;
    case 5:                                                           /* Minesweeper: mine */
        gfx_circle(x + s / 2, y + s / 2, Q(9), 0x001D1D1F, 255);
        for (int i = 0; i < 4; i++) { static const int dx[4] = { 1, 0, 1, 1 }, dy[4] = { 0, 1, 1, -1 }; gfx_line(x + s / 2 - dx[i] * Q(13), y + s / 2 - dy[i] * Q(13), x + s / 2 + dx[i] * Q(13), y + s / 2 + dy[i] * Q(13), 0x001D1D1F, 2); }
        gfx_circle(x + s / 2 - Q(3), y + s / 2 - Q(3), Q(2) + 1, W, 255);
        break;
    case 6:                                                           /* Tetris: T + L blocks */
        { static const uint32_t c[4] = { 0x00FF9F0A, 0x0064D2FF, 0x00FF453A, 0x0034C759 };
          int bx[6] = { 8, 16, 24, 16, 24, 32 }, by[6] = { 10, 10, 10, 18, 26, 26 }; (void)c;
          for (int i = 0; i < 6; i++) gfx_rrect(x + Q(bx[i]), y + Q(by[i]), Q(7), Q(7), 2, i < 4 ? W : 0x0064D2FF, 255); }
        break;
    case 7:                                                           /* Chess: pawn */
        gfx_circle(x + s / 2, y + Q(15), Q(6), W, 255);
        gfx_rrect(x + s / 2 - Q(4), y + Q(20), Q(8), Q(10), 2, W, 255);
        gfx_rrect(x + s / 2 - Q(10), y + Q(30), Q(20), Q(5), 2, W, 255);
        break;
    case 8:                                                           /* Todo: checklist */
        for (int i = 0; i < 3; i++) { gfx_rrect(x + Q(9), y + Q(10) + i * Q(9), Q(6), Q(6), 2, W, 255); bar(x + Q(19), y + Q(12) + i * Q(9), Q(16) - (i == 2 ? Q(6) : 0), Q(3), W); }
        gfx_line(x + Q(10), y + Q(13), x + Q(12), y + Q(15), 0x001E8E3E, 2); gfx_line(x + Q(12), y + Q(15), x + Q(15), y + Q(10), 0x001E8E3E, 2);
        break;
    case 9:                                                           /* Pomodoro: tomato */
        gfx_circle(x + s / 2, y + Q(25), Q(11), 0x00FFE5E0, 255); gfx_circle(x + s / 2, y + Q(25), Q(9), 0x00E5382B, 255);
        gfx_line(x + s / 2, y + Q(14), x + s / 2 - Q(4), y + Q(9), 0x0034C759, 3); gfx_line(x + s / 2, y + Q(14), x + s / 2 + Q(5), y + Q(10), 0x0034C759, 3);
        break;
    case 10:                                                          /* Sticky notes */
        gfx_rrect(x + Q(9), y + Q(9), Q(26), Q(26), 3, 0x00FFF8C4, 255);
        for (int i = 0; i < 3; i++) bar(x + Q(13), y + Q(15) + i * Q(6), Q(18) - (i == 2 ? Q(8) : 0), 2, 0x00C9A400);
        break;
    case 11:                                                          /* World clock */
        gfx_circle(x + s / 2, y + s / 2, Q(14), W, 255); gfx_circle(x + s / 2, y + s / 2, Q(12), 0x000A58CA, 255);
        gfx_line(x + s / 2, y + s / 2, x + s / 2, y + Q(13), W, 2); gfx_line(x + s / 2, y + s / 2, x + Q(31), y + s / 2 + Q(3), W, 2);
        break;
    case 12:                                                          /* Flashcards: two cards */
        gfx_rrect(x + Q(12), y + Q(8), Q(24), Q(18), 3, 0x00FFD0E0, 255);
        gfx_rrect(x + Q(8), y + Q(16), Q(24), Q(18), 3, W, 255);
        gfx_text_c(s >= 56 ? &font_med : &font_ub, x + Q(20), y + Q(16) + (s >= 56 ? 2 : 0), "?", 0x00C2255C);
        break;
    case 13:                                                          /* Logic gates: AND gate */
        gfx_rrect(x + Q(10), y + Q(11), Q(14), Q(22), 2, 0x0064D2FF, 255); gfx_circle(x + Q(24), y + s / 2, Q(11), 0x0064D2FF, 255);
        gfx_line(x + Q(4), y + Q(17), x + Q(10), y + Q(17), W, 2); gfx_line(x + Q(4), y + Q(27), x + Q(10), y + Q(27), W, 2); gfx_line(x + Q(35), y + s / 2, x + Q(41), y + s / 2, W, 2);
        break;
    case 14:                                                          /* K-map: 4x4 grid with a group */
        for (int i = 0; i < 16; i++) gfx_rrect(x + Q(8) + (i % 4) * Q(7), y + Q(8) + (i / 4) * Q(7), Q(6), Q(6), 1, (i == 5 || i == 6 || i == 9 || i == 10) ? 0x00FFD60A : W, (i == 5 || i == 6 || i == 9 || i == 10) ? 255 : 200);
        break;
    case 15:                                                          /* Algorithms: sort bars */
        { static const int hh[6] = { 9, 15, 7, 21, 12, 17 }; for (int i = 0; i < 6; i++) gfx_rrect(x + Q(7) + i * Q(5), y + Q(34) - Q(hh[i]), Q(4), Q(hh[i]), 1, i == 3 ? 0x00FFD60A : W, 255); }
        break;
    case 16:                                                          /* Hex viewer */
        gfx_text_c(s >= 56 ? &font_med : &font_ub, x + s / 2, y + (s >= 56 ? Q(9) : Q(9)), "0x4F", 0x0064D2FF);
        for (int i = 0; i < 2; i++) bar(x + Q(8), y + Q(24) + i * Q(7), Q(28) - i * Q(8), 2, 0x00A8AEBB);
        break;
    case 17:                                                          /* Function plotter: axes + sine */
        gfx_line(x + Q(9), y + Q(8), x + Q(9), y + Q(35), 0x008E8E93, 1); gfx_line(x + Q(6), y + s / 2, x + Q(38), y + s / 2, 0x008E8E93, 1);
        for (int i = 0; i < 8; i++) { static const int py[9] = { 22, 14, 11, 14, 22, 30, 33, 30, 22 }; gfx_line(x + Q(9) + i * Q(3), y + Q(py[i]), x + Q(9) + (i + 1) * Q(3), y + Q(py[i + 1]), 0x000A84FF, 2); }
        break;
    case 18:                                                          /* Markdown: M with down arrow */
        gfx_text_c(s >= 56 ? &font_big : &font_med, x + s / 2, y + (s >= 56 ? s / 2 - 17 : s / 2 - 12), "M", 0x001D1D1F);
        gfx_line(x + Q(8), y + Q(37), x + Q(36), y + Q(37), 0x000A84FF, 2);
        break;
    case 19:                                                          /* Spreadsheet */
        gfx_rrect(x + Q(8), y + Q(8), Q(28), Q(28), 3, W, 250);
        for (int k = 1; k < 4; k++) { gfx_fill_rect(x + Q(8), y + Q(8) + k * Q(7), Q(28), 1, 0x00B8BCC6); gfx_fill_rect(x + Q(8) + k * Q(7), y + Q(8), 1, Q(28), 0x00B8BCC6); }
        gfx_fill_rect(x + Q(8), y + Q(8), Q(28), Q(7), 0x00158A3E);
        break;
    case 20:                                                          /* System monitor: pulse */
        { static const int px[8] = { 6, 14, 18, 22, 26, 30, 34, 38 }, py[8] = { 24, 24, 12, 34, 18, 24, 24, 24 };
          for (int i = 0; i < 7; i++) gfx_line(x + Q(px[i]), y + Q(py[i]), x + Q(px[i + 1]), y + Q(py[i + 1]), 0x0034C759, 2); }
        break;
    case 21:                                                          /* Contacts: person */
        gfx_circle(x + s / 2, y + Q(16), Q(6), W, 255);
        gfx_rrect(x + Q(11), y + Q(25), Q(22), Q(11), Q(5), W, 255);
        break;
    case 22:                                                          /* Piano: keys */
        gfx_rrect(x + Q(6), y + Q(9), Q(32), Q(26), 3, W, 255);
        for (int i = 1; i < 5; i++) gfx_fill_rect(x + Q(6) + i * Q(32) / 5, y + Q(17), 1, Q(18), 0x00B8BCC6);
        for (int i = 0; i < 4; i++) if (i != 2) gfx_rrect(x + Q(6) + (i + 1) * Q(32) / 5 - Q(2), y + Q(9), Q(4), Q(12), 1, 0x001D1D1F, 255);
        break;
    case 23:                                                          /* Pixel art: pixel grid */
        { static const uint32_t pc[9] = { 0x00FF453A, 0x00FF9F0A, 0x00FFD60A, 0x0034C759, W, 0x0064D2FF, 0x000A84FF, 0x00A855F7, 0x00FF9EC0 };
          for (int i = 0; i < 9; i++) gfx_rrect(x + Q(8) + (i % 3) * Q(10), y + Q(8) + (i / 3) * Q(10), Q(9), Q(9), 1, pc[i], 255); }
        break;
    case 25:                                                          /* GDraw: pencil stroke */
        gfx_line(x + Q(9), y + Q(33), x + Q(18), y + Q(17), W, Q(5)); gfx_line(x + Q(18), y + Q(17), x + Q(24), y + Q(26), W, Q(5)); gfx_line(x + Q(24), y + Q(26), x + Q(35), y + Q(10), W, Q(5));
        gfx_circle(x + Q(35), y + Q(10), Q(3), 0x00FFD60A, 255);
        break;
    case 26:                                                          /* Python: two interlocked blocks */
        gfx_rrect(x + Q(9), y + Q(9), Q(17), Q(17), Q(6), 0x00FFD43B, 255); gfx_rrect(x + Q(18), y + Q(18), Q(17), Q(17), Q(6), W, 255);
        gfx_circle(x + Q(14), y + Q(14), 2, 0x00264DB0, 255); gfx_circle(x + Q(30), y + Q(30), 2, 0x00264DB0, 255);
        break;
    case 27:                                                          /* Lua: moon + satellite */
        gfx_circle(x + s / 2, y + s / 2, Q(11), W, 255); gfx_circle(x + s / 2 + Q(4), y + s / 2 - Q(3), Q(8), 0x001C2A8F, 255);
        gfx_circle(x + Q(34), y + Q(11), Q(4), 0x00A5B4FF, 255);
        break;
    case 28:                                                          /* BusyBox: prompt */
        gfx_line(x + Q(10), y + Q(14), x + Q(18), y + Q(22), 0x0064D2FF, 3); gfx_line(x + Q(18), y + Q(22), x + Q(10), y + Q(30), 0x0064D2FF, 3);
        gfx_rrect(x + Q(22), y + Q(29), Q(12), 3, 1, W, 255);
        break;
    default:                                                          /* Sound lab: waveform bars */
        { static const int hh[7] = { 6, 14, 22, 10, 18, 8, 4 }; for (int i = 0; i < 7; i++) gfx_rrect(x + Q(7) + i * Q(5), y + s / 2 - Q(hh[i]) / 2, Q(3), Q(hh[i]), 1, i == 2 ? 0x0064D2FF : W, 255); }
        break;
    }
}

bool uapp_icon(int x, int y, int s, const char *name) {
    int k = -1;
    for (int i = 0; i < NIC; i++) if (!kstrcmp(ICS[i].name, name)) { k = i; break; }
    if (k < 0) return false;
    int r = s * 10 / 44 + 3;
    gfx_shadow(x, y, s, s, r, 5, 40);
    gfx_rrect_v(x, y, s, s, r, ICS[k].top, ICS[k].bot, 255);
    glyph(k, x, y, s);
    gfx_rrect(x + 1, y + 1, s - 2, s * 46 / 100, r - 1, 0x00FFFFFF, 30);
    gfx_rrect_border(x, y, s, s, r, 0x00FFFFFF, 60);
    return true;
}
