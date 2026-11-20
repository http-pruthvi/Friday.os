#include "kernel.h"

#define PTE_PS    0x80ULL
#define ADDR_MASK 0x000FFFFFFFFFF000ULL

static uint64_t kernel_cr3;

/* Copy-on-write fork. A user page frame can belong to several address spaces; frm_ref[frame] counts the EXTRA owners
 * (0 = a single owner). fork shares frames read-only with PTE_COW set; the first write to such a page faults and
 * pf_try() gives the writer its own copy (or, when nobody else is left, just makes the page writable again). */
#define PTE_COW (1ULL << 9)                       /* software bit: this read-only page was writable before fork */
static uint8_t *frm_ref;
static uint64_t frm_n;

static inline uint64_t *p2v(uint64_t phys) { return (uint64_t *)(mem_hhdm() + phys); }
static inline uint64_t  v2p(void *v)       { return (uint64_t)v - mem_hhdm(); }

#define MMIO_BASE 0xFFFFFF0000000000ULL          /* PML4 slot 510: free in the boot tables */
static uint64_t mmio_next = MMIO_BASE;

void vmm_init(void) {
    __asm__ volatile ("mov %%cr3, %0" : "=r"(kernel_cr3));
    kernel_cr3 &= ADDR_MASK;
    /* Create the MMIO subtree now so every address space created later shares it. */
    uint64_t cr0;                                  /* kernel writes to read-only user pages must fault too (COW) */
    __asm__ volatile ("mov %%cr0, %0" : "=r"(cr0));
    if (!(cr0 & (1ULL << 16))) __asm__ volatile ("mov %0, %%cr0" : : "r"(cr0 | (1ULL << 16)) : "memory");
    frm_n = mem_total_kb() / 4;
    size_t rp = (size_t)((frm_n + 4095) / 4096);
    frm_ref = pmm_alloc_contig(rp);
    if (frm_ref) memset(frm_ref, 0, rp * 4096); else frm_n = 0;     /* without it fork falls back to copying every page */
    uint64_t *t = p2v(kernel_cr3);
    if (!(t[510] & PTE_P)) {
        void *p = pmm_alloc_contig(1);
        if (p) { memset(p, 0, 4096); t[510] = v2p(p) | PTE_P | PTE_W; }
    }
}

uint64_t vmm_kernel_cr3(void) { return kernel_cr3; }

/* Guard pages: the PTE of one 4 KiB page of the kernel direct map (HHDM). The boot tables use 1 GiB / 2 MiB pages there, so such a page is first split into
 * 512 smaller ones (the new table is shared by every address space, because they copy only the top-level kernel entries). */
static uint64_t alloc_table(void);
static uint64_t *kernel_pte(uint64_t va) {
    uint64_t *t = p2v(kernel_cr3);
    for (int l = 0; l < 3; l++) {
        uint64_t *ep = &t[(va >> (39 - 9 * l)) & 511];
        uint64_t e = *ep;
        if (!(e & PTE_P)) return 0;
        if (l > 0 && (e & PTE_PS)) {
            uint64_t n = alloc_table();
            if (!n) return 0;
            uint64_t *nt = p2v(n);
            uint64_t span = l == 1 ? (1ULL << 30) : (1ULL << 21), step = l == 1 ? (1ULL << 21) : 4096;
            uint64_t base = e & ADDR_MASK & ~(span - 1), fl = e & ~ADDR_MASK;
            if (l == 2) fl &= ~PTE_PS;
            for (int i = 0; i < 512; i++) nt[i] = (base + (uint64_t)i * step) | fl;
            *ep = n | PTE_P | PTE_W;
            e = *ep;
        }
        t = p2v(e & ADDR_MASK);
    }
    return &t[(va >> 12) & 511];
}
bool vmm_guard_page(void *va, bool on) {                 /* on: make the page inaccessible (any touch faults); off: map it again */
    uint64_t *p = kernel_pte((uint64_t)va);
    if (!p) return false;
    if (on) *p &= ~PTE_P; else *p |= PTE_P;
    __asm__ volatile ("invlpg (%0)" :: "r"(va) : "memory");
    return true;
}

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

