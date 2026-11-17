#define _GNU_SOURCE
#include <stdio.h>
#include <unistd.h>
#include <string.h>
#include <errno.h>
#include <sys/socket.h>
static int run(int type, const char *nm){
    int sv[2]; if (socketpair(AF_UNIX, type|SOCK_NONBLOCK, 0, sv)) { printf("%s: socketpair failed\n", nm); return 0; }
    char b[16]; int ok = 1;
    ok &= send(sv[0], "ab", 2, 0) == 2; ok &= send(sv[0], "cdef", 4, 0) == 4; ok &= send(sv[0], "z", 1, 0) == 1;
    int r1 = recv(sv[1], b, 16, 0); char c1 = b[0];
    int r2 = recv(sv[1], b, 2, 0);  char c2 = b[1];      /* "cdef" cut to "cd", "ef" dropped */
    int r3 = recv(sv[1], b, 16, 0); char c3 = b[0];
    int r4 = recv(sv[1], b, 16, 0); int e4 = errno;
    send(sv[1], "back", 4, 0); int r5 = recv(sv[0], b, 16, 0);
    printf("%s: %d %c | %d %c | %d %c | %d eagain=%d | back=%d\n", nm, r1, c1, r2, c2, r3, c3, r4, e4 == EAGAIN, r5);
    return ok && r1 == 2 && c1 == 'a' && r2 == 2 && c2 == 'd' && r3 == 1 && c3 == 'z' && r4 == -1 && e4 == EAGAIN && r5 == 4;
}
int main(void){
    int a = run(SOCK_DGRAM, "dgram"), b = run(SOCK_SEQPACKET, "seqpacket");
    puts(a && b ? "dgmx: PASS" : "dgmx: FAIL"); return 0;
}
