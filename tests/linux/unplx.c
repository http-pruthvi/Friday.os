#include <stdio.h>
#include <sys/stat.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <sys/epoll.h>
static socklen_t mk(struct sockaddr_un *a, const char *p) { memset(a, 0, sizeof *a); a->sun_family = AF_UNIX; strcpy(a->sun_path, p); return (socklen_t)(2 + strlen(p) + 1); }
int main(void) {
    unlink("/UNP.SOCK"); unlink("/IDLE.SOCK");                                         /* leftovers of an earlier run stay on the disk, like on Linux */
    struct sockaddr_un a; socklen_t al = mk(&a, "/UNP.SOCK");
    int s = socket(AF_UNIX, SOCK_STREAM, 0);
    if (s < 0 || bind(s, (struct sockaddr *)&a, al) || listen(s, 4)) { printf("unplx: bind/listen failed %d\n", errno); return 1; }
    int s2 = socket(AF_UNIX, SOCK_STREAM, 0);
    int e1 = bind(s2, (struct sockaddr *)&a, al) ? errno : 0;                         /* EADDRINUSE 98 */
    struct sockaddr_un m; socklen_t ml = mk(&m, "/NOPE.SOCK");
    int e2 = connect(s2, (struct sockaddr *)&m, ml) ? errno : 0;                      /* ENOENT 2 */
    printf("addrinuse=%d missing=%d\n", e1, e2);
    int u = socket(AF_UNIX, SOCK_STREAM, 0); struct sockaddr_un n; socklen_t nl = mk(&n, "/IDLE.SOCK");
    bind(u, (struct sockaddr *)&n, nl);
    int t = socket(AF_UNIX, SOCK_STREAM, 0);
    printf("refused=%d\n", connect(t, (struct sockaddr *)&n, nl) ? errno : 0);        /* ECONNREFUSED 111 */
    char nm[64]; socklen_t nml = sizeof nm; getsockname(s, (struct sockaddr *)nm, &nml);
    printf("name=%s len=%d\n", nm + 2, (int)nml);
    pid_t c = fork();
    if (c == 0) {
        close(s);
        int k = socket(AF_UNIX, SOCK_STREAM, 0);
        if (connect(k, (struct sockaddr *)&a, al)) return 3;
        if (write(k, "hello", 5) != 5) return 4;
        char b[32]; int r = read(k, b, sizeof b - 1); b[r > 0 ? r : 0] = 0;
        return strcmp(b, "re:hello") ? 5 : 0;
    }
    int ep = epoll_create1(0); struct epoll_event ev = { .events = EPOLLIN, .data.fd = s }, out[2];
    epoll_ctl(ep, EPOLL_CTL_ADD, s, &ev);
    int n1 = epoll_wait(ep, out, 2, 5000);
    int cs = accept(s, 0, 0);
    char b[32]; int r = read(cs, b, sizeof b - 1); b[r > 0 ? r : 0] = 0;
    char o[40]; snprintf(o, sizeof o, "re:%s", b); write(cs, o, strlen(o));
    int st = 0; waitpid(c, &st, 0);
    int fl = fcntl(s, F_GETFL); fcntl(s, F_SETFL, fl | O_NONBLOCK);
    int again = accept(s, 0, 0) < 0 ? errno : 0;                                       /* EAGAIN 11 */
    char eof[4]; int r2 = read(cs, eof, 4);                                           /* client exited: EOF */
    printf("epoll=%d got=%s child=%d again=%d eof=%d\n", n1, b, WEXITSTATUS(st), again, r2);
    struct sockaddr_un ab; socklen_t abl = 2 + 1 + 4; memset(&ab, 0, sizeof ab); ab.sun_family = AF_UNIX; memcpy(ab.sun_path + 1, "abst", 4);
    int a1 = socket(AF_UNIX, SOCK_STREAM, 0), a2 = socket(AF_UNIX, SOCK_STREAM, 0);
    int okb = bind(a1, (struct sockaddr *)&ab, abl) == 0 && listen(a1, 1) == 0 && connect(a2, (struct sockaddr *)&ab, abl) == 0;
    int a3 = accept(a1, 0, 0); write(a2, "x", 1); char xb[2]; int xr = read(a3, xb, 1);
    printf("abstract=%d data=%d\n", okb, xr);
    struct stat sb; int fs_ok = stat("/UNP.SOCK", &sb) == 0 && S_ISSOCK(sb.st_mode);
    int ul = unlink("/UNP.SOCK"); int tt = socket(AF_UNIX, SOCK_STREAM, 0); int ec = connect(tt, (struct sockaddr *)&a, al) ? errno : 0;   /* ENOENT 2 */
    int rs = socket(AF_UNIX, SOCK_STREAM, 0); int rb = bind(rs, (struct sockaddr *)&a, al) == 0 && listen(rs, 1) == 0;                     /* name is free again */
    printf("filesock=%d unlink=%d afterunlink=%d rebind=%d exists=%d\n", fs_ok, ul, ec, rb, access("/UNP.SOCK", F_OK) == 0);
    unlink("/UNP.SOCK"); unlink("/IDLE.SOCK");
    puts("unplx: done");
    return 0;
}
