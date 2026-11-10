#include "kernel.h"

/* fpkg: tiny package installer. `fpkg get URL [NAME]` downloads a (static Linux x86-64) program over
 * http:// or https:// (redirects followed) and stores it in /BIN, where the Terminal can run it. */

#define FP_MAX (24u << 20)

static bool split(const char *u, char *host, int hm, uint16_t *port, char *path, int pm, bool *tls) {
    *tls = false;
    if (!kstrncmp(u, "https://", 8)) { *tls = true; u += 8; } else if (!kstrncmp(u, "http://", 7)) u += 7; else return false;
    int i = 0;
    while (*u && *u != '/' && *u != ':' && i < hm - 1) host[i++] = *u++;
    host[i] = 0;
    *port = *tls ? 443 : 80;
    if (*u == ':') { u++; int p = 0; while (*u >= '0' && *u <= '9') p = p * 10 + (*u++ - '0'); if (p) *port = (uint16_t)p; }
    kstrcpy_n(path, *u ? u : "/", (size_t)pm);
    return host[0] != 0;
}

static void resolve(const char *base, const char *loc, char *out, int max) {
    if (!kstrncmp(loc, "http://", 7) || !kstrncmp(loc, "https://", 8)) { kstrcpy_n(out, loc, (size_t)max); return; }
    char org[200]; kstrcpy_n(org, base, sizeof org);
    int sl = 0, i = 0;
    for (; org[i]; i++) if (org[i] == '/' && ++sl == 3) break;
    org[i] = 0;
    ksnprintf(out, (size_t)max, "%s%s%s", org, loc[0] == '/' ? "" : "/", loc);
}

/* returns bytes stored (>0) or a negative error; msg gets a short reason */
int fpkg_get(const char *url0, const char *name, char *msg, int mmax) {
    char url[200];
    kstrcpy_n(url, url0, sizeof url);
    if (!fs_ready()) { kstrcpy_n(msg, "no filesystem", (size_t)mmax); return -1; }
    uint32_t cap = FP_MAX;
    char *buf = NULL;
    while (cap >= (2u << 20) && !(buf = kmalloc(cap))) cap /= 2;          /* biggest block the heap can give */
    if (!buf) { kstrcpy_n(msg, "out of memory", (size_t)mmax); return -1; }
    int n = -1;
    for (int hop = 0; hop < 6; hop++) {
        char host[64], path[160]; uint16_t port; bool tls; int status = 0;
        if (!split(url, host, sizeof host, &port, path, sizeof path, &tls)) { kstrcpy_n(msg, "bad URL (use http:// or https://)", (size_t)mmax); goto out; }
        n = http_get_ex(host, port, path, buf, (int)cap, &status, tls);
        if (n < 0) {
            if (n == -5 && tls_err[0]) ksnprintf(msg, (size_t)mmax, "secure connection refused: %s", tls_err);
            else ksnprintf(msg, (size_t)mmax, "download failed (%d)", n);
            n = -2; goto out;
        }
        if ((status == 301 || status == 302 || status == 303 || status == 307 || status == 308) && http_location[0]) {
            char loc[200]; resolve(url, http_location, loc, sizeof loc);
            kstrcpy_n(url, loc, sizeof url);
            continue;
        }
        if (status >= 400) { ksnprintf(msg, (size_t)mmax, "server said HTTP %d", status); n = -3; goto out; }
        if (n < 4 || (buf[0] != 0x7F || buf[1] != 'E' || buf[2] != 'L' || buf[3] != 'F')) { kstrcpy_n(msg, "not an ELF program", (size_t)mmax); n = -4; goto out; }
        fs_dirent_t bd;
        uint32_t dir = fs_root();
        if (fs_find(fs_root(), "BIN", &bd) && bd.is_dir) dir = bd.cluster;
        sysprot_unlock(1); bool wok = fs_write_file(dir, name, buf, (uint32_t)n); sysprot_unlock(-1);
        if (!wok) { kstrcpy_n(msg, "could not write to disk (8.3 name?)", (size_t)mmax); n = -5; goto out; }
        msg[0] = 0;
        goto out;
    }
    kstrcpy_n(msg, "too many redirects", (size_t)mmax);
    n = -6;
out:
    kfree(buf);
    return n;
}
