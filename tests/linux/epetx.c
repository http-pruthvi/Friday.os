#define _GNU_SOURCE
#include <stdio.h>
#include <unistd.h>
#include <errno.h>
#include <stdint.h>
#include <time.h>
#include <sys/epoll.h>
#include <sys/syscall.h>
#include <linux/futex.h>
static long ms_now(clockid_t c){ struct timespec t; clock_gettime(c,&t); return t.tv_sec*1000L+t.tv_nsec/1000000; }
int main(void){
    int p[2]; pipe(p); char c;
    int ep = epoll_create1(0); struct epoll_event ev = { .events = EPOLLIN|EPOLLET, .data.u64 = 7 }, out[4];
    epoll_ctl(ep, EPOLL_CTL_ADD, p[0], &ev);
    write(p[1], "x", 1);
    int a = epoll_wait(ep, out, 4, 500), ev1 = a > 0 ? (int)out[0].events : 0;
    int b = epoll_wait(ep, out, 4, 100);
    read(p[0], &c, 1); write(p[1], "y", 1);
    int d = epoll_wait(ep, out, 4, 500);
    printf("et: first=%d ev=%d again=%d afterdrain=%d\n", a, ev1 & EPOLLIN, b, d);
    epoll_ctl(ep, EPOLL_CTL_DEL, p[0], 0);
    ev.events = EPOLLIN|EPOLLONESHOT; epoll_ctl(ep, EPOLL_CTL_ADD, p[0], &ev);
    int e1 = epoll_wait(ep, out, 4, 500), e2 = epoll_wait(ep, out, 4, 100);
    epoll_ctl(ep, EPOLL_CTL_MOD, p[0], &ev);
    int e3 = epoll_wait(ep, out, 4, 500);
    printf("oneshot: first=%d second=%d rearmed=%d flagsout=%d\n", e1, e2, e3, (out[0].events & (EPOLLET|EPOLLONESHOT)) != 0);
    uint32_t fx = 0; struct timespec to; long t0, dt, r;
    to.tv_sec = 0; to.tv_nsec = 200000000L;
    t0 = ms_now(CLOCK_MONOTONIC); r = syscall(SYS_futex, &fx, FUTEX_WAIT, 0, &to, 0, 0); dt = ms_now(CLOCK_MONOTONIC) - t0;
    printf("futex wait rel: dt=%ld\n", dt); printf("futex wait rel: r=%ld err=%d ok=%d\n", r, errno, r == -1 && errno == ETIMEDOUT && dt >= 180 && dt < 400);
    long n = ms_now(CLOCK_MONOTONIC) + 200; to.tv_sec = n / 1000; to.tv_nsec = (n % 1000) * 1000000L;
    t0 = ms_now(CLOCK_MONOTONIC); r = syscall(SYS_futex, &fx, FUTEX_WAIT_BITSET, 0, &to, 0, 0xFFFFFFFFu); dt = ms_now(CLOCK_MONOTONIC) - t0;
    printf("futex bitset mono: dt=%ld\n", dt); printf("futex bitset mono: r=%ld ok=%d\n", r, r == -1 && errno == ETIMEDOUT && dt >= 180 && dt < 400);
    n = ms_now(CLOCK_REALTIME) + 200; to.tv_sec = n / 1000; to.tv_nsec = (n % 1000) * 1000000L;
    t0 = ms_now(CLOCK_MONOTONIC); r = syscall(SYS_futex, &fx, FUTEX_WAIT_BITSET|FUTEX_CLOCK_REALTIME, 0, &to, 0, 0xFFFFFFFFu); dt = ms_now(CLOCK_MONOTONIC) - t0;
    printf("futex bitset real: dt=%ld\n", dt); printf("futex bitset real: r=%ld ok=%d\n", r, r == -1 && errno == ETIMEDOUT && dt >= 180 && dt < 400);
    to.tv_sec = 1; to.tv_nsec = 0;   /* absolute time in the past -> immediate */
    t0 = ms_now(CLOCK_MONOTONIC); r = syscall(SYS_futex, &fx, FUTEX_WAIT_BITSET, 0, &to, 0, 0xFFFFFFFFu); dt = ms_now(CLOCK_MONOTONIC) - t0;
    printf("futex past: ok=%d\n", r == -1 && errno == ETIMEDOUT && dt < 100);
    int pass = a == 1 && (ev1 & EPOLLIN) && b == 0 && d == 1 && e1 == 1 && e2 == 0 && e3 == 1;
    puts(pass ? "epetx: PASS" : "epetx: FAIL");
    return 0;
}