/* drop one owner of a user frame; the last owner frees it */
static void frame_release(uint64_t pa) {
    uint64_t f = pa >> 12;
    if (frm_ref && f < frm_n && frm_ref[f] > 0) { frm_ref[f]--; return; }
    pmm_free(p2v(pa), 1);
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
    frame_release(e & ADDR_MASK);
    return true;
}

static void free_level(uint64_t tbl_phys, int level) {
    uint64_t *t = p2v(tbl_phys);
    for (int i = 0; i < 512; i++) {
        uint64_t e = t[i];
        if (!(e & PTE_P)) continue;
        if (level == 1) frame_release(e & ADDR_MASK);                /* leaf page */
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

/* fork: page tables are copied, data pages are shared copy-on-write (copied eagerly only if the counter is full). */
static bool clone_level(uint64_t src_tbl, uint64_t dst_tbl, int level) {
    uint64_t *s = p2v(src_tbl), *d = p2v(dst_tbl);
    for (int i = 0; i < 512; i++) {
        uint64_t e = s[i];
        if (!(e & PTE_P)) continue;
        if (level == 1) {
            uint64_t f = (e & ADDR_MASK) >> 12;
            if (frm_ref && f < frm_n && frm_ref[f] < 250) {
                if (e & PTE_W) { e = (e & ~PTE_W) | PTE_COW; s[i] = e; }      /* parent loses write access too */
                d[i] = e;
                frm_ref[f]++;
                continue;
            }
            void *pg = pmm_alloc_contig(1);
            if (!pg) return false;
            memcpy(pg, p2v(e & ADDR_MASK), 4096);
            uint64_t fl = e & ~ADDR_MASK;
            if (fl & PTE_COW) fl = (fl | PTE_W) & ~PTE_COW;                    /* private copy of a COW page is writable */
            d[i] = v2p(pg) | fl;
        } else {
            void *pg = pmm_alloc_contig(1);
            if (!pg) return false;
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
    uint64_t cr3;                                                     /* the parent's pages just became read-only: flush */
    __asm__ volatile ("mov %%cr3, %0; mov %0, %%cr3" : "=r"(cr3) : : "memory");
    return pml4;
}

/* first write to a COW page: give the writer a private writable page. false = not a COW fault (or out of memory). */
static bool cow_fault(uint64_t pml4, uint64_t va) {
    if (va >= USER_TOP) return false;
    uint64_t idx[4] = { (va >> 39) & 511, (va >> 30) & 511, (va >> 21) & 511, (va >> 12) & 511 };
    uint64_t *t = p2v(pml4);
    for (int l = 0; l < 3; l++) {
        uint64_t e = t[idx[l]];
        if (!(e & PTE_P) || (e & PTE_PS)) return false;
        t = p2v(e & ADDR_MASK);
    }
    uint64_t e = t[idx[3]];
    if (!(e & PTE_P) || !(e & PTE_COW) || (e & PTE_W)) return false;
    uint64_t f = (e & ADDR_MASK) >> 12;
    if (!frm_ref || f >= frm_n || frm_ref[f] == 0) {                 /* the other owners are gone: just take it back */
        t[idx[3]] = (e | PTE_W) & ~PTE_COW;
    } else {
        void *pg = pmm_alloc_contig(1);
        if (!pg) return false;
        memcpy(pg, p2v(e & ADDR_MASK), 4096);
        frm_ref[f]--;
        t[idx[3]] = v2p(pg) | (((e & ~ADDR_MASK) | PTE_W) & ~PTE_COW);
    }
    __asm__ volatile ("invlpg (%0)" :: "r"(va) : "memory");
    return true;
}

/* called by the page-fault stub with interrupts off; returns 1 when the fault was repaired and the program can retry */
int lproc_demand_fault(uint64_t va);
int pf_try(uint64_t err, uint64_t cr2) {
    if (cr2 >= USER_TOP) return 0;
    if (!(err & 1)) return lproc_demand_fault(cr2);                  /* not-present page: demand paging */
    if ((err & 3) != 3) return 0;                 /* only "write to a present page" */
    uint64_t cr3;
    __asm__ volatile ("mov %%cr3, %0" : "=r"(cr3));
    return cow_fault(cr3 & ADDR_MASK, cr2) ? 1 : 0;
}
