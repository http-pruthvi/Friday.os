#include "ulib.h"
/* never yields: only the timer interrupt (preemption) keeps the desktop alive */
void _start(void) {
    write("spin: burning CPU forever, kill me from the Tasks window\n");
    volatile u64 x = 0;
    for (;;) x++;
}
