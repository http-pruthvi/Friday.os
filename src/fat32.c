#include "kernel.h"

/* FAT32 driver. Reads long file names; creates files/folders with 8.3 names (upper-cased,
 * truncated). Finds the volume on GPT, MBR or a bare (superfloppy) disk. */

#define SECT 512
#define EOC  0x0FFFFFF8u

static struct {
    bool     ok;
    uint64_t part_lba, fat_lba, data_lba;
    uint32_t spc, nfats, fatsz, root, nclusters, hint;
} fs;

/* snapshot / restore of the mounted-volume state, so multidisk.c can look at another disk and come back without re-reading anything */
void fs_state_get(void *out) { memcpy(out, &fs, sizeof fs); }
void fs_state_put(const void *in) { memcpy(&fs, in, sizeof fs); }
size_t fs_state_size(void) { return sizeof fs; }

static inline uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static inline uint32_t le32(const uint8_t *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
static inline void put16(uint8_t *p, uint16_t v) { p[0] = v & 0xFF; p[1] = v >> 8; }
static inline void put32(uint8_t *p, uint32_t v) { put16(p, v & 0xFFFF); put16(p + 2, v >> 16); }

bool fs_ready(void)  { return fs.ok; }
uint32_t fs_root(void) { return fs.root; }

/* ---------------- FAT table access (one-sector cache, write-through) ---------------- */
static uint8_t  fc[SECT];
static uint64_t fc_sec = ~0ULL;

static bool fat_load(uint64_t sec) {
    if (fc_sec == sec) return true;
    if (!disk_read(fs.fat_lba + sec, 1, fc)) return false;
    fc_sec = sec;
    return true;
}

static uint32_t fat_get(uint32_t c) {
    if (!fat_load(c / 128)) return 0x0FFFFFFF;
    return le32(fc + (c % 128) * 4) & 0x0FFFFFFF;
}

static bool fat_set(uint32_t c, uint32_t v) {
    uint64_t sec = c / 128;
    if (!fat_load(sec)) return false;
    uint8_t *e = fc + (c % 128) * 4;
    put32(e, (le32(e) & 0xF0000000) | (v & 0x0FFFFFFF));
    for (uint32_t f = 0; f < fs.nfats; f++)
        if (!disk_write(fs.fat_lba + (uint64_t)f * fs.fatsz + sec, 1, fc)) return false;
    return true;
}

static uint32_t alloc_cluster(void) {
    for (uint32_t k = 0; k < fs.nclusters; k++) {
        uint32_t c = 2 + (fs.hint - 2 + k) % fs.nclusters;
        if (fat_get(c) == 0) {
            fat_set(c, 0x0FFFFFFF);
            fs.hint = c + 1;
            if (fs.hint >= fs.nclusters + 2) fs.hint = 2;
            return c;
        }
    }
    return 0;
}

static void free_chain(uint32_t c) {
    for (int guard = 0; c >= 2 && c < EOC && guard < 1000000; guard++) {
        uint32_t next = fat_get(c);
        fat_set(c, 0);
        c = next;
    }
}

static uint64_t cl_lba(uint32_t c) { return fs.data_lba + (uint64_t)(c - 2) * fs.spc; }
static bool rd_cluster(uint32_t c, void *buf)       { return disk_read(cl_lba(c), fs.spc, buf); }
static bool wr_cluster(uint32_t c, const void *buf) { return disk_write(cl_lba(c), fs.spc, buf); }

/* ---------------- mounting ---------------- */
static bool try_mount(uint64_t lba) {
    uint8_t s[SECT];
    if (!disk_read(lba, 1, s)) return false;
    if (s[510] != 0x55 || s[511] != 0xAA) return false;
    if (le16(s + 11) != SECT) return false;
    if (le16(s + 22) != 0) return false;                       /* FAT12/16 */
    if (memcmp(s + 82, "FAT32", 5) != 0) return false;

    uint32_t rsvd = le16(s + 14);
    fs.spc    = s[13];
    fs.nfats  = s[16];
    fs.fatsz  = le32(s + 36);
    fs.root   = le32(s + 44);
    uint32_t total = le16(s + 19) ? le16(s + 19) : le32(s + 32);
    if (!fs.spc || !fs.nfats || !fs.fatsz || fs.spc > 128) return false;

    fs.part_lba = lba;
    fs.fat_lba  = lba + rsvd;
    fs.data_lba = lba + rsvd + (uint64_t)fs.nfats * fs.fatsz;
    fs.nclusters = (total - rsvd - fs.nfats * fs.fatsz) / fs.spc;
    fs.hint = 2;
    fc_sec = ~0ULL;
    fs.ok = true;
    return true;
}

bool fs_init(void) {
    fc_sec = ~0ULL; fs.ok = false;
    uint8_t s[SECT], e[SECT];
    uint64_t cand[16];
    int nc = 0;

    if (!disk_read(0, 1, s)) return false;
    if (s[510] == 0x55 && s[511] == 0xAA) {
        if (s[450] == 0xEE) {                                  /* GPT */
            uint8_t h[SECT];
            if (disk_read(1, 1, h) && !memcmp(h, "EFI PART", 8)) {
                uint64_t el = le32(h + 72) | ((uint64_t)le32(h + 76) << 32);
                uint32_t n = le32(h + 80), esz = le32(h + 84);
                uint64_t cur = ~0ULL;
                for (uint32_t i = 0; i < n && i < 128 && nc < 15 && esz >= 128; i++) {
                    uint64_t lba = el + ((uint64_t)i * esz) / SECT;
                    uint32_t off = (uint32_t)(((uint64_t)i * esz) % SECT);
                    if (lba != cur) { if (!disk_read(lba, 1, e)) break; cur = lba; }
                    bool used = false;
                    for (int k = 0; k < 16; k++) if (e[off + k]) used = true;
                    if (used) cand[nc++] = le32(e + off + 32) | ((uint64_t)le32(e + off + 36) << 32);
                }
            }
        } else {                                               /* MBR */
            for (int i = 0; i < 4; i++)
                if (s[446 + 16 * i + 4]) cand[nc++] = le32(s + 446 + 16 * i + 8);
        }
    }
    cand[nc++] = 0;                                            /* bare FAT32 volume */

    for (int i = 0; i < nc; i++)
        if (try_mount(cand[i])) {
            char m[64];
            ksnprintf(m, sizeof m, "fat32: mounted at LBA %lu, %u sectors/cluster\n",
                      (unsigned long)fs.part_lba, fs.spc);
            serial_puts(m);
            return true;
        }
    serial_puts("fat32: no FAT32 volume found\n");
    return false;
}

/* ---------------- directories ---------------- */
static bool dir_load(uint32_t c, uint8_t **out, uint32_t *len) {
    uint32_t n = 0, cur = c;
    while (cur >= 2 && cur < EOC && n < 4096) { n++; cur = fat_get(cur); }
    if (!n) return false;
    uint32_t cs = fs.spc * SECT;
    uint8_t *buf = kmalloc((size_t)n * cs);
    if (!buf) return false;
    cur = c;
    for (uint32_t i = 0; i < n; i++) {
        if (!rd_cluster(cur, buf + (size_t)i * cs)) { kfree(buf); return false; }
        cur = fat_get(cur);
    }
    *out = buf; *len = n * cs;
    return true;
}

static bool dir_store(uint32_t c, const uint8_t *buf, uint32_t len) {
    uint32_t cs = fs.spc * SECT, cur = c;
    for (uint32_t off = 0; off < len && cur >= 2 && cur < EOC; off += cs) {
        if (!wr_cluster(cur, buf + off)) return false;
        cur = fat_get(cur);
    }
    return true;
}

static void short_name(const uint8_t *e, char *out) {
    bool lb = e[12] & 0x08, lx = e[12] & 0x10;
    int n = 0;
    for (int i = 0; i < 8 && e[i] != ' '; i++) {
        char ch = (char)e[i];
        if (lb && ch >= 'A' && ch <= 'Z') ch += 32;
        out[n++] = ch;
    }
    if (e[8] != ' ') {
        out[n++] = '.';
        for (int i = 0; i < 3 && e[8 + i] != ' '; i++) {
            char ch = (char)e[8 + i];
            if (lx && ch >= 'A' && ch <= 'Z') ch += 32;
            out[n++] = ch;
        }
    }
    out[n] = 0;
}

/* Parse the next logical entry at/after index *i. `first` = index of its first LFN slot. */
static bool scan(const uint8_t *buf, uint32_t len, uint32_t *i, fs_dirent_t *out,
                 uint32_t *first, uint32_t *idx) {
    static const uint8_t offs[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
    char lfn[64];
    bool have = false;
    uint32_t start = *i;
    memset(lfn, 0, sizeof lfn);

    while ((*i + 1) * 32 <= len) {
        const uint8_t *e = buf + (size_t)*i * 32;
        uint32_t cur = (*i)++;
        if (e[0] == 0x00) { *i = len / 32; return false; }
        if (e[0] == 0xE5) { have = false; start = *i; memset(lfn, 0, sizeof lfn); continue; }
        if (e[11] == 0x0F) {
            int seq = e[0] & 0x1F;
            if (e[0] & 0x40) { memset(lfn, 0, sizeof lfn); have = true; start = cur; }
            if (have && seq >= 1 && seq <= 5) {
                for (int k = 0; k < 13; k++) {
                    int pos = (seq - 1) * 13 + k;
                    uint8_t lo = e[offs[k]], hi = e[offs[k] + 1];
                    if (lo == 0 && hi == 0) break;
                    if (pos < 63) lfn[pos] = (hi == 0 && lo != 0xFF) ? (char)lo : '?';
                }
            }
            continue;
        }
        if (e[11] & 0x08) { have = false; start = *i; memset(lfn, 0, sizeof lfn); continue; }   /* volume label */

        if (have && lfn[0]) kstrcpy_n(out->name, lfn, sizeof out->name);
        else short_name(e, out->name);
        out->is_dir = (e[11] & 0x10) != 0;
        out->size = le32(e + 28);
        out->cluster = ((uint32_t)le16(e + 20) << 16) | le16(e + 26);
        *first = have ? start : cur;
        *idx = cur;
        return true;
    }
    return false;
}

static bool ieq(const char *a, const char *b) {
    for (;; a++, b++) {
        char x = *a, y = *b;
        if (x >= 'a' && x <= 'z') x -= 32;
        if (y >= 'a' && y <= 'z') y -= 32;
        if (x != y) return false;
        if (!x) return true;
    }
}

int fs_list(uint32_t dir, fs_dirent_t *out, int max) {
    if (!fs.ok) return -1;
    uint8_t *buf; uint32_t len;
    if (!dir_load(dir, &buf, &len)) return -1;
    int n = 0;
    uint32_t i = 0, first, idx;
    fs_dirent_t d;
    while (n < max && scan(buf, len, &i, &d, &first, &idx)) {
        if (!kstrcmp(d.name, ".")) continue;
        if (!kstrcmp(d.name, "..") && d.cluster == 0) d.cluster = fs.root;
        out[n++] = d;
    }
    kfree(buf);
    return n;
}

bool fs_find(uint32_t dir, const char *name, fs_dirent_t *out) {
    if (!fs.ok) return false;
    uint8_t *buf; uint32_t len;
    if (!dir_load(dir, &buf, &len)) return false;
    uint32_t i = 0, first, idx;
    fs_dirent_t d;
    bool found = false;
    while (scan(buf, len, &i, &d, &first, &idx))
        if (ieq(d.name, name)) { *out = d; found = true; break; }
    kfree(buf);
    return found;
}

int fs_read_file(uint32_t cluster, uint32_t size, void *buf, uint32_t max) {
    if (!fs.ok) return -1;
    if (size > max) size = max;
    uint32_t cs = fs.spc * SECT;
    uint8_t *cb = kmalloc(cs);
    if (!cb) return -1;
    uint32_t done = 0, c = cluster;
    while (done < size && c >= 2 && c < EOC) {
        if (!rd_cluster(c, cb)) { kfree(cb); return -1; }
        uint32_t n = size - done < cs ? size - done : cs;
        memcpy((uint8_t *)buf + done, cb, n);
        done += n;
        c = fat_get(c);
    }
    kfree(cb);
    return (int)done;
}

/* ---------------- writing ---------------- */
static bool make83(const char *name, uint8_t *out) {
    if (!name[0] || !kstrcmp(name, ".") || !kstrcmp(name, "..")) return false;
    memset(out, ' ', 11);
    const char *dot = NULL;
    for (const char *p = name; *p; p++) if (*p == '.') dot = p;
    int n = 0;
    for (const char *p = name; *p && p != dot && n < 8; p++) {
        char ch = *p;
        if (ch >= 'a' && ch <= 'z') ch -= 32;
        if (!((ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_' || ch == '-')) ch = '_';
        out[n++] = (uint8_t)ch;
    }
    if (dot) {
        int k = 0;
        for (const char *p = dot + 1; *p && k < 3; p++) {
            char ch = *p;
            if (ch >= 'a' && ch <= 'z') ch -= 32;
            if (!((ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_' || ch == '-')) ch = '_';
            out[8 + k++] = (uint8_t)ch;
        }
    }
    return n > 0;
}

static void stamp(uint8_t *e) {
    int h, m, s, y, mo, d;
    rtc_get(&h, &m, &s);
    rtc_date(&y, &mo, &d);
    uint16_t t = (uint16_t)((h << 11) | (m << 5) | (s / 2));
    uint16_t dt = (uint16_t)(((y - 1980) << 9) | (mo << 5) | d);
    put16(e + 14, t); put16(e + 16, dt);          /* created */
    put16(e + 18, dt);                            /* accessed */
    put16(e + 22, t); put16(e + 24, dt);          /* written */
}

/* ---- long file names ---- */
static bool plain83(const char *name) {                       /* fits 8.3 exactly as typed (upper case): no LFN needed */
    int base = 0, ext = 0; bool dot = false;
    for (const char *p = name; *p; p++) {
        char c = *p;
        if (c == '.') { if (dot || p == name) return false; dot = true; continue; }
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
        if (dot) ext++; else base++;
    }
    return base >= 1 && base <= 8 && ext <= 3;
}

static uint8_t lfn_sum(const uint8_t *sfn) {
    uint8_t s = 0;
    for (int i = 0; i < 11; i++) s = (uint8_t)(((s & 1) ? 0x80 : 0) + (s >> 1) + sfn[i]);
    return s;
}

static bool sfn_taken(const uint8_t *buf, uint32_t len, const uint8_t *sfn) {
    for (uint32_t i = 0; (i + 1) * 32 <= len; i++) {
        const uint8_t *e = buf + (size_t)i * 32;
        if (e[0] == 0x00) break;
        if (e[0] == 0xE5 || e[11] == 0x0F) continue;
        if (!memcmp(e, sfn, 11)) return true;
    }
    return false;
}

/* `count` consecutive free 32-byte slots; the directory grows by a cluster when needed. */
static bool find_slots(uint32_t dir, uint8_t **buf, uint32_t *len, int count, uint32_t *slot) {
    for (;;) {
        uint32_t run = 0;
        for (uint32_t i = 0; (i + 1) * 32 <= *len; i++) {
            uint8_t f = (*buf)[(size_t)i * 32];
            if (f == 0x00 || f == 0xE5) { if (++run == (uint32_t)count) { *slot = i + 1 - (uint32_t)count; return true; } }
            else run = 0;
        }
        uint32_t last = dir, nxt;
        while ((nxt = fat_get(last)) >= 2 && nxt < EOC) last = nxt;
        uint32_t nc = alloc_cluster();
        if (!nc) return false;
        uint32_t cs = fs.spc * SECT;
        uint8_t *z = kzalloc(cs);
        if (!z) { free_chain(nc); return false; }
        bool ok = wr_cluster(nc, z) && fat_set(last, nc);
        kfree(z);
        if (!ok) return false;
        kfree(*buf);
        if (!dir_load(dir, buf, len)) return false;
    }
}

/* Reserve directory space for `name` (with LFN slots when needed). *se = the short (real) entry, zeroed, name filled. */
static bool new_entry(uint32_t dir, uint8_t **buf, uint32_t *len, const char *name, uint8_t **se) {
    size_t nl = kstrlen(name);
    if (nl == 0 || nl > 63) return false;
    for (const char *p = name; *p; p++) if ((uint8_t)*p < 32 || (uint8_t)*p > 126 || *p == '/' || *p == '\\' || *p == ':' || *p == '*' || *p == '?' || *p == '"' || *p == '<' || *p == '>' || *p == '|') return false;
    uint32_t slot;
    if (plain83(name)) {
        uint8_t n83[11];
        if (!make83(name, n83) || !find_slots(dir, buf, len, 1, &slot)) return false;
        uint8_t *e = *buf + (size_t)slot * 32;
        memset(e, 0, 32); memcpy(e, n83, 11);
        *se = e;
        return true;
    }
    /* short alias: BASE~N.EXT, unique in this directory */
    uint8_t sfn[11];
    const char *dot = NULL;
    for (const char *p = name; *p; p++) if (*p == '.') dot = p;
    char base[9], ext[4]; int bn = 0, en = 0;
    for (const char *p = name; *p && p != dot && bn < 6; p++) {
        char c = *p; if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        if (c == '.' || c == ' ') continue;
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) c = '_';
        base[bn++] = c;
    }
    if (bn == 0) base[bn++] = '_';
    if (dot) for (const char *p = dot + 1; *p && en < 3; p++) {
        char c = *p; if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) c = '_';
        ext[en++] = c;
    }
    bool ok = false;
    for (int n = 1; n < 1000 && !ok; n++) {
        char num[8]; int k = ksnprintf(num, sizeof num, "~%d", n);
        memset(sfn, ' ', 11);
        int bl = bn; if (bl + k > 8) bl = 8 - k;
        for (int i = 0; i < bl; i++) sfn[i] = (uint8_t)base[i];
        for (int i = 0; i < k; i++) sfn[bl + i] = (uint8_t)num[i];
        for (int i = 0; i < en; i++) sfn[8 + i] = (uint8_t)ext[i];
        ok = !sfn_taken(*buf, *len, sfn);
    }
    if (!ok) return false;
    int nsl = (int)((nl + 12) / 13);
    if (!find_slots(dir, buf, len, nsl + 1, &slot)) return false;
    uint8_t sum = lfn_sum(sfn);
    static const uint8_t offs[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
    for (int q = 0; q < nsl; q++) {                           /* highest sequence number comes first on disk */
        int seq = nsl - q;
        uint8_t *e = *buf + (size_t)(slot + (uint32_t)q) * 32;
        memset(e, 0, 32);
        e[0] = (uint8_t)(seq | (q == 0 ? 0x40 : 0));
        e[11] = 0x0F; e[13] = sum;
        for (int k = 0; k < 13; k++) {
            size_t pos = (size_t)(seq - 1) * 13 + (size_t)k;
            uint16_t ch = pos < nl ? (uint16_t)(uint8_t)name[pos] : pos == nl ? 0x0000 : 0xFFFF;
            put16(e + offs[k], ch);
        }
    }
    uint8_t *e = *buf + (size_t)(slot + (uint32_t)nsl) * 32;
    memset(e, 0, 32); memcpy(e, sfn, 11);
    *se = e;
    return true;
}

bool fs_write_file(uint32_t dir, const char *name, const void *data, uint32_t size) {
    if (!fs.ok) return false;
    if (sysprot_denies(dir, name)) return false;
    uint8_t *buf; uint32_t len;
    if (!dir_load(dir, &buf, &len)) return false;

    uint32_t i = 0, first, idx, slot = 0;
    fs_dirent_t d;
    bool found = false;
    while (scan(buf, len, &i, &d, &first, &idx))
        if (ieq(d.name, name)) { found = true; slot = idx; break; }
    if (found && (buf[(size_t)slot * 32 + 11] & 0x10)) { kfree(buf); return false; }
    if (!found && (!name[0] || kstrlen(name) > 63)) { kfree(buf); return false; }

    /* allocate and fill the new cluster chain first, so a failure never loses the old data */
    uint32_t cs = fs.spc * SECT, ncl = (size + cs - 1) / cs, start = 0, prev = 0;
    for (uint32_t k = 0; k < ncl; k++) {
        uint32_t c = alloc_cluster();
        if (!c) { free_chain(start); kfree(buf); return false; }
        if (prev) fat_set(prev, c); else start = c;
        prev = c;
    }
    uint8_t *cb = kmalloc(cs);
    if (!cb) { free_chain(start); kfree(buf); return false; }
    uint32_t c = start, off = 0;
    while (c >= 2 && c < EOC && off < size) {
        uint32_t n = size - off < cs ? size - off : cs;
        memcpy(cb, (const uint8_t *)data + off, n);
        memset(cb + n, 0, cs - n);
        if (!wr_cluster(c, cb)) { kfree(cb); free_chain(start); kfree(buf); return false; }
        off += n;
        c = fat_get(c);
    }
    kfree(cb);

    if (found) {
        uint8_t *e = buf + (size_t)slot * 32;
        uint32_t old = ((uint32_t)le16(e + 20) << 16) | le16(e + 26);
        put16(e + 20, (uint16_t)(start >> 16)); put16(e + 26, (uint16_t)start);
        put32(e + 28, size);
        e[11] |= 0x20;
        stamp(e);
        if (dir_store(dir, buf, len)) free_chain(old);
        kfree(buf);
        return true;
    }

    uint8_t *e;
    if (!new_entry(dir, &buf, &len, name, &e)) { free_chain(start); kfree(buf); return false; }
    e[11] = 0x20;
    stamp(e);
    put16(e + 20, (uint16_t)(start >> 16)); put16(e + 26, (uint16_t)start);
    put32(e + 28, size);
    bool ok = dir_store(dir, buf, len);
    kfree(buf);
    if (!ok) free_chain(start);
    return ok;
}

bool fs_mkdir(uint32_t dir, const char *name) {
    if (!fs.ok) return false;
    if (sysprot_denies(dir, name)) return false;
    if (!name[0] || !kstrcmp(name, ".") || !kstrcmp(name, "..") || kstrlen(name) > 63) return false;
    uint8_t *buf; uint32_t len;
    if (!dir_load(dir, &buf, &len)) return false;

    uint32_t i = 0, first, idx;
    fs_dirent_t d;
    while (scan(buf, len, &i, &d, &first, &idx))
        if (ieq(d.name, name)) { kfree(buf); return false; }       /* already exists */

    uint32_t c = alloc_cluster();
    if (!c) { kfree(buf); return false; }
    uint32_t cs = fs.spc * SECT;
    uint8_t *cb = kzalloc(cs);
    if (!cb) { free_chain(c); kfree(buf); return false; }
    memset(cb, ' ', 11); cb[0] = '.'; cb[11] = 0x10;
    put16(cb + 20, (uint16_t)(c >> 16)); put16(cb + 26, (uint16_t)c);
    memset(cb + 32, ' ', 11); cb[32] = '.'; cb[33] = '.'; cb[32 + 11] = 0x10;
    uint32_t parent = (dir == fs.root) ? 0 : dir;
    put16(cb + 32 + 20, (uint16_t)(parent >> 16)); put16(cb + 32 + 26, (uint16_t)parent);
    bool ok = wr_cluster(c, cb);
    kfree(cb);
    uint8_t *e;
    if (!ok || !new_entry(dir, &buf, &len, name, &e)) { free_chain(c); kfree(buf); return false; }
    e[11] = 0x10;
    stamp(e);
    put16(e + 20, (uint16_t)(c >> 16)); put16(e + 26, (uint16_t)c);
    ok = dir_store(dir, buf, len);
    kfree(buf);
    if (!ok) free_chain(c);
    return ok;
}

bool fs_delete(uint32_t dir, const char *name) {
    if (!fs.ok) return false;
    if (sysprot_denies(dir, name)) return false;
    uint8_t *buf; uint32_t len;
    if (!dir_load(dir, &buf, &len)) return false;
    uint32_t i = 0, first, idx;
    fs_dirent_t d;
    bool found = false;
    while (scan(buf, len, &i, &d, &first, &idx))
        if (ieq(d.name, name)) { found = true; break; }
    if (!found || !kstrcmp(d.name, ".") || !kstrcmp(d.name, "..")) { kfree(buf); return false; }

    if (d.is_dir) {                                            /* only empty folders */
        fs_dirent_t sub[4];
        int n = fs_list(d.cluster, sub, 4);
        for (int k = 0; k < n; k++)
            if (kstrcmp(sub[k].name, "..")) { kfree(buf); return false; }
    }
    for (uint32_t k = first; k <= idx; k++) buf[(size_t)k * 32] = 0xE5;
    bool ok = dir_store(dir, buf, len);
    kfree(buf);
    if (ok && d.cluster >= 2) free_chain(d.cluster);
    return ok;
}
