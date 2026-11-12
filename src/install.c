#include "kernel.h"
#include "office.h"

/* Installer engine. Copies the running Friday OS onto another disk: GPT + one EFI System Partition (FAT32) + every file.
 * Work is split into small steps (inst_step) so a UI can keep drawing a progress bar. It never touches the disk we booted from. */

#define PART_START   2048u
#define MAX_PART     67108864ull          /* 32 GB cap: FAT32 stays small and quick to format */
#define MIN_SECTORS  409600ull            /* 200 MB */
#define MAX_ITEMS    700
#define PATH_MAX_    96
#define ZERO_CHUNK   128

typedef struct { char path[PATH_MAX_]; bool dir; uint32_t size; } item_t;

enum { PH_IDLE, PH_FORMAT, PH_SCAN, PH_COPY, PH_CONFIG, PH_DONE, PH_FAIL };

static struct {
    int phase, target, boot;
    uint64_t total, part_start, part_secs;
    uint32_t spc, fatsz, nclusters;
    uint64_t zero_pos, zero_end;           /* zeroing progress for the FAT area (absolute LBA) */
    item_t *items; int nitems, cur;
    uint8_t *zero;
    inst_opts_t opt;
    char msg[96];
    int pct;
    uint64_t seed;
} st;

static uint64_t rnd(void) { st.seed = st.seed * 6364136223846793005ULL + 1442695040888963407ULL; return st.seed >> 17; }
static void set_msg(const char *m) { kstrcpy_n(st.msg, m, sizeof st.msg); }
static bool fail(const char *m) { set_msg(m); st.phase = PH_FAIL; serial_puts("install: "); serial_puts(m); serial_puts("\n"); return false; }
static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static void put64(uint8_t *p, uint64_t v) { put32(p, (uint32_t)v); put32(p + 4, (uint32_t)(v >> 32)); }

const char *inst_message(void) { return st.msg; }
int  inst_percent(void) { return st.pct; }
bool inst_done(void) { return st.phase == PH_DONE; }
bool inst_failed(void) { return st.phase == PH_FAIL; }
bool inst_running(void) { return st.phase != PH_IDLE && st.phase != PH_DONE && st.phase != PH_FAIL; }

/* ---- partition table ---- */
static bool write_gpt(void) {
    uint8_t *b = kzalloc(512 * 34 + 512);
    if (!b) return false;
    uint64_t last = st.total - 1;
    uint8_t guid_disk[16], guid_part[16];
    for (int i = 0; i < 16; i++) { guid_disk[i] = (uint8_t)rnd(); guid_part[i] = (uint8_t)rnd(); }
    uint8_t *ent = b + 512 * 2;                                              /* 32 sectors of entries (index 2..33) */
    static const uint8_t ESP[16] = { 0x28, 0x73, 0x2A, 0xC1, 0x1F, 0xF8, 0xD2, 0x11, 0xBA, 0x4B, 0x00, 0xA0, 0xC9, 0x3E, 0xC9, 0x3B };
    memcpy(ent, ESP, 16); memcpy(ent + 16, guid_part, 16);
    put64(ent + 32, st.part_start); put64(ent + 40, st.part_start + st.part_secs - 1);
    const char *nm = "Friday OS"; for (int i = 0; nm[i]; i++) ent[56 + 2 * i] = (uint8_t)nm[i];
    uint32_t ecrc = crc32_calc(0, ent, 128 * 128);
    uint8_t *mbr = b;
    mbr[446 + 2] = 0x02; mbr[446 + 4] = 0xEE; mbr[446 + 5] = mbr[446 + 6] = mbr[446 + 7] = 0xFF;
    put32(mbr + 446 + 8, 1); put32(mbr + 446 + 12, last > 0xFFFFFFFFull ? 0xFFFFFFFFu : (uint32_t)last);
    mbr[510] = 0x55; mbr[511] = 0xAA;
    for (int pass = 0; pass < 2; pass++) {
        uint8_t h[512]; memset(h, 0, sizeof h);
        memcpy(h, "EFI PART", 8); put32(h + 8, 0x00010000); put32(h + 12, 92);
        put64(h + 24, pass ? last : 1); put64(h + 32, pass ? 1 : last);
        put64(h + 40, 34); put64(h + 48, last - 33);
        memcpy(h + 56, guid_disk, 16);
        put64(h + 72, pass ? last - 32 : 2); put32(h + 80, 128); put32(h + 84, 128); put32(h + 88, ecrc);
        put32(h + 16, crc32_calc(0, h, 92));
        if (pass == 0) memcpy(b + 512, h, 512);
        else { if (!disk_write(last, 1, h)) { kfree(b); return false; } }
    }
    bool ok = disk_write(0, 34, b) && disk_write(last - 32, 32, ent);        /* MBR, primary header, entries / backup entries */
    kfree(b);
    return ok;
}

