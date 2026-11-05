#include "kernel.h"

/* user programs embedded in the kernel image (see userprogs.asm) */
extern const uint8_t hello_elf[],   hello_elf_end[];
extern const uint8_t counter_elf[], counter_elf_end[];
extern const uint8_t spin_elf[],    spin_elf_end[];
extern const uint8_t crash_elf[],   crash_elf_end[];

static const struct { const char *name; const uint8_t *start, *end; } progs[] = {
    { "hello",   hello_elf,   hello_elf_end   },
    { "counter", counter_elf, counter_elf_end },
    { "spin",    spin_elf,    spin_elf_end    },
    { "crash",   crash_elf,   crash_elf_end   },
};
#define NPROGS ((int)(sizeof progs / sizeof progs[0]))

int proc_count(void) { return NPROGS; }
const char *proc_name(int idx) { return (idx >= 0 && idx < NPROGS) ? progs[idx].name : "?"; }

/* ---------------- ELF64 loader ---------------- */
typedef struct {
    uint8_t  ident[16];
    uint16_t type, machine;
    uint32_t version;
    uint64_t entry, phoff, shoff;
    uint32_t flags;
    uint16_t ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
} __attribute__((packed)) elf_hdr_t;

typedef struct {
    uint32_t type, flags;
    uint64_t offset, vaddr, paddr, filesz, memsz, align;
} __attribute__((packed)) elf_phdr_t;

#define USER_STACK_TOP   0x00007FFFF0010000ULL
#define USER_STACK_PAGES 8
#define USER_LOW_LIMIT   0x0000000000400000ULL
#define USER_HIGH_LIMIT  0x00007FFF00000000ULL

static bool map_zeroed_page(uint64_t pml4, uint64_t va) {
    if (vmm_translate(pml4, va)) return true;           /* already mapped (shared by two segments) */
    void *page = pmm_alloc_contig(1);
    if (!page) return false;
    memset(page, 0, 4096);
    return vmm_map(pml4, va, (uint64_t)page - mem_hhdm(), PTE_U | PTE_W);
}

static bool load_elf(uint64_t pml4, const uint8_t *img, size_t len, uint64_t *entry) {
    if (len < sizeof(elf_hdr_t)) return false;
    const elf_hdr_t *h = (const elf_hdr_t *)img;
    if (h->ident[0] != 0x7F || h->ident[1] != 'E' || h->ident[2] != 'L' || h->ident[3] != 'F') return false;
    if (h->ident[4] != 2 || h->machine != 62 || h->type != 2) return false;   /* 64-bit, x86-64, EXEC */
    if (h->phoff + (uint64_t)h->phnum * sizeof(elf_phdr_t) > len) return false;

    for (int i = 0; i < h->phnum; i++) {
        const elf_phdr_t *p = (const elf_phdr_t *)(img + h->phoff + (uint64_t)i * h->phentsize);
        if (p->type != 1) continue;                      /* PT_LOAD only */
        if (p->vaddr < USER_LOW_LIMIT || p->vaddr + p->memsz > USER_HIGH_LIMIT) return false;
        if (p->offset + p->filesz > len || p->filesz > p->memsz) return false;

        for (uint64_t a = p->vaddr & ~0xFFFULL; a < p->vaddr + p->memsz; a += 4096)
            if (!map_zeroed_page(pml4, a)) return false;

        uint64_t done = 0;                               /* copy file bytes page by page */
        while (done < p->filesz) {
            uint64_t va = p->vaddr + done;
            uint64_t chunk = 4096 - (va & 0xFFF);
            if (chunk > p->filesz - done) chunk = p->filesz - done;
            uint64_t pa = vmm_translate(pml4, va);
            memcpy((void *)(mem_hhdm() + pa), img + p->offset + done, (size_t)chunk);
            done += chunk;
        }
    }
    *entry = h->entry;
    return true;
}

int proc_spawn_image(const char *name, const uint8_t *img, size_t len) {
    char m[64];

    uint64_t pml4 = vmm_new_space();
    if (!pml4) return -1;

    uint64_t entry;
    bool ok = load_elf(pml4, img, len, &entry);
    for (int i = 0; ok && i < USER_STACK_PAGES; i++)
        ok = map_zeroed_page(pml4, USER_STACK_TOP - (uint64_t)(i + 1) * 4096);
    if (!ok) {
        vmm_destroy_space(pml4);
        int n = ksnprintf(m, sizeof m, "spawn %s failed (not a valid x86-64 ELF?)\n", name);
        console_write(m, (size_t)n);
        return -1;
    }

    /* rsp = top - 8 so the first instruction sees the ABI's "just after a call" alignment */
    int id = sched_spawn(name, NULL, NULL, pml4, entry, USER_STACK_TOP - 8, true);
    if (id < 0) {
        vmm_destroy_space(pml4);
        console_write("spawn failed: no free thread\n", 30);
        return -1;
    }
    int n = ksnprintf(m, sizeof m, "[pid %d] started %s\n", id, name);
    console_write(m, (size_t)n);
    return id;
}

int proc_spawn(int idx) {
    if (idx < 0 || idx >= NPROGS) return -1;
    return proc_spawn_image(progs[idx].name, progs[idx].start, (size_t)(progs[idx].end - progs[idx].start));
}
