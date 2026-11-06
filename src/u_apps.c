#include "kernel.h"

/* ============================================================================================
 * USER APP REGISTRY - owned by Pruthvi. Add one line per app; nothing else in the kernel changes.
 *   1. Write src/u_<name>.c with   window_t *app_<name>(int x, int y)   (copy src/u_example.c)
 *   2. Declare it below and add { "Display Name", app_<name> } to the table.
 * The launcher (search + grid) shows these automatically with a generated icon.
 * ============================================================================================ */
window_t *app_example(int x, int y);

const uapp_t u_apps[] = {
    { "Example", app_example },
};
const int u_napps = (int)(sizeof u_apps / sizeof u_apps[0]);