/* ---- FAT32 format ---- */
static void geometry(void) {
    uint32_t spc = 8;
    while (st.part_secs / spc > 0x0FFFFFF0u / 1 && spc < 64) spc *= 2;
    while (st.part_secs / spc < 70000 && spc > 1) spc /= 2;
    st.spc = spc;
    st.fatsz = (uint32_t)((((st.part_secs - 32) / spc + 2 + 127) / 128) + 1);
    st.nclusters = (uint32_t)((st.part_secs - 32 - 2ull * st.fatsz) / spc);
}

static bool write_boot_sectors(void) {
    uint8_t s[512]; memset(s, 0, sizeof s);
    s[0] = 0xEB; s[1] = 0x58; s[2] = 0x90; memcpy(s + 3, "FRIDAYOS", 8);
    s[11] = 0; s[12] = 2; s[13] = (uint8_t)st.spc; s[14] = 32; s[15] = 0; s[16] = 2;
    s[21] = 0xF8; s[24] = 32; s[26] = 64;
    put32(s + 28, (uint32_t)st.part_start); put32(s + 32, (uint32_t)st.part_secs); put32(s + 36, st.fatsz);
    put32(s + 44, 2); s[48] = 1; s[50] = 6; s[64] = 0x80; s[66] = 0x29;
    put32(s + 67, (uint32_t)rnd()); memcpy(s + 71, "FRIDAY     ", 11); memcpy(s + 82, "FAT32   ", 8);
    s[510] = 0x55; s[511] = 0xAA;
    uint8_t fi[512]; memset(fi, 0, sizeof fi);
    memcpy(fi, "RRaA", 4); memcpy(fi + 484, "rrAa", 4); put32(fi + 488, 0xFFFFFFFFu); put32(fi + 492, 0xFFFFFFFFu); fi[510] = 0x55; fi[511] = 0xAA; fi[508] = 0; fi[509] = 0;
    put32(fi + 508, 0xAA550000u);
    uint64_t p = st.part_start;
    return disk_write(p, 1, s) && disk_write(p + 1, 1, fi) && disk_write(p + 6, 1, s) && disk_write(p + 7, 1, fi);
}

static bool write_fat_heads(void) {                                          /* FAT entries 0,1 and the root directory cluster 2, in both FATs */
    uint8_t s[512]; memset(s, 0, sizeof s);
    put32(s, 0x0FFFFFF8u); put32(s + 4, 0x0FFFFFFFu); put32(s + 8, 0x0FFFFFFFu);
    uint64_t f = st.part_start + 32;
    return disk_write(f, 1, s) && disk_write(f + st.fatsz, 1, s);
}

/* ---- tree helpers (path based, work on the currently mounted volume) ---- */
static bool mount(int dev) { return disk_select(dev) && fs_init(); }

