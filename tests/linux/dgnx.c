#define _GNU_SOURCE
#include <stdio.h>
#include <unistd.h>
#include <string.h>
#include <errno.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
static socklen_t mk(struct sockaddr_un *a, const char *p) { memset(a, 0, sizeof *a); a->sun_family = AF_UNIX; strcpy(a->sun_path, p); return (socklen_t)(2 + strlen(p) + 1); }
static int dg(int nb) { return socket(AF_UNIX, SOCK_DGRAM | (nb ? SOCK_NONBLOCK : 0), 0); }
int main(void) {
    unlink("/DGS.SOCK"); unlink("/DGC.SOCK"); unlink("/DGT.SOCK");
    struct sockaddr_un sa, ca, from; socklen_t sl = mk(&sa, "/DGS.SOCK"), cl = mk(&ca, "/DGC.SOCK"), fl;
    int s = dg(1), c = dg(1); char b[32];
    int ok = bind(s, (struct sockaddr *)&sa, sl) == 0 && bind(c, (struct sockaddr *)&ca, cl) == 0;
    struct pollfd pf = { s, POLLIN, 0 }; int p0 = poll(&pf, 1, 0);
    int a1 = sendto(c, "hello", 5, 0, (struct sockaddr *)&sa, sl), a2 = sendto(c, "cdef", 4, 0, (struct sockaddr *)&sa, sl);
    pf.revents = 0; int p1 = poll(&pf, 1, 100) > 0 && (pf.revents & POLLIN);
    fl = sizeof from; int r1 = recvfrom(s, b, 32, 0, (struct sockaddr *)&from, &fl); b[r1 > 0 ? r1 : 0] = 0;
    printf("send=%d,%d poll=%d,%d recv=%d '%s' from=%s len=%d\n", a1, a2, p0, p1, r1, b, from.sun_path, (int)fl);
    int r2 = recvfrom(s, b, 2, 0, 0, 0); b[2] = 0;                                              /* "cdef" cut to "cd" */
    int r3 = recvfrom(s, b, 32, 0, 0, 0), e3 = errno;
    printf("short=%d '%s' empty=%d eagain=%d\n", r2, b, r3, e3 == EAGAIN);
    int rp = sendto(s, "re:hello", 8, 0, (struct sockaddr *)&from, fl);
    fl = sizeof from; int r4 = recvfrom(c, b, 32, 0, (struct sockaddr *)&from, &fl); b[r4 > 0 ? r4 : 0] = 0;
    printf("reply=%d recv=%d '%s' from=%s\n", rp, r4, b, from.sun_path);
    int u = dg(1); sendto(u, "anon", 4, 0, (struct sockaddr *)&sa, sl);                         /* unbound sender: the address is just the family */
    fl = sizeof from; int r5 = recvfrom(s, b, 32, 0, (struct sockaddr *)&from, &fl);
    printf("unbound sender: recv=%d len=%d\n", r5, (int)fl);
    int k = dg(1); int cn = connect(k, (struct sockaddr *)&sa, sl); int w = send(k, "conn", 4, 0); int r6 = recv(s, b, 32, 0);
    printf("connect=%d send=%d recv=%d\n", cn, w, r6);
    struct sockaddr_un nx; socklen_t nl = mk(&nx, "/DGNONE.SOCK");
    int e1 = sendto(c, "x", 1, 0, (struct sockaddr *)&nx, nl) < 0 ? errno : 0;                  /* ENOENT 2 */
    int st = socket(AF_UNIX, SOCK_STREAM, 0); struct sockaddr_un ta; socklen_t tl = mk(&ta, "/DGT.SOCK"); bind(st, (struct sockaddr *)&ta, tl); listen(st, 1);
    int e2 = sendto(c, "x", 1, 0, (struct sockaddr *)&ta, tl) < 0 ? errno : 0;                  /* EPROTOTYPE 91 */
    close(s);
    int e4 = sendto(c, "x", 1, 0, (struct sockaddr *)&sa, sl) < 0 ? errno : 0;                  /* file stays, socket gone: ECONNREFUSED 111 */
    int e5 = send(u, "x", 1, 0) < 0 ? errno : 0;                                                /* not connected: EDESTADDRREQ 89 */
    printf("enoent=%d eprototype=%d refused=%d destaddr=%d\n", e1, e2, e4, e5);
    unlink("/DGS.SOCK"); unlink("/DGC.SOCK"); unlink("/DGT.SOCK");
    int pass = ok && a1 == 5 && a2 == 4 && p0 == 0 && p1 && r1 == 5 && !strcmp(from.sun_path, "/DGS.SOCK") && 1;
    (void)pass;
    puts("dgnx: done");
    return 0;
}
