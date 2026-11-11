#include "kernel.h"

/* Minimal AHCI (SATA) driver: one port, polled DMA, READ/WRITE DMA EXT. */

typedef volatile struct {
    uint32_t clb, clbu, fb, fbu, is, ie, cmd, rsv0, tfd, sig, ssts, sctl, serr, sact, ci, sntf, fbs;
    uint32_t rsv1[11], vendor[4];
} hba_port_t;

typedef volatile struct {
    uint32_t cap, ghc, is, pi, vs, ccc_ctl, ccc_pts, em_loc, em_ctl, cap2, bohc;
    uint8_t  rsv[0xA0 - 0x2C];
    uint8_t  vendor[0x100 - 0xA0];
    hba_port_t ports[32];
} hba_mem_t;

typedef struct {
    uint16_t flags;          /* bits 0-4: FIS length in dwords, bit 6: write */
    uint16_t prdtl;
    volatile uint32_t prdbc;
    uint32_t ctba, ctbau;
    uint32_t rsv[4];
} cmd_header_t;

typedef struct {
    uint8_t  cfis[64];
    uint8_t  acmd[16];
    uint8_t  rsv[48];
    struct { uint32_t dba, dbau, rsv, dbc; } prdt[1];
} cmd_table_t;

#define DMA_SECTORS 128
#define DMA_BYTES   (DMA_SECTORS * 512)

#define MAXP 4
static hba_port_t   *port;
static cmd_header_t *cl;
static cmd_table_t  *ct;
static uint8_t      *dma;
static bool          ready, tried;
static struct { hba_port_t *p; cmd_header_t *cl; uint64_t sectors; } pt[MAXP];
static int           npt, selp;
static bool ident(uint64_t *sectors);

static uint64_t phys(void *v) { return (uint64_t)v - mem_hhdm(); }

static bool wait_clear(volatile uint32_t *reg, uint32_t mask, int spins) {
    while (spins--) if (!(*reg & mask)) return true;
    return false;
}

static bool port_stop(hba_port_t *p) {
    p->cmd &= ~1u;                                   /* ST */
    p->cmd &= ~(1u << 4);                            /* FRE */
    return wait_clear(&p->cmd, (1u << 15) | (1u << 14), 1000000);
}

bool ahci_init(void) {
    if (tried) return ready;
    tried = true;
    uint8_t b, d, f;
    if (!pci_find_class(0x01, 0x06, 0x01, &b, &d, &f)) { serial_puts("ahci: no controller\n"); return false; }

    uint32_t cmdreg = pci_read32(b, d, f, 0x04);
    pci_write32(b, d, f, 0x04, (cmdreg & 0xFFFF) | 0x6);          /* memory space + bus master */
    uint64_t abar = pci_read32(b, d, f, 0x24) & ~0xFULL;
    if (!abar) { serial_puts("ahci: no BAR5\n"); return false; }

    hba_mem_t *hba = vmm_map_mmio(abar, 0x2000);
    if (!hba) { serial_puts("ahci: mmio map failed\n"); return false; }
    hba->ghc |= (1u << 31);                                       /* AHCI enable */

    uint8_t *mem = pmm_alloc_contig(1 + MAXP * 2 + DMA_BYTES / 4096 + 1);
    if (!mem) return false;
    memset(mem, 0, 4096 * (1 + MAXP * 2));
    ct  = (cmd_table_t *)mem;                    /* one command table shared by all ports (commands are issued one at a time) */
    dma = mem + 4096 * (1 + MAXP * 2);
    uint32_t pi = hba->pi;
    for (int i = 0; i < 32 && npt < MAXP; i++) {
        if (!(pi & (1u << i))) continue;
        hba_port_t *p = &hba->ports[i];
        if ((p->ssts & 0xF) != 3 || ((p->ssts >> 8) & 0xF) != 1) continue;   /* no device / not active */
        if (p->sig != 0x00000101) continue;                                   /* SATA disk only */
        if (!port_stop(p)) { serial_puts("ahci: port stop timeout\n"); continue; }
        cmd_header_t *c = (cmd_header_t *)(mem + 4096 * (1 + npt * 2)); uint8_t *fis = mem + 4096 * (2 + npt * 2);
        p->clb = (uint32_t)phys(c);  p->clbu = (uint32_t)(phys(c) >> 32);
        p->fb  = (uint32_t)phys(fis); p->fbu = (uint32_t)(phys(fis) >> 32);
        p->serr = ~0u; p->is = ~0u;
        wait_clear(&p->cmd, 1u << 15, 1000000);
        p->cmd |= (1u << 4);                     /* FRE */
        p->cmd |= 1u;                            /* ST  */
        pt[npt].p = p; pt[npt].cl = c; npt++;
    }
    if (!npt) { serial_puts("ahci: no SATA disk\n"); return false; }
    ready = true;
    ahci_select(0);
    for (int i = 0; i < npt; i++) { ahci_select(i); ident(&pt[i].sectors); }
    ahci_select(0);
    ready = true;
    serial_puts("ahci: disk ready\n");
    return true;
}