static bool resolve_dir(const char *path, uint32_t *dir) {                  /* "/A/B/file" -> cluster of "/A/B" */
    uint32_t d = fs_root();
    const char *p = path;
    while (*p == '/') p++;
    for (;;) {
        const char *e = p; while (*e && *e != '/') e++;
        if (!*e) break;                                                       /* last component */
        char nm[64]; size_t n = (size_t)(e - p); if (n >= sizeof nm) return false;
        memcpy(nm, p, n); nm[n] = 0;
        fs_dirent_t de; if (!fs_find(d, nm, &de) || !de.is_dir) return false;
        d = de.cluster ? de.cluster : fs_root();
        p = e + 1;
    }
    *dir = d;
    return true;
}
static const char *leaf(const char *path) { const char *l = path; for (const char *p = path; *p; p++) if (*p == '/') l = p + 1; return l; }

static bool skip_name(const char *n) {
    return !kstrcmp(n, ".") || !kstrcmp(n, "..") || !kstrcmp(n, "LOCK.CFG") || !kstrcmp(n, "BOOTLOG.TXT") || !kstrcmp(n, "SYSTEM.CFG");
}

static void walk(uint32_t dir, const char *prefix, int depth) {
    if (depth > 6 || st.nitems >= MAX_ITEMS) return;
    fs_dirent_t *ents = kmalloc(sizeof(fs_dirent_t) * 256);
    if (!ents) return;
    int n = fs_list(dir, ents, 256);
    for (int i = 0; i < n && st.nitems < MAX_ITEMS; i++) {
        if (skip_name(ents[i].name)) continue;
        item_t *it = &st.items[st.nitems];
        ksnprintf(it->path, sizeof it->path, "%s/%s", prefix, ents[i].name);
        it->dir = ents[i].is_dir; it->size = ents[i].size;
        st.nitems++;
        if (ents[i].is_dir) {
            char sub[PATH_MAX_]; kstrcpy_n(sub, it->path, sizeof sub);
            walk(ents[i].cluster, sub, depth + 1);
        }
    }
    kfree(ents);
}

/* ---- public control ---- */
bool inst_begin(int target, const inst_opts_t *o) {
    if (inst_running()) return false;
    memset(&st, 0, sizeof st);
    st.seed = 0x9E3779B97F4A7C15ULL ^ ticks;
    { uint64_t t; __asm__ volatile ("rdtsc; shl $32, %%rdx; or %%rdx, %%rax" : "=a"(t) : : "rdx"); st.seed ^= t; }
    if (o) st.opt = *o;
    disk_scan();
    st.boot = disk_boot_index(); st.target = target;
    if (st.boot < 0) return fail("cannot tell which disk Friday OS runs from");
    if (target < 0 || target >= disk_count()) return fail("no such disk");
    if (target == st.boot) return fail("that is the disk Friday OS is running from");
    st.total = disk_sectors(target);
    if (st.total < MIN_SECTORS) return fail("target disk too small (need 200 MB)");
    st.part_start = PART_START;
    uint64_t room = st.total - 34 - PART_START;
    st.part_secs = room > MAX_PART ? MAX_PART : room;
    geometry();
    if (st.nclusters < 65525) return fail("target disk too small for FAT32");
    st.items = kzalloc(sizeof(item_t) * MAX_ITEMS); st.zero = kzalloc(ZERO_CHUNK * 512);
    if (!st.items || !st.zero) return fail("out of memory");
    sysprot_unlock(1);
    st.phase = PH_FORMAT; set_msg("Writing partition table");
    return true;
}

void inst_abort(void) { if (inst_running()) fail("cancelled"); }

static void cleanup(void) { kfree(st.items); st.items = NULL; kfree(st.zero); st.zero = NULL; sysprot_unlock(-1); }

