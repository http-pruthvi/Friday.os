#include "kernel.h"

/* System file protection: the files the OS needs to boot and run cannot be deleted, overwritten or replaced by accident,
 * whichever program tries (Files, editors, Terminal, Linux programs). The check sits in the FAT32 write calls.
 *   - whole folders: /EFI, /boot, /LIB, /PY and everything below them
 *   - in /: limine.conf, CA.PEM, APPS.TXT, PKGS.TXT and the folders EFI boot BIN LIB PY themselves
 *   - in /BIN: BUSYBOX, PYTHON3, LUA
 * New files in /BIN (fpkg installs) and everything else stay free. Kernel code that must change a protected file
 * (package registry, fpkg install/remove) brackets the call with sysprot_unlock(+1/-1). The user can switch the whole
 * thing off for developing: Terminal "sysprot off" (until reboot). */

#define MAXD 96
static uint32_t pdir[MAXD]; static int npdir;
static uint32_t bin_dir;
static bool built, enabled = true, last_denied;
static int unlocked;

static bool ieq(const char *a, const char *b) {
    for (;; a++, b++) {
        char x = *a, y = *b;
        if (x >= 'a' && x <= 'z') x = (char)(x - 32);
        if (y >= 'a' && y <= 'z') y = (char)(y - 32);
        if (x != y) return false;
        if (!x) return true;
    }
}
static bool in(const char *name, const char *const *l) { for (; *l; l++) if (ieq(name, *l)) return true; return false; }

static void walk(uint32_t dir, int depth) {
    if (npdir >= MAXD || depth > 6) return;
    pdir[npdir++] = dir;
    fs_dirent_t *l = kmalloc(sizeof *l * 64);
    if (!l) return;
    int c = fs_list(dir, l, 64);
    for (int i = 0; i < c; i++) if (l[i].is_dir && kstrcmp(l[i].name, ".") && kstrcmp(l[i].name, "..")) walk(l[i].cluster, depth + 1);
    kfree(l);
}
static void build(void) {
    built = true;
    static const char *const dirs[] = { "EFI", "boot", "LIB", "PY", NULL };
    fs_dirent_t e;
    for (int i = 0; dirs[i]; i++) if (fs_find(fs_root(), dirs[i], &e) && e.is_dir) walk(e.cluster, 0);
    if (fs_find(fs_root(), "BIN", &e) && e.is_dir) bin_dir = e.cluster;
}

bool sysprot_denies(uint32_t dir, const char *name) {
    if (!enabled || unlocked > 0 || !fs_ready()) return false;
    if (!built) build();
    bool deny = false;
    for (int i = 0; i < npdir && !deny; i++) if (pdir[i] == dir) deny = true;
    if (!deny && dir == fs_root()) {
        static const char *const root_prot[] = { "EFI", "boot", "BIN", "LIB", "PY", "limine.conf", "CA.PEM", "APPS.TXT", "PKGS.TXT", NULL };
        deny = in(name, root_prot);
    }
    if (!deny && bin_dir && dir == bin_dir) {
        static const char *const bin_prot[] = { "BUSYBOX", "PYTHON3", "LUA", NULL };
        deny = in(name, bin_prot);
    }
    if (deny) last_denied = true;
    return deny;
}
void sysprot_unlock(int delta) { unlocked += delta; if (unlocked < 0) unlocked = 0; }
bool sysprot_enabled(void) { return enabled; }
void sysprot_set(bool on) { enabled = on; }
bool sysprot_last_denied(void) { bool d = last_denied; last_denied = false; return d; }
