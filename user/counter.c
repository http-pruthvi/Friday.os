#include "ulib.h"
void _start(void) {
    for (u64 i = 1; i <= 5; i++) {
        write_num("counter: ", i);
        sleep_ms(1000);
    }
    write("counter: done\n");
    exit(0);
}
