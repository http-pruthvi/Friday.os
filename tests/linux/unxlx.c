#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <sys/epoll.h>
int main(void){
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv)) { puts("unxlx: socketpair failed"); return 1; }
    pid_t c = fork();
    if (c == 0) {
        close(sv[0]);
        char b[64]; int n = read(sv[1], b, sizeof b - 1); b[n > 0 ? n : 0] = 0;
        char r[96]; snprintf(r, sizeof r, "echo:%s", b);
        if (write(sv[1], r, strlen(r)) < 0) return 2;
        return 0;                                    /* exit closes sv[1] -> parent sees EOF */
    }
    close(sv[1]);
    if (write(sv[0], "ping", 4) != 4) { puts("unxlx: write failed"); return 1; }
    int ep = epoll_create1(0);
    struct epoll_event ev = { .events = EPOLLIN, .data.fd = sv[0] }, out[2];
    epoll_ctl(ep, EPOLL_CTL_ADD, sv[0], &ev);
    int n = epoll_wait(ep, out, 2, 5000);
    char b[64]; int k = read(sv[0], b, sizeof b - 1); b[k > 0 ? k : 0] = 0;
    printf("unxlx: epoll=%d got=%s\n", n, b);
    int eof = read(sv[0], b, sizeof b);                /* child gone: 0 */
    int st = 0; waitpid(c, &st, 0);
    printf("unxlx: eof=%d child=%d\n", eof, WEXITSTATUS(st));
    int s2[2]; socketpair(AF_UNIX, SOCK_STREAM, 0, s2);
    send(s2[0], "abc", 3, 0); char q[8]; int m = recv(s2[1], q, 8, MSG_DONTWAIT);
    int e2 = recv(s2[1], q, 8, MSG_DONTWAIT);
    printf("unxlx: send/recv=%d again=%d\n", m, e2);
    puts("unxlx: done");
    return 0;
}
