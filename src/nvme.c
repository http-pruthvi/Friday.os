#include "kernel.h"

/* NVMe SSD driver: admin queue + one I/O queue, polled (no interrupts), namespace 1, 512-byte sectors only.
 * Reads/writes go through a 64 KB bounce buffer (PRP list for transfers over two pages). */

#define QD 64
#define DMA_SECTORS 128

typedef struct { uint32_t cdw0, nsid, r0, r1; uint64_t mptr, prp1, prp2; uint32_t cdw10, cdw11, cdw12, cdw13, cdw14, cdw15; } sqe_t;
typedef struct { uint32_t dw0, dw1, dw2, dw3; } cqe_t;

static volatile uint8_t *regs;
static uint32_t dstrd;
static sqe_t *asq, *isq; static cqe_t *acq, *icq;
static int a_tail, a_head, a_phase = 1, i_tail, i_head, i_phase = 1;
static uint8_t *dma; static uint64_t *prpl;
static bool ready;
static uint16_t cid;
static uint64_t hhdm_, nsectors;
static bool tried;

static uint64_t phys_of(const void *v) { return (uint64_t)v - hhdm_; }
static uint32_t rd32(uint32_t o) { return *(volatile uint32_t *)(regs + o); }
static void wr32(uint32_t o, uint32_t v) { *(volatile uint32_t *)(regs + o) = v; }
static uint64_t rd64(uint32_t o) { return (uint64_t)rd32(o) | ((uint64_t)rd32(o + 4) << 32); }
static void wr64(uint32_t o, uint64_t v) { wr32(o, (uint32_t)v); wr32(o + 4, (uint32_t)(v >> 32)); }
static void slog(const char *s) { serial_puts("nvme: "); serial_puts(s); serial_puts("\n"); }

static bool wait_rdy(bool want, uint32_t ms) {
    for (uint32_t i = 0; i < ms * 2000; i++) {
        if (((rd32(0x1C) & 1) != 0) == want) return true;
        for (int k = 0; k < 500; k++) __asm__ volatile ("pause");
    }
    return false;
}

/* submit one command on the admin (q == 0) or I/O queue and wait for its completion; returns the status field (0 = ok) or -1 on timeout */
static int submit(int q, const sqe_t *cmd) {
    sqe_t *sq = q ? isq : asq; cqe_t *cq = q ? icq : acq;
    int *tail = q ? &i_tail : &a_tail, *head = q ? &i_head : &a_head, *phase = q ? &i_phase : &a_phase;
    sqe_t *e = &sq[*tail];
    *e = *cmd;
    e->cdw0 = (cmd->cdw0 & 0xFFFF) | ((uint32_t)(++cid) << 16);
    *tail = (*tail + 1) % QD;
    __asm__ volatile ("mfence" ::: "memory");
    wr32(0x1000 + (uint32_t)(2 * q) * (4u << dstrd), (uint32_t)*tail);
    for (long spins = 0; spins < 60000000L; spins++) {
        volatile cqe_t *c = &cq[*head];
        if (((c->dw3 >> 16) & 1) == (uint32_t)*phase) {
            int st = (int)(c->dw3 >> 17);
            *head = (*head + 1) % QD; if (!*head) *phase ^= 1;
            wr32(0x1000 + (uint32_t)(2 * q + 1) * (4u << dstrd), (uint32_t)*head);
            return st;
        }
        __asm__ volatile ("pause");
    }
    return -1;
}

