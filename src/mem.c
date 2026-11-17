#include "kernel.h"
#include "limine.h"

#define PAGE 4096ULL
#define LOW_LIMIT 0x100000ULL            /* never hand out memory below 1 MiB */
#define HEAP_PAGES 12288                 /* 48 MiB kernel heap */

static uint64_t hhdm;
static uint8_t *bitmap;
static uint64_t total_pages, free_pages;

static inline bool page_used(uint64_t p) { return bitmap[p >> 3] & (1u << (p & 7)); }
static inline void page_set(uint64_t p)  { bitmap[p >> 3] |=  (1u << (p & 7)); }
static inline void page_clr(uint64_t p)  { bitmap[p >> 3] &= ~(1u << (p & 7)); }

static uint64_t free_hint = LOW_LIMIT / PAGE;    /* no free page exists below this index: scans start here, not at 1 MiB */

void *pmm_alloc_contig(size_t n) {
    uint64_t fl = irq_save();
    uint64_t run = 0, start = 0, ff = ~0ULL;
    for (uint64_t p = free_hint; p < total_pages; p++) {
        if (run == 0 && (p & 7) == 0 && bitmap[p >> 3] == 0xFF) { p += 7; continue; }      /* 8 used pages at once */
        if (page_used(p)) { run = 0; continue; }
        if (ff == ~0ULL) ff = p;
        if (run == 0) start = p;
        if (++run == n) {
            for (uint64_t i = start; i < start + n; i++) page_set(i);
            free_pages -= n;
            free_hint = (ff < start) ? ff : start + n;
            irq_restore(fl);
            return (void *)(hhdm + start * PAGE);
        }
    }
    if (ff != ~0ULL) free_hint = ff;
    irq_restore(fl);
    return NULL;
}

void pmm_free(void *virt, size_t n) {
    uint64_t fl = irq_save();
    uint64_t p = ((uint64_t)virt - hhdm) / PAGE;
    if (p < free_hint) free_hint = p;
    for (size_t i = 0; i < n; i++)
        if (page_used(p + i)) { page_clr(p + i); free_pages++; }
    irq_restore(fl);
}

uint64_t mem_hhdm(void) { return hhdm; }

uint64_t mem_total_kb(void) { return total_pages * 4; }
uint64_t mem_free_kb(void)  { return free_pages * 4; }

/* ---------------- heap ---------------- */
typedef struct hdr {
    size_t size;
    struct hdr *next;
    uint64_t free;
} __attribute__((aligned(16))) hdr_t;

static hdr_t *heap_head;

static void heap_init(void *base, size_t size) {
    heap_head = base;
    heap_head->size = size - sizeof(hdr_t);
    heap_head->next = NULL;
    heap_head->free = 1;
}

void *kmalloc(size_t n) {
    n = (n + 15) & ~(size_t)15;
    uint64_t fl = irq_save();
    for (hdr_t *h = heap_head; h; h = h->next) {
        if (!h->free || h->size < n) continue;
        if (h->size >= n + sizeof(hdr_t) + 32) {
            hdr_t *s = (hdr_t *)((uint8_t *)(h + 1) + n);
            s->size = h->size - n - sizeof(hdr_t);
            s->next = h->next;
            s->free = 1;
            h->next = s;
            h->size = n;
        }
        h->free = 0;
        irq_restore(fl);
        return h + 1;
    }
    irq_restore(fl);
    return NULL;
}

void *kzalloc(size_t n) {
    void *p = kmalloc(n);
    if (p) {
        uint8_t *b = p;
        for (size_t i = 0; i < n; i++) b[i] = 0;
    }
    return p;
}

void kfree(void *p) {
    if (!p) return;
    uint64_t fl = irq_save();
    ((hdr_t *)p - 1)->free = 1;
    for (hdr_t *c = heap_head; c; c = c->next)
        while (c->free && c->next && c->next->free) {
            c->size += sizeof(hdr_t) + c->next->size;
            c->next = c->next->next;
        }
    irq_restore(fl);
}

