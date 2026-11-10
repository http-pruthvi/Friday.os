#include "kernel.h"

/* Block device front end: the FAT32 code calls disk_read/disk_write; they go to whichever controller holds the Friday OS disk. */
static enum { B_NONE, B_AHCI, B_NVME } backend;

bool storage_init(void) {
    if (ahci_init()) { backend = B_AHCI; if (fs_init()) return true; }        /* a SATA disk without our file system: try NVMe too */
    if (nvme_init()) { backend = B_NVME; if (fs_init()) return true; }
    backend = B_NONE;
    return false;
}
bool disk_read(uint64_t lba, uint32_t count, void *buf) {
    return backend == B_AHCI ? ahci_read(lba, count, buf) : backend == B_NVME ? nvme_read(lba, count, buf) : false;
}
bool disk_write(uint64_t lba, uint32_t count, const void *buf) {
    return backend == B_AHCI ? ahci_write(lba, count, buf) : backend == B_NVME ? nvme_write(lba, count, buf) : false;
}
