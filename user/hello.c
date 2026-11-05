#include "ulib.h"
void _start(void) {
    write("Hello from ring 3! I am a real user-mode process.\n");
    write_num("My pid is ", (u64)getpid());
    exit(0);
}
