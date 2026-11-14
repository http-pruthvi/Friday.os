#include <stdio.h>
#include <unistd.h>
#include <sys/epoll.h>
int main(void){
    int p[2]; if (pipe(p)) return 1;
    int ep = epoll_create1(0);
    struct epoll_event ev = { .events = EPOLLIN, .data.u64 = 0xABCD1234ULL }, out[4];
    if (ep < 0 || epoll_ctl(ep, EPOLL_CTL_ADD, p[0], &ev)) { puts("eplx: setup failed"); return 1; }
    int n = epoll_wait(ep, out, 4, 100);
    printf("eplx: idle=%d\n", n);
    write(p[1], "x", 1);
    n = epoll_wait(ep, out, 4, 1000);
    printf("eplx: ready=%d ev=%u data=%llx\n", n, n > 0 ? out[0].events : 0, n > 0 ? (unsigned long long)out[0].data.u64 : 0ULL);
    epoll_ctl(ep, EPOLL_CTL_DEL, p[0], 0);
    char c; read(p[0], &c, 1); write(p[1], "y", 1);
    n = epoll_wait(ep, out, 4, 100);
    printf("eplx: after_del=%d\n", n);
    puts(n == 0 ? "eplx: PASS" : "eplx: FAIL");
    return 0;
}
