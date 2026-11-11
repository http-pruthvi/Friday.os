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

bool disk_select(int i) {
    if (i < 0 || i >= ndev) return false;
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

bool disk_read(uint64_t lba, uint32_t count, void *buf) {
    return backend == B_AHCI ? ahci_read(lba, count, buf) : backend == B_NVME ? nvme_read(lba, count, buf) : backend == B_USB ? usb_read(lba, count, buf) : false;
}
bool disk_write(uint64_t lba, uint32_t count, const void *buf) {
    return backend == B_AHCI ? ahci_write(lba, count, buf) : backend == B_NVME ? nvme_write(lba, count, buf) : backend == B_USB ? usb_write(lba, count, buf) : false;
}
