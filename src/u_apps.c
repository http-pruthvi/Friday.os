#include "kernel.h"

/* ============================================================================================
 * USER APP REGISTRY - owned by Pruthvi. Add one line per app; nothing else in the kernel changes.
 *   1. Write src/u_<name>.c with   window_t *app_<name>(int x, int y)   (copy src/u_example.c)
 *   2. Declare it below and add { "Display Name", app_<name> } to the table.
 * The launcher (search + grid) shows these automatically with a generated icon.
 * ============================================================================================ */
window_t *app_hub(int x, int y);
window_t *app_snake(int x, int y);
window_t *app_calc(int x, int y);
window_t *app_units(int x, int y);
window_t *app_2048(int x, int y);
window_t *app_mines(int x, int y);
window_t *app_tetris(int x, int y);
window_t *app_chess(int x, int y);
window_t *app_todo(int x, int y);
window_t *app_pomo(int x, int y);
window_t *app_sticky(int x, int y);
window_t *app_clock(int x, int y);
window_t *app_cards(int x, int y);
window_t *app_gates(int x, int y);
window_t *app_kmap(int x, int y);
window_t *app_algo(int x, int y);
window_t *app_hex(int x, int y);
window_t *app_plot(int x, int y);
window_t *app_md(int x, int y);
window_t *app_sheet(int x, int y);
window_t *app_sysmon(int x, int y);
window_t *app_contacts(int x, int y);
window_t *app_piano(int x, int y);
window_t *app_pixel(int x, int y);
window_t *app_synth(int x, int y);

const uapp_t u_apps[] = {
    { "App Hub", app_hub },
    { "Snake", app_snake },
    { "Calculator", app_calc },
    { "Unit Converter", app_units },
    { "2048", app_2048 },
    { "Minesweeper", app_mines },
    { "Tetris", app_tetris },
    { "Chess", app_chess },
    { "Todo", app_todo },
    { "Pomodoro", app_pomo },
    { "Sticky Notes", app_sticky },
    { "World Clock", app_clock },
    { "Flashcards", app_cards },
    { "Logic Gates", app_gates },
    { "K-Map Solver", app_kmap },
    { "Algorithms", app_algo },
    { "Hex Viewer", app_hex },
    { "Function Plotter", app_plot },
    { "Markdown Notes", app_md },
    { "Spreadsheet", app_sheet },
    { "System Monitor", app_sysmon },
    { "Contacts", app_contacts },
    { "Piano", app_piano },
    { "Pixel Art", app_pixel },
    { "Sound Lab", app_synth },
};
const int u_napps = (int)(sizeof u_apps / sizeof u_apps[0]);