/* ---------------- init ---------------- */
void mem_init(uint64_t hhdm_offset, struct limine_memmap_response *mm) {
    hhdm = hhdm_offset;

    uint64_t top = 0;
    for (uint64_t i = 0; i < mm->entry_count; i++) {
        struct limine_memmap_entry *e = mm->entries[i];
        if (e->type == LIMINE_MEMMAP_USABLE && e->base + e->length > top)
            top = e->base + e->length;
    }
    total_pages = top / PAGE;
    uint64_t bitmap_bytes = (total_pages + 7) / 8;
    uint64_t bitmap_pages = (bitmap_bytes + PAGE - 1) / PAGE;

    /* put the bitmap in the first big-enough usable region above 1 MiB */
    uint64_t bitmap_phys = 0;
    for (uint64_t i = 0; i < mm->entry_count && !bitmap_phys; i++) {
        struct limine_memmap_entry *e = mm->entries[i];
        if (e->type == LIMINE_MEMMAP_USABLE && e->base >= LOW_LIMIT &&
            e->length >= bitmap_pages * PAGE)
            bitmap_phys = e->base;
    }
    if (!bitmap_phys) { serial_puts("mem: no room for bitmap\n"); for (;;) __asm__ volatile ("cli; hlt"); }

    bitmap = (uint8_t *)(hhdm + bitmap_phys);
    for (uint64_t i = 0; i < bitmap_bytes; i++) bitmap[i] = 0xFF;   /* all used */

    free_pages = 0;
    for (uint64_t i = 0; i < mm->entry_count; i++) {
        struct limine_memmap_entry *e = mm->entries[i];
        if (e->type != LIMINE_MEMMAP_USABLE) continue;
        for (uint64_t a = e->base; a < e->base + e->length; a += PAGE) {
            if (a < LOW_LIMIT) continue;
            page_clr(a / PAGE);
            free_pages++;
        }
    }
    for (uint64_t p = 0; p < bitmap_pages; p++) {
        page_set(bitmap_phys / PAGE + p);
        free_pages--;
    }

    uint64_t heap_pages = HEAP_PAGES;
    if (heap_pages > free_pages / 4) heap_pages = free_pages / 4;
    void *heap = pmm_alloc_contig(heap_pages);
    if (!heap) { serial_puts("mem: heap alloc failed\n"); for (;;) __asm__ volatile ("cli; hlt"); }
    heap_init(heap, heap_pages * PAGE);
}

/* Is every byte of [va, va+len) mapped in the current address space? Walks the page tables (4-level, 1 GiB / 2 MiB / 4 KiB pages) through the HHDM,
 * so a debugging read (Terminal `peek`) can refuse an address instead of causing a page fault. */
static bool page_mapped(uint64_t va) {
    uint64_t cr3; __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
    uint64_t e = cr3 & 0x000FFFFFFFFFF000ULL;
    if ((va >> 47) != 0 && (va >> 47) != 0x1FFFF) return false;                  /* non-canonical */
    for (int lvl = 3; lvl >= 0; lvl--) {
        e = ((uint64_t *)(hhdm + e))[(va >> (12 + 9 * lvl)) & 511];
        if (!(e & 1)) return false;
        if (lvl > 0 && (e & 0x80)) return lvl <= 2;                              /* 1 GiB (lvl 2) or 2 MiB (lvl 1) page; lvl 3 cannot be a large page */
        e &= 0x000FFFFFFFFFF000ULL;
    }
    return true;
}
bool mem_va_ok(uint64_t va, uint64_t len) {
    if (len == 0) return true;
    if (va + len < va) return false;
    for (uint64_t a = va & ~(PAGE - 1); a < va + len; a += PAGE) if (!page_mapped(a)) return false;
    return true;
}
