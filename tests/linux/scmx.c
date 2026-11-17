#define _GNU_SOURCE
#include <stdio.h>
#include <unistd.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
static int send_fd(int s, int fd, char tag){
    char cb[CMSG_SPACE(sizeof(int))]; memset(cb, 0, sizeof cb);
    struct iovec io = { &tag, 1 }; struct msghdr m = { 0 }; m.msg_iov = &io; m.msg_iovlen = 1; m.msg_control = cb; m.msg_controllen = sizeof cb;
    struct cmsghdr *c = CMSG_FIRSTHDR(&m); c->cmsg_level = SOL_SOCKET; c->cmsg_type = SCM_RIGHTS; c->cmsg_len = CMSG_LEN(sizeof(int)); memcpy(CMSG_DATA(c), &fd, sizeof fd);
    return sendmsg(s, &m, 0);
}
static int recv_fd(int s, char *tag, int *flags){
    char cb[CMSG_SPACE(sizeof(int))]; memset(cb, 0, sizeof cb);
    struct iovec io = { tag, 1 }; struct msghdr m = { 0 }; m.msg_iov = &io; m.msg_iovlen = 1; m.msg_control = cb; m.msg_controllen = sizeof cb;
    int r = recvmsg(s, &m, 0); if (flags) *flags = m.msg_flags;
    if (r < 0) return -2;
    struct cmsghdr *c = CMSG_FIRSTHDR(&m);
    if (!c || c->cmsg_type != SCM_RIGHTS) return -1;
    int fd; memcpy(&fd, CMSG_DATA(c), sizeof fd); return fd;
}
int main(void){
    int sv[2], p[2]; socketpair(AF_UNIX, SOCK_STREAM, 0, sv); pipe(p);
    int s = send_fd(sv[0], p[1], 'W'); close(p[1]);               /* the original write end is closed: only the passed copy keeps the pipe open */
    char tag = 0; int fl = 0, w = recv_fd(sv[1], &tag, &fl);
    int wr = w >= 0 ? (int)write(w, "hi", 2) : -9; close(w);
    char b[8] = { 0 }; int rd = read(p[0], b, 8);
    printf("pass: sent=%d tag=%c newfd=%d wrote=%d read=%d '%s' eof=%d\n", s, tag, w >= 0, wr, rd, b, (int)read(p[0], b, 8));
    int ok1 = s == 1 && tag == 'W' && w >= 0 && wr == 2 && rd == 2 && !strcmp(b, "hi");
    fflush(stdout); int q[2]; pipe(q); int pid = fork();
    if (pid == 0) {                                                 /* child receives the read end of q and reads from it */
        char t; int f = recv_fd(sv[1], &t, 0); char x[8] = { 0 }; int n = f >= 0 ? (int)read(f, x, 8) : -1;
        printf("child: tag=%c got '%s' n=%d\n", t, x, n); return n == 3 && !strcmp(x, "abc") ? 0 : 1;
    }
    send_fd(sv[0], q[0], 'R'); close(q[0]); write(q[1], "abc", 3);
    int st; waitpid(pid, &st, 0);
    int ok2 = WIFEXITED(st) && WEXITSTATUS(st) == 0;
    char cb2[1]; struct iovec io = { &tag, 1 }; struct msghdr m = { 0 }; m.msg_iov = &io; m.msg_iovlen = 1; (void)cb2;
    send_fd(sv[0], q[1], 'N'); m.msg_control = 0; int r = recvmsg(sv[1], &m, 0);
    printf("noctrl: r=%d flags_ctrunc=%d\n", r, (m.msg_flags & MSG_CTRUNC) != 0);
    puts(ok1 && ok2 && r == 1 ? "scmx: PASS" : "scmx: FAIL"); return 0;
}
