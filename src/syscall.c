#include "kernel.h"

enum { SYS_WRITE = 1, SYS_EXIT = 2, SYS_SLEEP = 3, SYS_TICKS = 4, SYS_YIELD = 5, SYS_GETPID = 6 };

/* int 0x80: rax = number, rdi/rsi/rdx = arguments, result returned in rax */
void syscall_c(struct regs *r) {
    switch (r->rax) {
    case SYS_WRITE: {                                  /* write(fd, buf, len) */
        uint64_t buf = r->rsi, len = r->rdx;
        if (len > 256) len = 256;
        if (!vmm_user_ok(sched_current_cr3(), buf, len)) { r->rax = (uint64_t)-1; break; }
        console_write((const char *)buf, (size_t)len);
        r->rax = len;
        break;
    }
    case SYS_EXIT: {
        char m[48];
        int n = ksnprintf(m, sizeof m, "[pid %d] exited (code %d)\n",
                          sched_current_id(), (int)r->rdi);
        console_write(m, (size_t)n);
        sched_exit_current();
    }
    case SYS_SLEEP:
        sched_sleep_ms(r->rdi);
        r->rax = 0;
        break;
    case SYS_TICKS:
        r->rax = ticks;
        break;
    case SYS_YIELD:
        schedule();
        r->rax = 0;
        break;
    case SYS_GETPID:
        r->rax = (uint64_t)sched_current_id();
        break;
    default:
        r->rax = (uint64_t)-1;
    }
}
