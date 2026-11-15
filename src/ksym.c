#include "kernel.h"

/* Kernel symbol lookup for crash reports. /KSYMS.TXT is generated at build time (nm -n kernel.elf: "ADDR name" for every
 * function, sorted by address) and sits on the disk next to the kernel it belongs to. */
static char *syms; static unsigned syms_n; static bool tried;

static void load(void) {
    if (tried) return;
    tried = true;
    fs_dirent_t e;
    if (!fs_ready() || !fs_find(fs_root(), "KSYMS.TXT", &e) || e.is_dir || e.size == 0 || e.size > (1u << 20)) return;
    syms = kmalloc(e.size + 1);
    if (!syms) return;
    int n = fs_read_file(e.cluster, e.size, syms, e.size);
    if (n <= 0) { kfree(syms); syms = NULL; return; }
    syms_n = (unsigned)n; syms[n] = 0;
}

static uint64_t hexval(const char *s, unsigned *used) {
    uint64_t v = 0; unsigned i = 0;
    for (; s[i]; i++) {
        char c = s[i]; int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (d < 0) break;
        v = (v << 4) | (uint64_t)d;
    }
    *used = i;
    return v;
}

bool ksym_lookup(uint64_t addr, char *out, int max) {
    load();
    if (!syms) return false;
    uint64_t best = 0; const char *bn = NULL;
    for (unsigned i = 0; i < syms_n; ) {
        unsigned u; uint64_t a = hexval(syms + i, &u);
        const char *name = syms + i + u + 1;
        if (u == 16 && a <= addr) { best = a; bn = name; } else if (u == 16 && a > addr) break;
        while (i < syms_n && syms[i] != '\n') i++;
        i++;
    }
    if (!bn) return false;
    int k = 0;
    while (bn[k] && bn[k] != '\n' && k < 60) k++;
    char nm[64]; memcpy(nm, bn, (size_t)k); nm[k] = 0;
    ksnprintf(out, (size_t)max, "%s+0x%x", nm, (unsigned)(addr - best));
    return true;
}

/* parse "0x..." / hex text */
bool ksym_parse(const char *s, uint64_t *v) {
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
    unsigned u; *v = hexval(s, &u);
    return u > 0;
}