static bool rw_cmd(uint64_t lba, uint32_t count, bool write, uint8_t ata) {
    if (!ready || count == 0 || count > DMA_SECTORS) return false;
    port->is = ~0u;

    cl[0].flags = 5 | (write ? (1 << 6) : 0);
    cl[0].prdtl = 1;
    cl[0].prdbc = 0;
    cl[0].ctba  = (uint32_t)phys(ct);
    cl[0].ctbau = (uint32_t)(phys(ct) >> 32);

    memset(ct, 0, sizeof *ct);
    ct->prdt[0].dba  = (uint32_t)phys(dma);
    ct->prdt[0].dbau = (uint32_t)(phys(dma) >> 32);
    ct->prdt[0].dbc  = count * 512 - 1;

    uint8_t *c = ct->cfis;
    c[0] = 0x27; c[1] = 0x80;
    c[2] = ata;
    c[4] = lba & 0xFF; c[5] = (lba >> 8) & 0xFF; c[6] = (lba >> 16) & 0xFF;
    c[7] = 0x40;                                 /* LBA mode */
    c[8] = (lba >> 24) & 0xFF; c[9] = (lba >> 32) & 0xFF; c[10] = (lba >> 40) & 0xFF;
    c[12] = count & 0xFF; c[13] = (count >> 8) & 0xFF;

    if (!wait_clear(&port->tfd, 0x88, 1000000)) return false;     /* BSY | DRQ */
    __asm__ volatile ("mfence" : : : "memory");
    port->ci = 1;

    for (int spins = 0; spins < 20000000; spins++) {
        if (!(port->ci & 1)) return !(port->is & (1u << 30));      /* task file error */
        if (port->is & (1u << 30)) return false;
    }
    return false;
}

static bool rw(uint64_t lba, uint32_t count, bool write) { return rw_cmd(lba, count, write, write ? 0x35 : 0x25); }   /* WRITE/READ DMA EXT */
static bool ident(uint64_t *sectors) {                  /* IDENTIFY DEVICE -> LBA48 sector count */
    *sectors = 0;
    uint64_t fl = irq_save();
    bool ok = rw_cmd(0, 1, false, 0xEC);
    if (ok) { const uint16_t *w = (const uint16_t *)dma; *sectors = (uint64_t)w[100] | ((uint64_t)w[101] << 16) | ((uint64_t)w[102] << 32) | ((uint64_t)w[103] << 48); }
    irq_restore(fl);
    return ok;
}
int ahci_count(void) { return ready ? npt : 0; }
uint64_t ahci_sectors(int i) { return i >= 0 && i < npt ? pt[i].sectors : 0; }
void ahci_select(int i) { if (i >= 0 && i < npt) { selp = i; port = pt[i].p; cl = pt[i].cl; } }

bool ahci_read(uint64_t lba, uint32_t count, void *buf) {
    uint64_t fl = irq_save();
    bool ok = true;
    uint8_t *out = buf;
    while (count && ok) {
        uint32_t n = count > DMA_SECTORS ? DMA_SECTORS : count;
        ok = rw(lba, n, false);
        if (ok) memcpy(out, dma, (size_t)n * 512);
        lba += n; out += (size_t)n * 512; count -= n;
    }
    irq_restore(fl);
    return ok;
}

bool ahci_write(uint64_t lba, uint32_t count, const void *buf) {
    uint64_t fl = irq_save();
    bool ok = true;
    const uint8_t *in = buf;
    while (count && ok) {
        uint32_t n = count > DMA_SECTORS ? DMA_SECTORS : count;
        memcpy(dma, in, (size_t)n * 512);
        ok = rw(lba, n, true);
        lba += n; in += (size_t)n * 512; count -= n;
    }
    irq_restore(fl);
    return ok;
}