static bool step_format(void) {
    if (st.zero_pos == 0) {                                                   /* first call: tables + boot sectors */
        disk_select(st.target);
        if (!write_gpt()) return fail("cannot write the partition table");
        if (!write_boot_sectors()) return fail("cannot write the boot sector");
        uint64_t f = st.part_start + 32;
        st.zero_pos = f; st.zero_end = f + 2ull * st.fatsz + st.spc;           /* both FATs + root cluster */
        set_msg("Formatting");
        return true;
    }
    disk_select(st.target);
    uint64_t n = st.zero_end - st.zero_pos; if (n > ZERO_CHUNK) n = ZERO_CHUNK;
    if (n) {
        if (!disk_write(st.zero_pos, (uint32_t)n, st.zero)) return fail("write error while formatting");
        st.zero_pos += n;
        st.pct = (int)(5 * (st.zero_pos - (st.part_start + 32)) / (st.zero_end - st.part_start - 32));
        return true;
    }
    if (!write_fat_heads()) return fail("cannot write the FAT");
    if (!mount(st.target)) return fail("new volume does not mount");
    if (!mount(st.boot)) return fail("lost the source disk");
    st.phase = PH_SCAN; set_msg("Reading file list");
    return true;
}

static bool step_copy(void) {
    if (st.cur >= st.nitems) { st.phase = PH_CONFIG; set_msg("Writing settings"); return true; }
    item_t *it = &st.items[st.cur];
    st.pct = 5 + 90 * st.cur / (st.nitems ? st.nitems : 1);
    char m[96]; ksnprintf(m, sizeof m, "Copying %s", it->path); set_msg(m);
    uint8_t *data = NULL; uint32_t size = 0;
    if (!it->dir) {
        uint32_t d; fs_dirent_t e;
        if (!mount(st.boot) || !resolve_dir(it->path, &d) || !fs_find(d, leaf(it->path), &e)) return fail("source file vanished");
        size = e.size;
        if (size > 48u * 1024 * 1024) return fail("file too large");
        data = kmalloc(size ? size : 1);
        if (!data) return fail("out of memory while copying");
        if (size && fs_read_file(e.cluster, size, data, size) != (int)size) { kfree(data); return fail("read error on source"); }
    }
    if (!mount(st.target)) { kfree(data); return fail("target volume lost"); }
    uint32_t d;
    if (!resolve_dir(it->path, &d)) { kfree(data); return fail("target folder missing"); }
    bool ok = it->dir ? fs_mkdir(d, leaf(it->path)) : fs_write_file(d, leaf(it->path), data, size);
    kfree(data);
    if (!ok) { char e[96]; ksnprintf(e, sizeof e, "write failed: %s", it->path); return fail(e); }
    st.cur++;
    return true;
}

static bool write_config(void) {
    if (!mount(st.target)) return fail("target volume lost");
    char cfg[256];
    int n = ksnprintf(cfg, sizeof cfg, "user=%s\nwallpaper=%d\naccent=%d\ntz=%d\nkbd=%d\ndarkmode=%d\nsetup=1\n", st.opt.user, st.opt.wallpaper, st.opt.accent, st.opt.tz_min, st.opt.kbd, st.opt.dark);
    if (!fs_write_file(fs_root(), "SYSTEM.CFG", cfg, (uint32_t)n)) return fail("cannot write SYSTEM.CFG");
    if (st.opt.password[0]) lock_write_config(st.opt.password);
    mount(st.boot);
    return true;
}

bool inst_step(void) {
    switch (st.phase) {
    case PH_FORMAT: step_format(); break;
    case PH_SCAN:
        mount(st.boot); walk(fs_root(), "", 0); st.cur = 0;
        if (st.nitems >= MAX_ITEMS) { fail("too many files for the installer"); break; }
        st.phase = PH_COPY; break;
    case PH_COPY: step_copy(); break;
    case PH_CONFIG: if (write_config()) { st.phase = PH_DONE; st.pct = 100; set_msg("Done. Remove the install media and restart from the new disk."); } break;
    default: break;
    }
    if (st.phase == PH_DONE || st.phase == PH_FAIL) { mount(st.boot); cleanup(); }
    return inst_running();
}