bool nvme_init(void) {
    if (tried) return ready;
    tried = true;
    uint8_t b, d, f;
    if (!pci_find_class(0x01, 0x08, 0x02, &b, &d, &f)) { slog("no controller"); return false; }
    hhdm_ = mem_hhdm();
    uint32_t cmdreg = pci_read32(b, d, f, 0x04);
    pci_write32(b, d, f, 0x04, (cmdreg & 0xFFFF) | 0x6);
    uint32_t bar0 = pci_read32(b, d, f, 0x10), bar1 = pci_read32(b, d, f, 0x14);
    uint64_t phys = bar0 & ~0xFULL;
    if ((bar0 & 6) == 4) phys |= (uint64_t)bar1 << 32;
    if (!phys) { slog("no BAR0"); return false; }
    regs = vmm_map_mmio(phys, 0x4000);
    if (!regs) return false;
    uint64_t cap = rd64(0x00);
    dstrd = (uint32_t)((cap >> 32) & 15);
    uint32_t to = (uint32_t)((cap >> 24) & 255) * 500; if (to < 500) to = 500; if (to > 20000) to = 20000;
    if (!((cap >> 37) & 1)) { slog("controller has no NVM command set"); return false; }
    if (((cap >> 48) & 15) != 0) { slog("needs bigger than 4 KB pages"); return false; }
    wr32(0x14, rd32(0x14) & ~1u);                                           /* disable, wait */
    if (!wait_rdy(false, to)) { slog("reset timeout"); return false; }
    uint8_t *mem = pmm_alloc_contig(2 + 2 + 1 + 16 + 1 + 1);
    if (!mem) { slog("no memory"); return false; }
    memset(mem, 0, 4096 * 23);
    asq = (sqe_t *)mem; acq = (cqe_t *)(mem + 4096); isq = (sqe_t *)(mem + 8192); icq = (cqe_t *)(mem + 12288);
    uint8_t *idbuf = mem + 16384; dma = mem + 20480;
    /* layout: [asq][acq][isq][icq][identify][dma 16 pages][prp list] */
    prpl = (uint64_t *)(mem + 4096 * 21);
    wr32(0x24, ((QD - 1) << 16) | (QD - 1));                                /* AQA */
    wr64(0x28, phys_of(asq)); wr64(0x30, phys_of(acq));
    wr32(0x14, 1u | (6u << 16) | (4u << 20));                               /* enable: 64-byte SQE, 16-byte CQE, 4 KB pages, NVM command set */
    if (!wait_rdy(true, to)) { slog("enable timeout"); return false; }
    sqe_t c;
    memset(&c, 0, sizeof c);                                                /* I/O completion queue 1 */
    c.cdw0 = 0x05; c.prp1 = phys_of(icq); c.cdw10 = 1u | ((QD - 1) << 16); c.cdw11 = 1;
    if (submit(0, &c) != 0) { slog("create CQ failed"); return false; }
    memset(&c, 0, sizeof c);                                                /* I/O submission queue 1 */
    c.cdw0 = 0x01; c.prp1 = phys_of(isq); c.cdw10 = 1u | ((QD - 1) << 16); c.cdw11 = 1u | (1u << 16);
    if (submit(0, &c) != 0) { slog("create SQ failed"); return false; }
    memset(&c, 0, sizeof c);                                                /* identify namespace 1 */
    c.cdw0 = 0x06; c.nsid = 1; c.prp1 = phys_of(idbuf); c.cdw10 = 0;
    if (submit(0, &c) != 0) { slog("identify namespace failed"); return false; }
    uint64_t nsze = *(uint64_t *)idbuf;
    int fmt = idbuf[26] & 15;
    int lbads = (int)((*(uint32_t *)(idbuf + 128 + 4 * fmt) >> 16) & 255);
    if (lbads != 9) { char m[48]; ksnprintf(m, sizeof m, "sector size 2^%d not supported (need 512)", lbads); slog(m); return false; }
    ready = true; nsectors = nsze;
    char m[64]; ksnprintf(m, sizeof m, "disk ready: %u MB", (unsigned)(nsze >> 11)); slog(m);
    return true;
}

static bool xfer(uint64_t lba, uint32_t n, bool write) {                    /* n <= DMA_SECTORS, data in/out of dma[] */
    sqe_t c; memset(&c, 0, sizeof c);
    uint32_t pages = (n * 512 + 4095) / 4096;
    c.cdw0 = write ? 0x01 : 0x02; c.nsid = 1;
    c.prp1 = phys_of(dma);
    if (pages == 2) c.prp2 = phys_of(dma) + 4096;
    else if (pages > 2) {
        for (uint32_t i = 1; i < pages; i++) prpl[i - 1] = phys_of(dma) + (uint64_t)i * 4096;
        c.prp2 = phys_of(prpl);
    }
    c.cdw10 = (uint32_t)lba; c.cdw11 = (uint32_t)(lba >> 32); c.cdw12 = n - 1;
    return submit(1, &c) == 0;
}

bool nvme_read(uint64_t lba, uint32_t count, void *buf) {
    if (!ready) return false;
    uint64_t fl = irq_save(); bool ok = true; uint8_t *out = buf;
    while (count && ok) {
        uint32_t n = count > DMA_SECTORS ? DMA_SECTORS : count;
        ok = xfer(lba, n, false);
        if (ok) memcpy(out, dma, (size_t)n * 512);
        lba += n; out += (size_t)n * 512; count -= n;
    }
    irq_restore(fl);
    return ok;
}
bool nvme_write(uint64_t lba, uint32_t count, const void *buf) {
    if (!ready) return false;
    uint64_t fl = irq_save(); bool ok = true; const uint8_t *in = buf;
    while (count && ok) {
        uint32_t n = count > DMA_SECTORS ? DMA_SECTORS : count;
        memcpy(dma, in, (size_t)n * 512);
        ok = xfer(lba, n, true);
        lba += n; in += (size_t)n * 512; count -= n;
    }
    irq_restore(fl);
    return ok;
}

uint64_t nvme_sectors(void) { return ready ? nsectors : 0; }
