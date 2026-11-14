#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
int main(void){
    int s = socket(AF_INET, SOCK_STREAM, 0), one = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(8080), .sin_addr.s_addr = htonl(INADDR_ANY) };
    if (bind(s, (struct sockaddr *)&a, sizeof a) < 0) { puts("srvlx: bind failed"); return 1; }
    if (listen(s, 4) < 0) { puts("srvlx: listen failed"); return 1; }
    puts("srvlx: listening on 8080"); fflush(stdout);
    for (int n = 1; n <= 3; n++) {
        struct sockaddr_in p; socklen_t pl = sizeof p;
        int c = accept(s, (struct sockaddr *)&p, &pl);
        if (c < 0) { puts("srvlx: accept failed"); return 1; }
        char req[1024]; int got = 0, r;
        while (got < 1000 && (r = read(c, req + got, sizeof req - 1 - got)) > 0) { got += r; req[got] = 0; if (strstr(req, "\r\n\r\n")) break; }
        if (!strncmp(req, "GET /big", 8)) {
            static char big[100000];
            for (int i = 0; i < 100000; i++) big[i] = (char)('A' + (i * 7) % 26);
            char h[128]; int hl = snprintf(h, sizeof h, "HTTP/1.0 200 OK\r\nContent-Length: 100000\r\nConnection: close\r\n\r\n");
            write(c, h, hl);
            for (int off = 0; off < 100000; ) { int k = write(c, big + off, 100000 - off); if (k <= 0) break; off += k; }
        } else {
            char body[128], h[256];
            int bl = snprintf(body, sizeof body, "hello from Friday OS, request %d from port %d\n", n, ntohs(p.sin_port) > 0);
            int hl = snprintf(h, sizeof h, "HTTP/1.0 200 OK\r\nContent-Length: %d\r\nConnection: close\r\n\r\n", bl);
            write(c, h, hl); write(c, body, bl);
        }
        close(c);
        printf("srvlx: served %d\n", n); fflush(stdout);
    }
    close(s); puts("srvlx: done"); return 0;
}
