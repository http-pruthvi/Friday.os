#include "ulib.h"
void _start(void) {
    write("crash: about to dereference NULL...\n");
    *(volatile int *)0 = 42;
    write("crash: not reached\n");
    exit(1);
}
