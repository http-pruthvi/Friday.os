#include "kernel.h"

#define PTE_PS    0x80ULL
#define ADDR_MASK 0x000FFFFFFFFFF000ULL

static uint64_t kernel_cr3;

static inline uint64_t *p2v(uint64_t phys) { return (uint64_t *)(mem_hhdm() + phys); }
static inline uint64_t  v2p(void *v)       { return (uint64_t)v - mem_hhdm(); }

#define MMIO_BASE 0xFFFFFF0000000000ULL          /* PML4 slot 510: free in the boot tables */
static uint64_t mmio_next = MMIO_BASE;

void vmm_init(void) {
    __asm__ volatile ("mov %%cr3, %0" : "=r"(kernel_cr3));
    kernel_cr3 &= ADDR_MASK;
    /* Create the MMIO subtree now so every address space created later shares it. */
    uint64_t *t = p2v(kernel_cr3);
    if (!(t[510] & PTE_P)) {
        void *p = pmm_alloc_contig(1);
        if (p) { memset(p, 0, 4096); t[510] = v2p(p) | PTE_P | PTE_W; }
    }
}

uint64_t vmm_kernel_cr3(void) { return kernel_cr3; }

static uint64_t alloc_table(void) {
    void *p = pmm_alloc_contig(1);
    if (!p) return 0;
    memset(p, 0, 4096);
    return v2p(p);
}

/* New address space: empty user half, kernel half (entries 256..511) shared with the boot tables. */
uint64_t vmm_new_space(void) {
    uint64_t pml4 = alloc_table();
    if (!pml4) return 0;
    uint64_t *src = p2v(kernel_cr3), *dst = p2v(pml4);
    for (int i = 256; i < 512; i++) dst[i] = src[i];
    return pml4;
}

bool vmm_map(uint64_t pml4, uint64_t va, uint64_t pa, uint64_t flags) {
    uint64_t idx[4] = { (va >> 39) & 511, (va >> 30) & 511, (va >> 21) & 511, (va >> 12) & 511 };
    uint64_t *t = p2v(pml4);
    for (int l = 0; l < 3; l++) {
        uint64_t e = t[idx[l]];
        if (!(e & PTE_P)) {
            uint64_t n = alloc_table();
            if (!n) return false;
            e = n | PTE_P | PTE_W | PTE_U;
            t[idx[l]] = e;
        } else if (e & PTE_PS) {
            return false;
        }
        t = p2v(e & ADDR_MASK);
    }
    t[idx[3]] = (pa & ADDR_MASK) | flags | PTE_P;
    return true;
}

/* Returns the PTE for a 4 KiB user page, or 0 if the page is not mapped there. */
static uint64_t user_pte(uint64_t pml4, uint64_t va) {
    if (va >= USER_TOP) return 0;
    uint64_t idx[4] = { (va >> 39) & 511, (va >> 30) & 511, (va >> 21) & 511, (va >> 12) & 511 };
    uint64_t *t = p2v(pml4);
    for (int l = 0; l < 3; l++) {
        uint64_t e = t[idx[l]];
        if (!(e & PTE_P) || (e & PTE_PS)) return 0;
        t = p2v(e & ADDR_MASK);
    }
    return t[idx[3]];
}

uint64_t vmm_translate(uint64_t pml4, uint64_t va) {
    uint64_t e = user_pte(pml4, va);
    if (!(e & PTE_P)) return 0;
    return (e & ADDR_MASK) | (va & 0xFFF);
}

bool vmm_user_ok(uint64_t pml4, uint64_t va, uint64_t len) {
    if (va >= USER_TOP || len > USER_TOP || va + len > USER_TOP) return false;
    if (len == 0) return true;
    for (uint64_t a = va & ~0xFFFULL; a < va + len; a += 4096) {
        uint64_t e = user_pte(pml4, a);
        if ((e & (PTE_P | PTE_U)) != (PTE_P | PTE_U)) return false;
    }
    return true;
}

