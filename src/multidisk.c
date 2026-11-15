#include "kernel.h"

/* Read-only access to a second disk (USB stick, another SATA/NVMe disk) while the system keeps running from its own disk.
 * The FAT32 driver has ONE global volume and no locking, so a real second mount is not possible without a per-volume handle.
 * Instead each call switches the volume to the other disk, does its reading, and switches back (volume state is saved and restored).
 * It is refused while any Linux program runs (it could use the filesystem in the middle of a switch). Nothing is ever written to the other disk. */

static const char *err = "";
const char *md_error(void) { return err; }

typedef bool (*md_fn)(void *);

static bool user_threads_running(void) {
    thread_info_t ti[64];
    int n = sched_snapshot(ti, 64);
    for (int i = 0; i < n; i++) if (ti[i].user) return true;
    return false;
}

static bool visit(int dev, md_fn fn, void *ctx) {                       /* run fn with disk `dev` mounted, then restore the system disk */
    int boot = disk_boot_index();
    if (dev >= disk_count()) disk_scan();                                 /* devices the boot did not look at yet */
    if (dev < 0 || dev >= disk_count()) { err = "no such disk (see: disks)"; return false; }
    if (dev == boot || dev == disk_current()) return fn(ctx);           /* the running disk: nothing to switch */
    if (user_threads_running()) { err = "a program is running; close it first (the filesystem is shared)"; return false; }
    int back = disk_current();
    uint8_t st[128];
    if (fs_state_size() > sizeof st) { err = "internal: state too large"; return false; }
    fs_state_get(st);
    bool ok = false;
    if (!disk_select(dev) || !fs_init()) err = "no FAT32 volume on that disk";
    else ok = fn(ctx);
    if (back >= 0) disk_select(back);
    fs_state_put(st);
    return ok;
}

static bool walk(const char *path, fs_dirent_t *out) {                  /* "/A/B/FILE" -> entry; "/" gives the root as a directory */
    memset(out, 0, sizeof *out);
    out->is_dir = true; out->cluster = fs_root();
    const char *p = path;
    for (;;) {
        while (*p == '/') p++;
        if (!*p) return true;
        char nm[64]; int k = 0;
        while (*p && *p != '/' && k < 63) nm[k++] = *p++;
        nm[k] = 0;
        if (*p && *p != '/') { err = "name too long"; return false; }
        if (!out->is_dir) { err = "not a folder"; return false; }
        fs_dirent_t e;
        if (!fs_find(out->cluster, nm, &e)) { err = "not found"; return false; }
        *out = e;
    }
}

typedef struct { const char *path; char *out; int max; int n; void **buf; uint32_t lim; } md_ctx_t;

static bool do_list(void *c) {
    md_ctx_t *x = c;
    fs_dirent_t d;
    if (!walk(x->path, &d)) return false;
    if (!d.is_dir) { err = "not a folder"; return false; }
    fs_dirent_t *ent = kmalloc(sizeof *ent * 128);
    if (!ent) { err = "out of memory"; return false; }
    int n = fs_list(d.cluster, ent, 128), o = 0;
    x->out[0] = 0;
    for (int i = 0; i < n; i++) {
        char ln[96];
        if (ent[i].is_dir) ksnprintf(ln, sizeof ln, "  %s/\n", ent[i].name);
        else ksnprintf(ln, sizeof ln, "  %s  %u\n", ent[i].name, ent[i].size);
        int l = kstrlen(ln);
        if (o + l >= x->max) break;
        memcpy(x->out + o, ln, l + 1); o += l;
    }
    x->n = o; kfree(ent);
    return true;
}

static bool do_read(void *c) {
    md_ctx_t *x = c;
    fs_dirent_t d;
    if (!walk(x->path, &d)) return false;
    if (d.is_dir) { err = "that is a folder"; return false; }
    if (d.size > x->lim) { err = "file too big"; return false; }
    void *b = kmalloc(d.size ? d.size : 1);
    if (!b) { err = "out of memory"; return false; }
    int r = fs_read_file(d.cluster, d.size, b, d.size);
    if (r < 0 || (uint32_t)r != d.size) { kfree(b); err = "read error"; return false; }
    *x->buf = b; x->n = r;
    return true;
}

int md_list(int dev, const char *path, char *out, int max) {
    md_ctx_t x = { path, out, max, 0, NULL, 0 };
    err = "";
    return visit(dev, do_list, &x) ? x.n : -1;
}

int md_read(int dev, const char *path, void **buf, uint32_t max) {
    md_ctx_t x = { path, NULL, 0, 0, buf, max };
    err = "";
    return visit(dev, do_read, &x) ? x.n : -1;
}
