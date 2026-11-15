#include "kernel.h"

/* Block device front end: the FAT32 code calls disk_read/disk_write; they go to the currently selected device.
 * Devices: SATA disks (AHCI, up to 4), NVMe namespace 1, USB mass-storage sticks. At boot the one holding the Friday FAT32 is selected;
 * the installer selects other devices with disk_select(). */
typedef enum { B_NONE, B_AHCI, B_NVME, B_USB } btype_t;
typedef struct { btype_t t; int idx; } dev_t_;
static dev_t_ devs[16];
static int ndev, cur = -1, boot_dev = -1;
static btype_t backend;

static int add_dev(btype_t t, int idx) { if (ndev >= 16) return -1; devs[ndev].t = t; devs[ndev].idx = idx; return ndev++; }
static int find_dev(btype_t t, int idx) { for (int i = 0; i < ndev; i++) if (devs[i].t == t && devs[i].idx == idx) return i; return -1; }

/* ---- block cache: 8192 sectors (4 MiB), direct mapped, write-through (the disk is always up to date, so a crash loses nothing).
   Only small requests (<= 16 sectors) are cached: big sequential reads (file loads) go straight to the device.
   `gen` counts writes: a read that overlapped a write does not fill the cache (it may hold old data). */
#define BC_N 8192
#define BC_MAXREQ 16
static uint8_t *bc_data; static uint64_t *bc_tag;            /* tag = lba + 1, 0 = empty */
static volatile uint32_t bc_gen;
static uint32_t bc_hits, bc_misses;
static void bc_init(void) {
    if (bc_data) return;
    bc_data = kmalloc((size_t)BC_N * 512); bc_tag = kzalloc(sizeof(uint64_t) * BC_N);
    if (!bc_data || !bc_tag) { bc_data = NULL; bc_tag = NULL; }
}
static void bc_flush(void) { if (bc_tag) { uint64_t f = irq_save(); memset(bc_tag, 0, sizeof(uint64_t) * BC_N); bc_gen++; irq_restore(f); } }
void disk_cache_stats(unsigned *hits, unsigned *misses) { *hits = bc_hits; *misses = bc_misses; }

bool disk_select(int i) {
    if (i < 0 || i >= ndev) return false;
    bc_flush();                                                  /* different device: cached sectors no longer apply */
    cur = i; backend = devs[i].t;
    if (backend == B_AHCI) ahci_select(devs[i].idx);
    else if (backend == B_USB) usb_storage_select(devs[i].idx);
    return true;
}

static bool try_dev(int i) { return disk_select(i) && fs_init(); }

bool storage_init(void) {
    if (ahci_init())
        for (int p = 0; p < ahci_count(); p++) { int d = find_dev(B_AHCI, p); if (d < 0) d = add_dev(B_AHCI, p); if (d >= 0 && try_dev(d)) { boot_dev = d; return true; } }
    if (nvme_init()) { int d = add_dev(B_NVME, 0); if (d >= 0 && try_dev(d)) { boot_dev = d; return true; } }
    if (xhci_init())                                                          /* booted from a USB stick (real PC): the files are on the stick */
        for (int i = 0; i < usb_storage_count(); i++) { int d = add_dev(B_USB, i); if (d >= 0 && try_dev(d)) { boot_dev = d; return true; } }
    backend = B_NONE; cur = -1;
    return false;
}

int disk_scan(void) {                                                         /* add devices that boot did not look at (e.g. NVMe when we booted from USB) */
    int keep = cur;
    if (ahci_init()) for (int p = 0; p < ahci_count(); p++) if (find_dev(B_AHCI, p) < 0) add_dev(B_AHCI, p);
    if (nvme_init() && find_dev(B_NVME, 0) < 0) add_dev(B_NVME, 0);
    if (xhci_init()) for (int i = 0; i < usb_storage_count(); i++) if (find_dev(B_USB, i) < 0) add_dev(B_USB, i);
    if (keep >= 0) disk_select(keep);
    return ndev;
}
int disk_count(void) { return ndev; }
int disk_boot_index(void) { return boot_dev; }
int disk_current(void) { return cur; }
const char *disk_name(int i) {
    static char n[4][16]; static int k;
    if (i < 0 || i >= ndev) return "?";
    char *o = n[k++ & 3];
    ksnprintf(o, 16, "%s %d", devs[i].t == B_AHCI ? "SATA" : devs[i].t == B_NVME ? "NVMe" : "USB", devs[i].idx);
    return o;
}
uint64_t disk_sectors(int i) {
    if (i < 0 || i >= ndev) return 0;
    return devs[i].t == B_AHCI ? ahci_sectors(devs[i].idx) : devs[i].t == B_NVME ? nvme_sectors() : usb_storage_sectors(devs[i].idx);
}

static bool raw_read(uint64_t lba, uint32_t count, void *buf) {
    return backend == B_AHCI ? ahci_read(lba, count, buf) : backend == B_NVME ? nvme_read(lba, count, buf) : backend == B_USB ? usb_read(lba, count, buf) : false;
}
static bool raw_write(uint64_t lba, uint32_t count, const void *buf) {
    return backend == B_AHCI ? ahci_write(lba, count, buf) : backend == B_NVME ? nvme_write(lba, count, buf) : backend == B_USB ? usb_write(lba, count, buf) : false;
}

bool disk_read(uint64_t lba, uint32_t count, void *buf) {
    if (!bc_data) bc_init();
    if (!bc_data || count == 0 || count > BC_MAXREQ) return raw_read(lba, count, buf);
    uint8_t *o = buf; bool all = true;
    uint64_t f = irq_save();
    for (uint32_t i = 0; i < count; i++) {
        uint32_t s = (uint32_t)((lba + i) % BC_N);
        if (bc_tag[s] == lba + i + 1) memcpy(o + (size_t)i * 512, bc_data + (size_t)s * 512, 512); else { all = false; break; }
    }
    uint32_t g = bc_gen;
    irq_restore(f);
    if (all) { bc_hits++; return true; }
    bc_misses++;
    if (!raw_read(lba, count, buf)) return false;
    f = irq_save();
    if (bc_gen == g)                                              /* nothing was written meanwhile */
        for (uint32_t i = 0; i < count; i++) {
            uint32_t s = (uint32_t)((lba + i) % BC_N);
            memcpy(bc_data + (size_t)s * 512, o + (size_t)i * 512, 512); bc_tag[s] = lba + i + 1;
        }
    irq_restore(f);
    return true;
}

bool disk_write(uint64_t lba, uint32_t count, const void *buf) {
    if (!bc_data) bc_init();
    if (bc_data) { uint64_t f = irq_save(); bc_gen++; irq_restore(f); }
    bool ok = raw_write(lba, count, buf);
    if (bc_data) {
        uint64_t f = irq_save();
        bc_gen++;
        if (!ok) { for (uint32_t i = 0; i < count && i < BC_N; i++) bc_tag[(lba + i) % BC_N] = 0; }
        else if (count <= BC_MAXREQ) { const uint8_t *in = buf; for (uint32_t i = 0; i < count; i++) { uint32_t s = (uint32_t)((lba + i) % BC_N); memcpy(bc_data + (size_t)s * 512, in + (size_t)i * 512, 512); bc_tag[s] = lba + i + 1; } }
        else for (uint32_t i = 0; i < count; i++) { uint32_t s = (uint32_t)((lba + i) % BC_N); if (bc_tag[s] == lba + i + 1) bc_tag[s] = 0; }
        irq_restore(f);
    }
    return ok;
}