/* Remove one 4 KiB user page and give its frame back; false if nothing was mapped there. */
bool vmm_unmap(uint64_t pml4, uint64_t va) {
    if (va >= USER_TOP) return false;
    uint64_t idx[4] = { (va >> 39) & 511, (va >> 30) & 511, (va >> 21) & 511, (va >> 12) & 511 };
    uint64_t *t = p2v(pml4);
    for (int l = 0; l < 3; l++) {
        uint64_t e = t[idx[l]];
        if (!(e & PTE_P) || (e & PTE_PS)) return false;
        t = p2v(e & ADDR_MASK);
    }
    uint64_t e = t[idx[3]];
    if (!(e & PTE_P)) return false;
    t[idx[3]] = 0;
    __asm__ volatile ("invlpg (%0)" :: "r"(va) : "memory");
    pmm_free(p2v(e & ADDR_MASK), 1);
    return true;
}

static void free_level(uint64_t tbl_phys, int level) {
    uint64_t *t = p2v(tbl_phys);
    for (int i = 0; i < 512; i++) {
        uint64_t e = t[i];
        if (!(e & PTE_P)) continue;
        if (level == 1) pmm_free(p2v(e & ADDR_MASK), 1);          /* leaf page */
        else            free_level(e & ADDR_MASK, level - 1);
    }
    pmm_free(t, 1);                                                  /* the table itself */
}

void vmm_destroy_space(uint64_t pml4) {
    uint64_t *t = p2v(pml4);
    for (int i = 0; i < 256; i++)                                    /* user half only */
        if (t[i] & PTE_P) free_level(t[i] & ADDR_MASK, 3);
    pmm_free(t, 1);
}

/* Map device registers (uncached) into the kernel's MMIO window. */
void *vmm_map_mmio(uint64_t phys, size_t len) {
    uint64_t off = phys & 0xFFF, base = phys & ~0xFFFULL;
    size_t pages = (off + len + 4095) / 4096;
    uint64_t va = mmio_next;
    for (size_t i = 0; i < pages; i++)
        if (!vmm_map(kernel_cr3, va + i * 4096, base + i * 4096, PTE_W | 0x18))   /* PWT|PCD */
            return NULL;
    mmio_next += pages * 4096;
    return (void *)(va + off);
}

/* fork: deep-copy the user half (every present 4 KiB page gets its own copy). Returns 0 on failure. */
static bool clone_level(uint64_t src_tbl, uint64_t dst_tbl, int level) {
    uint64_t *s = p2v(src_tbl), *d = p2v(dst_tbl);
    for (int i = 0; i < 512; i++) {
        uint64_t e = s[i];
        if (!(e & PTE_P)) continue;
        void *pg = pmm_alloc_contig(1);
        if (!pg) return false;
        if (level == 1) {
            memcpy(pg, p2v(e & ADDR_MASK), 4096);
            d[i] = v2p(pg) | (e & ~ADDR_MASK);
        } else {
            memset(pg, 0, 4096);
            d[i] = v2p(pg) | (e & ~ADDR_MASK);
            if (!clone_level(e & ADDR_MASK, v2p(pg), level - 1)) return false;
        }
    }
    return true;
}

uint64_t vmm_clone_space(uint64_t src) {
    uint64_t pml4 = vmm_new_space();
    if (!pml4) return 0;
    uint64_t *s = p2v(src), *d = p2v(pml4);
    for (int i = 0; i < 256; i++) {
        if (!(s[i] & PTE_P)) continue;
        void *pg = pmm_alloc_contig(1);
        bool ok = pg != NULL;
        if (ok) {
            memset(pg, 0, 4096);
            d[i] = v2p(pg) | (s[i] & ~ADDR_MASK);
            ok = clone_level(s[i] & ADDR_MASK, v2p(pg), 3);
        }
        if (!ok) { vmm_destroy_space(pml4); return 0; }
    }
    return pml4;
}
