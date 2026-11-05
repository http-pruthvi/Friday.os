#include "kernel.h"

static uint32_t addr(uint8_t b, uint8_t d, uint8_t f, uint8_t off) {
    return 0x80000000u | ((uint32_t)b << 16) | ((uint32_t)d << 11) | ((uint32_t)f << 8) | (off & 0xFC);
}

uint32_t pci_read32(uint8_t b, uint8_t d, uint8_t f, uint8_t off) {
    outl(0xCF8, addr(b, d, f, off));
    return inl(0xCFC);
}

void pci_write32(uint8_t b, uint8_t d, uint8_t f, uint8_t off, uint32_t v) {
    outl(0xCF8, addr(b, d, f, off));
    outl(0xCFC, v);
}

bool pci_find_class(uint8_t cls, uint8_t sub, uint8_t prog, uint8_t *bus, uint8_t *dev, uint8_t *fn) {
    for (int b = 0; b < 32; b++)
        for (int d = 0; d < 32; d++) {
            if ((pci_read32((uint8_t)b, (uint8_t)d, 0, 0) & 0xFFFF) == 0xFFFF) continue;
            int nf = (pci_read32((uint8_t)b, (uint8_t)d, 0, 0x0C) >> 16) & 0x80 ? 8 : 1;
            for (int f = 0; f < nf; f++) {
                if ((pci_read32((uint8_t)b, (uint8_t)d, (uint8_t)f, 0) & 0xFFFF) == 0xFFFF) continue;
                uint32_t c = pci_read32((uint8_t)b, (uint8_t)d, (uint8_t)f, 0x08);
                if (((c >> 24) & 0xFF) == cls && ((c >> 16) & 0xFF) == sub && ((c >> 8) & 0xFF) == prog) {
                    *bus = (uint8_t)b; *dev = (uint8_t)d; *fn = (uint8_t)f;
                    return true;
                }
            }
        }
    return false;
}
