#include "kernel.h"

/* Linux x86-64 compatibility layer, phase 1: runs statically linked Linux ELF binaries (glibc/musl).
 * `syscall` instruction -> lsyscall_c (entry in cpu.asm). One thread per process, no fork/exec/pipes yet.
 * stdin/stdout/stderr are wired to a tty_t that the Terminal app owns. Files come from the FAT32 disk. */

#define MAXFD   32
#define ENOENT  2
#define EBADF   9
#define EAGAIN  11
#define ENOMEM  12
#define EFAULT  14
#define ENOTDIR 20
#define EISDIR  21
#define EINVAL  22
#define ENOTTY  25
#define ERANGE  34
#define ENOSYS  38

enum { FD_FREE = 0, FD_OUT, FD_IN, FD_FILE, FD_DIR, FD_WFILE, FD_PIPE_R, FD_PIPE_W, FD_SOCK, FD_NULL, FD_ZERO, FD_RAND, FD_EPOLL, FD_UPAIR, FD_USOCK };

typedef struct {                          /* AF_INET socket; shared by dup/fork copies through ref */
    int ref, type, nb, udp;              /* type 1 = stream, 2 = datagram; udp = index in the net.c table */
    bool connected, owns, shut_wr;       /* owns: this socket holds a TCP connection (handle th, see tcp_open) */
    bool listening; int lh; uint16_t bport;   /* server socket: bound port, listener handle (tcp_listen) */
    int th;
    uint32_t rip; uint16_t rport;
} lsock_t;

typedef struct {                          /* anonymous pipe: ring buffer + reference counts of open ends */
    uint8_t buf[16384]; uint32_t h, t;
    int readers, writers;
} pipe_t;

typedef struct {                          /* socketpair(AF_UNIX): two ring buffers; ch[s] holds what side s wrote */
    pipe_t ch[2];
    int open[2]; bool wshut[2], nb[2];
    bool msg;                              /* SOCK_DGRAM / SOCK_SEQPACKET: message boundaries kept; ml[s] = lengths of queued messages of ch[s] */
    uint16_t ml[2][32]; uint32_t mh[2], mt[2];
    void *pf[2][8]; uint64_t po[2][8]; int npf[2];   /* SCM_RIGHTS: open files in flight on ch[s], delivered with the byte at stream offset po */
} upair_t;
struct lfd; static void up_free(upair_t *u);

typedef struct { uint16_t len; uint8_t flen; char from[128]; uint8_t data[2048]; } dmsg_t;      /* one queued datagram and the bound name of its sender */
typedef struct { dmsg_t m[8]; uint32_t h, t; } dq_t;

typedef struct usock {                    /* AF_UNIX socket that is not connected yet: can be bound to a path, listen, accept; connect() turns the client fd into an FD_UPAIR */
    int ref; bool bound, listening, nb;
    int plen; char path[128];             /* bound name (a path, or an abstract name that starts with a 0 byte) */
    upair_t *bl[8]; int nbl;              /* connections waiting for accept() (server end = side 1) */
    int peers;                            /* references held by datagram sockets that connect()ed to this one (they keep the memory, not the name) */
    int uty;                              /* SOCK_STREAM 1, SOCK_DGRAM 2, SOCK_SEQPACKET 5 */
    dq_t *dq; struct usock *peer;         /* SOCK_DGRAM: receive queue (made on demand), default destination set by connect() */
} usock_t;
static usock_t *ureg[16];                 /* bound names; a connect() looks the path up here */

typedef struct {
    int type;
    upair_t *up; int side;
    usock_t *us;
    int *rc;                             /* shared by dup/fork copies of a file: buffer freed when it reaches 0 */
    pipe_t *pipe;
    uint8_t *data; uint64_t size, pos, cap;
    fs_dirent_t *ents; int nent;
    uint32_t pdir; char leaf[64];        /* write files: where to flush on close */
    struct fcache *fc;                   /* read-only file data shared through the page cache */
    lsock_t *sk;
    uint64_t ino;                        /* unique file id (first cluster): ld.so tells libraries apart by it */
} lfd_t;

struct fcache { uint32_t cluster, size; uint8_t *data; int ref; uint64_t last; };     /* shared read-only file data (see fc_get) */
typedef struct { uint64_t s, e, filesz, off; struct fcache *fc; } eseg_t;   /* [s,e) in memory, the first filesz bytes come from fc->data + off */
#define LAZY_N 48
typedef struct lproc {
    tty_t *tty;
    lfd_t fd[MAXFD];
    uint64_t brk0, brk, mmap_next;
    struct { uint64_t s, e; } lazy[LAZY_N]; int nlazy;   /* demand-paged anonymous mmap ranges (heap and stack are implicit) */
    eseg_t eseg[12]; int neseg;   /* ELF segments of the program and its dynamic linker: filled from the shared file cache on first touch */
    char cwd[128], exe[96];
    int pid, ppid;
    struct { uint64_t handler, flags, restorer, mask; } sa[65];     /* sigaction table */
    uint64_t blocked, pending;
    struct regs sv[4]; uint64_t svmask[4]; int nsv;                  /* frames saved while a handler runs */
    int nthreads;                        /* threads sharing this process (CLONE_THREAD) */
    bool root;                           /* the process the Terminal started (its exit ends the command) */
} lproc_t;

/* process table: parent/child links and exit statuses for wait4 */
typedef struct lproc lproc_t_fwd;
typedef struct { int pid, ppid, tid, state, status; tty_t *tty; void *lp; } pent_t;       /* state: 0 free, 1 running, 2 zombie */
#define MAXP 48
static pent_t ptab[MAXP];
static int next_pid = 2;

static int pt_new(int ppid, tty_t *tty) {
    uint64_t fl = irq_save();
    for (int i = 0; i < MAXP; i++)
        if (ptab[i].state == 0) {
            ptab[i].pid = next_pid++; ptab[i].ppid = ppid; ptab[i].tid = -1; ptab[i].state = 1; ptab[i].status = 0; ptab[i].tty = tty;
            irq_restore(fl);
            return i;
        }
    irq_restore(fl);
    return -1;
}
static pent_t *pt_find(int pid) {
    for (int i = 0; i < MAXP; i++) if (ptab[i].state && ptab[i].pid == pid) return &ptab[i];
    return NULL;
}

#define STACK_TOP    0x00007FFFF0010000ULL
#define STACK_PAGES  32                          /* mapped at exec; the rest of the stack is demand-paged */
#define STACK_MAX    (8ULL << 20)               /* stack may grow to 8 MiB */
#define MMAP_BASE    0x0000100000000000ULL
#define INTERP_BASE  0x00007E0000000000ULL

static inline uint64_t neg(int e) { return (uint64_t)(-(int64_t)e); }

/* ---------------- tty ---------------- */
tty_t *tty_new(void) { return kzalloc(sizeof(tty_t)); }

static void tty_put(tty_t *t, const char *s, uint64_t n) {
    for (uint64_t i = 0; i < n; i++) {
        while (t->oh - t->ot >= sizeof t->out) schedule();         /* terminal drains from its poll hook */
        t->out[t->oh % sizeof t->out] = s[i];
        __asm__ volatile ("" ::: "memory");
        t->oh++;
    }
}

/* ---------------- user memory ---------------- */
static bool map_page(uint64_t pml4, uint64_t va);

/* ---- demand paging: anonymous mmap, brk heap and the stack get their frames on first touch ---- */
static bool lazy_has(lproc_t *lp, uint64_t va) {
    if (va >= lp->brk0 && va < lp->brk) return true;
    if (va < STACK_TOP && va >= STACK_TOP - STACK_MAX) return true;
    for (int i = 0; i < lp->nlazy; i++) if (va >= lp->lazy[i].s && va < lp->lazy[i].e) return true;
    for (int i = 0; i < lp->neseg; i++) if ((va & ~0xFFFULL) < lp->eseg[i].e && (va | 0xFFF) >= lp->eseg[i].s) return true;   /* any byte of this page belongs to a segment */
    return false;
}

static bool lazy_add(lproc_t *lp, uint64_t s, uint64_t e) {
    if (lp->nlazy >= LAZY_N) return false;                       /* table full: the caller maps eagerly instead */
    lp->lazy[lp->nlazy].s = s; lp->lazy[lp->nlazy].e = e; lp->nlazy++;
    return true;
}

/* forget [s,e): entries are trimmed, split or dropped. A split with a full table maps that range for real first. */
static void lazy_remove(lproc_t *lp, uint64_t s, uint64_t e) {
    for (int i = 0; i < lp->nlazy; ) {
        uint64_t es = lp->lazy[i].s, ee = lp->lazy[i].e;
        if (e <= es || s >= ee) { i++; continue; }
        if (s <= es && e >= ee) { lp->lazy[i] = lp->lazy[--lp->nlazy]; continue; }      /* fully covered */
        if (s <= es) { lp->lazy[i].s = e; i++; continue; }                               /* trim the front */
        if (e >= ee) { lp->lazy[i].e = s; i++; continue; }                               /* trim the back */
        if (lp->nlazy < LAZY_N) { lp->lazy[i].e = s; lp->lazy[lp->nlazy].s = e; lp->lazy[lp->nlazy].e = ee; lp->nlazy++; i++; continue; }   /* split */
        uint64_t cr3 = sched_current_cr3();                                              /* no slot: materialise and drop */
        for (uint64_t o = es; o < ee; o += 4096) map_page(cr3, o);
        lp->lazy[i] = lp->lazy[--lp->nlazy];
    }
}

/* A fresh zeroed page for a lazy address; pages that belong to an ELF segment also get their file bytes (several segments can share one page). */
static bool map_lazy(lproc_t *lp, uint64_t cr3, uint64_t va) {
    if (vmm_translate(cr3, va)) return true;
    if (!map_page(cr3, va)) return false;
    uint8_t *dst = (uint8_t *)(mem_hhdm() + vmm_translate(cr3, va));
    for (int i = 0; i < lp->neseg; i++) {
        uint64_t s = lp->eseg[i].s, fe = s + lp->eseg[i].filesz;
        uint64_t lo = s > va ? s : va, hi = fe < va + 4096 ? fe : va + 4096;
        if (lo < hi) memcpy(dst + (lo - va), lp->eseg[i].fc->data + lp->eseg[i].off + (lo - s), (size_t)(hi - lo));
    }
    return true;
}
static void eseg_release(lproc_t *lp) {
    for (int i = 0; i < lp->neseg; i++) lp->eseg[i].fc->ref--;
    lp->neseg = 0;
}

/* page-fault hook (vmm.c pf_try): a not-present page inside a lazy range gets a zeroed frame */
int lproc_demand_fault(uint64_t va) {
    lproc_t *lp = sched_priv();
    if (!lp) return 0;
    va &= ~0xFFFULL;
    uint64_t cr3 = sched_current_cr3();
    if (!lazy_has(lp, va) || vmm_translate(cr3, va)) return 0;
    if (!map_lazy(lp, cr3, va)) return 0;
    uint64_t blk = va & ~0xFFFFULL;                              /* fault-around: also map the rest of this 64 KiB block (exceptions are costly) */
    for (uint64_t a = blk; a < blk + 0x10000; a += 4096)
        if (a != va && lazy_has(lp, a) && !vmm_translate(cr3, a)) map_lazy(lp, cr3, a);
    return 1;
}

static bool uok(uint64_t va, uint64_t n) {
    uint64_t cr3 = sched_current_cr3();
    if (va >= USER_TOP || n > USER_TOP || va + n > USER_TOP) return false;
    lproc_t *lp = sched_priv();
    if (lp && n) for (uint64_t a = va & ~0xFFFULL; a < va + n; a += 4096) if (!vmm_translate(cr3, a) && lazy_has(lp, a)) map_lazy(lp, cr3, a);
    return vmm_user_ok(cr3, va, n);
}

static bool map_page(uint64_t pml4, uint64_t va) {
    if (vmm_translate(pml4, va)) return true;
    void *pg = pmm_alloc_contig(1);
    if (!pg) return false;
    memset(pg, 0, 4096);
    return vmm_map(pml4, va, (uint64_t)pg - mem_hhdm(), PTE_U | PTE_W);
}

static void copy_in(uint64_t pml4, uint64_t va, const void *src, size_t n) {   /* kernel -> another address space */
    const uint8_t *s = src;
    while (n) {
        size_t c = 4096 - (va & 0xFFF); if (c > n) c = n;
        uint64_t pa = vmm_translate(pml4, va);
        if (!pa) return;
        memcpy((void *)(mem_hhdm() + pa), s, c);
        va += c; s += c; n -= c;
    }
}

/* ---------------- paths ---------------- */
/* FAT has 8.3 names only, so shared libraries live in /LIB under a derived short name:
 *   libstdc++.so.6 -> LIBSTDC_.SO6, ld-linux-x86-64.so.2 -> LD_LINUX.SO2, libc.so.6 -> LIBC.SO6
 * Any /lib, /lib64, /usr/lib... path to a lib*.so* / ld-*.so* file is redirected there (tools/mklib.py does the same). */
static bool lib_alias(const char *full, char *out, size_t max) {
    static const char *dirs[] = { "/lib/", "/lib64/", "/lib32/", "/usr/lib/", "/usr/lib64/", "/usr/local/lib/", NULL };
    bool in = false;
    for (int i = 0; dirs[i]; i++) if (!kstrncmp(full, dirs[i], kstrlen(dirs[i]))) in = true;
    if (!in) return false;
    const char *b = full; for (const char *p = full; *p; p++) if (*p == '/') b = p + 1;
    const char *so = NULL;
    for (const char *p = b; *p; p++) if (p[0] == '.' && p[1] == 's' && p[2] == 'o' && (p[3] == 0 || p[3] == '.')) { so = p; break; }
    if (!so || (kstrncmp(b, "lib", 3) && kstrncmp(b, "ld-", 3) && kstrncmp(b, "ld.", 3))) return false;
    char name[9]; int n = 0;
    for (const char *p = b; p < so && n < 8; p++) {
        char c = *p;
        if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) c = '_';
        name[n++] = c;
    }
    name[n] = 0;
    char ver = 0;
    for (const char *p = so + 3; *p; p++) if (*p >= '0' && *p <= '9') ver = *p;
    if (ver) ksnprintf(out, max, "/LIB/%s.SO%c", name, ver); else ksnprintf(out, max, "/LIB/%s.SO", name);
    return true;
}

static bool lookup(lproc_t *lp, const char *path, fs_dirent_t *e, uint32_t *parent, char *leaf) {
    char full[256], alias[64];
    if (path[0] == '/') kstrcpy_n(full, path, sizeof full);
    else ksnprintf(full, sizeof full, "%s/%s", lp->cwd, path);
    if (lib_alias(full, alias, sizeof alias)) kstrcpy_n(full, alias, sizeof full);
    char *comp[24]; int nc = 0;
    for (char *p = full; *p && nc < 24; ) {                        /* split, resolve . and .. */
        while (*p == '/') p++;
        if (!*p) break;
        char *s = p;
        while (*p && *p != '/') p++;
        if (*p) *p++ = 0;
        if (!kstrcmp(s, ".")) continue;
        if (!kstrcmp(s, "..")) { if (nc) nc--; continue; }
        comp[nc++] = s;
    }
    uint32_t dir = fs_root();
    if (parent) *parent = dir;
    if (leaf) leaf[0] = 0;
    if (nc == 0) { kstrcpy_n(e->name, "/", sizeof e->name); e->is_dir = true; e->size = 0; e->cluster = dir; return true; }
    for (int i = 0; i < nc - 1; i++) {
        fs_dirent_t d;
        if (!fs_find(dir, comp[i], &d) || !d.is_dir) return false;
        dir = d.cluster;
    }
    if (parent) *parent = dir;
    if (leaf) kstrcpy_n(leaf, comp[nc - 1], 64);
    return fs_find(dir, comp[nc - 1], e);
}

/* Read-only files are loaded once and shared: Python/ld.so reopen the same big files (stdlib zip, libc) constantly. */
#define FC_SLOTS 12
#define FC_MAXBYTES (28u << 20)
static struct fcache fcs[FC_SLOTS];
static uint64_t fc_clock;

static struct fcache *fc_get(uint32_t cluster, uint32_t size) {
    uint64_t fl = irq_save();
    for (int i = 0; i < FC_SLOTS; i++)
        if (fcs[i].data && fcs[i].cluster == cluster && fcs[i].size == size) { fcs[i].ref++; fcs[i].last = ++fc_clock; irq_restore(fl); return &fcs[i]; }
    irq_restore(fl);
    uint32_t total = size;
    for (;;) {                                                      /* make room: drop the least recently used idle entries */
        total = size;
        int lru = -1;
        for (int i = 0; i < FC_SLOTS; i++) if (fcs[i].data) { total += fcs[i].size; if (!fcs[i].ref && (lru < 0 || fcs[i].last < fcs[lru].last)) lru = i; }
        int freeslot = 0;
        for (int i = 0; i < FC_SLOTS; i++) if (!fcs[i].data) freeslot = 1;
        if ((total <= FC_MAXBYTES && freeslot) || lru < 0) break;
        kfree(fcs[lru].data); memset(&fcs[lru], 0, sizeof fcs[lru]);
    }
    int slot = -1;
    for (int i = 0; i < FC_SLOTS; i++) if (!fcs[i].data) { slot = i; break; }
    if (slot < 0) return NULL;
    uint8_t *d = kmalloc(size ? size : 1);
    while (!d) {                                                    /* memory is short: drop idle cache entries, least recently used first, until it fits */
        int lru = -1;
        for (int i = 0; i < FC_SLOTS; i++) if (fcs[i].data && !fcs[i].ref && (lru < 0 || fcs[i].last < fcs[lru].last)) lru = i;
        if (lru < 0) return NULL;
        slot = lru; kfree(fcs[lru].data); memset(&fcs[lru], 0, sizeof fcs[lru]);
        d = kmalloc(size ? size : 1);
    }
    int got = size ? fs_read_file(cluster, size, d, size) : 0;
    fcs[slot].cluster = cluster; fcs[slot].size = got > 0 ? (uint32_t)got : 0; fcs[slot].data = d; fcs[slot].ref = 1; fcs[slot].last = ++fc_clock;
    return &fcs[slot];
}

/* Terminal `fcache`: the shared file cache (slot, size, users). */
int lproc_fc_dump(char *out, int max) {
    int o = 0;
    for (int i = 0; i < FC_SLOTS && o < max - 60; i++)
        if (fcs[i].data) o += ksnprintf(out + o, (size_t)(max - o), "slot %d: cluster %u, %u bytes, %d user(s)\n", i, fcs[i].cluster, fcs[i].size, fcs[i].ref);
    if (!o) o = ksnprintf(out, (size_t)max, "file cache is empty\n");
    return o;
}

static int fd_alloc(lproc_t *lp) {
    for (int i = 0; i < MAXFD; i++) if (lp->fd[i].type == FD_FREE) return i;
    return -1;
}

static void us_unref(usock_t *u) {
    u->ref--;
    if (u->ref - u->peers <= 0) {                                   /* no descriptor left (datagram peers only hold the memory): the name goes away */
        for (int i = 0; i < 16; i++) if (ureg[i] == u) ureg[i] = NULL;
        for (int i = 0; i < u->nbl; i++) {                          /* never accepted: drop the server end */
            upair_t *c = u->bl[i];
            if (--c->open[1] <= 0 && c->open[0] <= 0) up_free(c);
        }
        u->nbl = 0;
    }
    if (u->ref > 0) return;
    if (u->peer) { u->peer->peers--; us_unref(u->peer); }
    kfree(u->dq); kfree(u);
}
static void fd_close(lfd_t *f);
static void up_free(upair_t *u) {                                   /* files still in flight are closed with the pair */
    for (int c = 0; c < 2; c++) for (int i = 0; i < u->npf[c]; i++) { fd_close((lfd_t *)u->pf[c][i]); kfree(u->pf[c][i]); }
    kfree(u);
}
static void fd_close(lfd_t *f) {
    if (f->type == FD_SOCK) {
        if (--f->sk->ref <= 0) {
            if (f->sk->listening) tcp_lclose(f->sk->lh);
            if (f->sk->owns) tcp_hclose(f->sk->th);
            if (f->sk->udp >= 0) udp_sock_close(f->sk->udp);
            kfree(f->sk);
        }
    } else if (f->type == FD_USOCK) {
        us_unref(f->us);
    } else if (f->type == FD_UPAIR) {
        if (--f->up->open[f->side] <= 0 && f->up->open[1 - f->side] <= 0) up_free(f->up);
    } else if (f->fc) {
        f->fc->ref--;
    } else if (f->type == FD_PIPE_R || f->type == FD_PIPE_W) {
        pipe_t *p = f->pipe;
        if (f->type == FD_PIPE_R) p->readers--; else p->writers--;
        if (p->readers <= 0 && p->writers <= 0) kfree(p);
    } else if (f->rc && --*f->rc > 0) {
        /* another copy still uses the buffer */
    } else {
        if (f->type == FD_WFILE && f->leaf[0]) fs_write_file(f->pdir, f->leaf, f->data, (uint32_t)f->size);
        kfree(f->data); kfree(f->ents); kfree(f->rc);
    }
    memset(f, 0, sizeof *f);
}

/* dup/fork: a second descriptor for the same open file */
static void fd_dup(lfd_t *dst, lfd_t *src) {
    if (src->type == FD_SOCK) src->sk->ref++;
    else if (src->type == FD_USOCK) src->us->ref++;
    else if (src->type == FD_UPAIR) src->up->open[src->side]++;
    else if (src->fc) src->fc->ref++;
    else if (src->type == FD_PIPE_R) src->pipe->readers++;
    else if (src->type == FD_PIPE_W) src->pipe->writers++;
    else if (src->data || src->ents) {
        if (!src->rc) { src->rc = kmalloc(sizeof(int)); if (src->rc) *src->rc = 1; }
        if (src->rc) (*src->rc)++;
    }
    *dst = *src;
}

#define SIGCHLD_ 17
static inline bool sig_ignored_by_default(int s) { return s == 17 || s == 18 || s == 23 || s == 28; }
/* a handled, unblocked signal is waiting: blocking syscalls return EINTR */
static bool sig_wants_handler(lproc_t *lp) {
    uint64_t m = lp->pending & ~lp->blocked;
    for (int s = 1; s < 65; s++)
        if ((m >> (s - 1) & 1) && lp->sa[s].handler > 1) return true;
    return false;
}
static void sig_send(lproc_t *t, int sig) {
    if (sig < 1 || sig > 64) return;
    if (t->sa[sig].handler == 1) return;                               /* SIG_IGN */
    if (t->sa[sig].handler == 0 && sig_ignored_by_default(sig)) return;
    t->pending |= 1ULL << (sig - 1);
}

static void do_exit(lproc_t *lp, int code) {
    if (lp->nthreads <= 1) gui_close_owner(lp->pid);
    for (int i = 0; i < MAXFD; i++) if (lp->fd[i].type) fd_close(&lp->fd[i]);
    uint64_t fl = irq_save();
    for (int i = 0; i < MAXP; i++)                                  /* orphans: drop zombies, re-parent the living */
        if (ptab[i].state && ptab[i].ppid == lp->pid) { if (ptab[i].state == 2) ptab[i].state = 0; else ptab[i].ppid = 0; }
    pent_t *pe = pt_find(lp->pid);
    if (pe) {
        pent_t *pp = pe->ppid ? pt_find(pe->ppid) : NULL;
        if (pp) { pe->state = 2; pe->status = code; if (pp->state == 1 && pp->lp) sig_send(pp->lp, SIGCHLD_); } else pe->state = 0;
    }
    irq_restore(fl);
    if (lp->root) { lp->tty->status = code; lp->tty->running = false; }
    eseg_release(lp);
    kfree(lp);
    sched_exit_current();
}

/* ---------------- time ---------------- */
static uint64_t epoch_now(void) {
    int y, mo, d, h, m, s;
    rtc_date(&y, &mo, &d); rtc_get(&h, &m, &s);
    static const int cum[12] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
    int64_t days = (int64_t)(y - 1970) * 365 + (y - 1969) / 4 - (y - 1901) / 100 + (y - 1601) / 400 + cum[mo - 1] + d - 1;
    if (mo > 2 && ((y % 4 == 0 && y % 100) || y % 400 == 0)) days++;
    return (uint64_t)days * 86400 + (uint64_t)h * 3600 + (uint64_t)m * 60 + (uint64_t)s;
}

static uint64_t rng_s;
static uint64_t rng(void) {
    if (!rng_s) { uint32_t lo, hi; __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi)); rng_s = ((uint64_t)hi << 32 | lo) | 1; }
    rng_s ^= rng_s << 13; rng_s ^= rng_s >> 7; rng_s ^= rng_s << 17;
    return rng_s;
}

/* ---------------- stat ---------------- */
static void fill_stat(uint8_t *st, uint32_t mode, uint64_t size, uint64_t ino) {
    memset(st, 0, 144);
    *(uint64_t *)(st + 0) = 1;                  /* st_dev */
    *(uint64_t *)(st + 8) = ino;
    *(uint64_t *)(st + 16) = 1;                 /* nlink */
    *(uint32_t *)(st + 24) = mode;
    *(uint64_t *)(st + 48) = size;
    *(uint64_t *)(st + 56) = 4096;
    *(uint64_t *)(st + 64) = (size + 511) / 512;
}
/* A bound AF_UNIX path is a real 8-byte file with this content on the FAT volume (ls, stat, unlink and open see it); stat reports it as a socket. */
static const char SOCKMAGIC[8] = { 'F', 'R', 'I', 'D', 'A', 'Y', 'S', 'K' };
static bool is_sockfile(const fs_dirent_t *e) {
    char b[8];
    return !e->is_dir && e->size == 8 && fs_read_file(e->cluster, 8, b, 8) == 8 && !memcmp(b, SOCKMAGIC, 8);
}
static void stat_entry(uint8_t *st, const fs_dirent_t *e) { fill_stat(st, e->is_dir ? 0040755 : is_sockfile(e) ? 0140755 : 0100644, e->size, e->cluster); }
static void stat_fd(uint8_t *st, const lfd_t *f) {
    if (f->type == FD_FILE || f->type == FD_WFILE) fill_stat(st, 0100644, f->size, f->ino);
    else if (f->type == FD_DIR) fill_stat(st, 0040755, 0, 1);
    else if (f->type == FD_PIPE_R || f->type == FD_PIPE_W) fill_stat(st, 0010600, 0, 2);
    else if (f->type == FD_UPAIR || f->type == FD_USOCK) fill_stat(st, 0140777, 0, 4);
    else fill_stat(st, 0020620, 0, 3);
}

/* ---------------- virtual files: /dev/null & co, /etc/resolv.conf & co ---------------- */
static int virt_kind(const char *p) {
    if (!kstrcmp(p, "/dev/null")) return 1;
    if (!kstrcmp(p, "/dev/zero")) return 2;
    if (!kstrcmp(p, "/dev/urandom") || !kstrcmp(p, "/dev/random")) return 3;
    if (!kstrcmp(p, "/etc/resolv.conf") || !kstrcmp(p, "/etc/hosts") || !kstrcmp(p, "/etc/hostname") ||
        !kstrcmp(p, "/etc/passwd") || !kstrcmp(p, "/etc/nsswitch.conf") || !kstrcmp(p, "/etc/group")) return 4;
    if (!kstrcmp(p, "/proc/meminfo") || !kstrcmp(p, "/proc/uptime") || !kstrcmp(p, "/proc/cpuinfo") || !kstrcmp(p, "/proc/version") ||
        !kstrcmp(p, "/proc/loadavg") || !kstrcmp(p, "/proc/self/status") || !kstrcmp(p, "/proc/self/cmdline") ||
        !kstrcmp(p, "/proc/sys/kernel/hostname") || !kstrcmp(p, "/proc/sys/kernel/ostype") || !kstrcmp(p, "/proc/sys/kernel/osrelease")) return 5;
    return 0;
}

/* /proc: generated when opened. Only a few files that real programs read (free, uptime, nproc, python's platform, ps-like tools). */
static int proc_text(lproc_t *lp, const char *p, char *o, int max) {
    int n = 0;
    uint64_t up = ticks;
    if (!kstrcmp(p, "/proc/meminfo")) {
        uint64_t tot = mem_total_kb(), fr = mem_free_kb();
        n = ksnprintf(o, (size_t)max, "MemTotal:       %lu kB\nMemFree:        %lu kB\nMemAvailable:   %lu kB\nBuffers:               0 kB\nCached:                0 kB\nSwapTotal:             0 kB\nSwapFree:              0 kB\n", tot, fr, fr);
    } else if (!kstrcmp(p, "/proc/uptime")) {
        n = ksnprintf(o, (size_t)max, "%lu.%02lu %lu.%02lu\n", up / 100, up % 100, up / 100, up % 100);
    } else if (!kstrcmp(p, "/proc/cpuinfo")) {
        uint32_t r[12];
        char brand[49];
        for (int i = 0; i < 3; i++) {
            uint32_t a = 0x80000002u + (uint32_t)i, b = 0, c = 0, d = 0;
            __asm__ volatile ("cpuid" : "+a"(a), "=b"(b), "+c"(c), "=d"(d));
            r[i * 4] = a; r[i * 4 + 1] = b; r[i * 4 + 2] = c; r[i * 4 + 3] = d;
        }
        memcpy(brand, r, 48); brand[48] = 0;
        const char *bn = brand; while (*bn == ' ') bn++;
        n = ksnprintf(o, (size_t)max, "processor\t: 0\nmodel name\t: %s\ncpu cores\t: 1\nflags\t\t: fpu sse sse2 lm\n", *bn ? bn : "x86_64 CPU");
    } else if (!kstrcmp(p, "/proc/version")) {
        n = ksnprintf(o, (size_t)max, "Friday OS 0.5 (x86_64, Linux-compatible syscall layer)\n");
    } else if (!kstrcmp(p, "/proc/loadavg")) {
        n = ksnprintf(o, (size_t)max, "0.00 0.00 0.00 1/1 %d\n", lp ? lp->pid : 1);
    } else if (!kstrcmp(p, "/proc/self/status")) {
        const char *nm = lp ? lp->exe : "?";
        for (const char *q = nm; *q; q++) if (*q == '/') nm = q + 1;                 /* basename */
        n = ksnprintf(o, (size_t)max, "Name:\t%s\nState:\tR (running)\nPid:\t%d\nPPid:\t%d\nUid:\t0\t0\t0\t0\nGid:\t0\t0\t0\t0\n", nm, lp ? lp->pid : 0, lp ? lp->ppid : 0);
    } else if (!kstrcmp(p, "/proc/self/cmdline")) {
        n = ksnprintf(o, (size_t)max, "%s", lp ? lp->exe : "");
        if (n < max - 1) { o[n++] = 0; }
    } else if (!kstrcmp(p, "/proc/sys/kernel/hostname")) n = ksnprintf(o, (size_t)max, "friday\n");
    else if (!kstrcmp(p, "/proc/sys/kernel/ostype")) n = ksnprintf(o, (size_t)max, "Linux\n");
    else if (!kstrcmp(p, "/proc/sys/kernel/osrelease")) n = ksnprintf(o, (size_t)max, "6.1.0-friday\n");
    if (n >= max) n = max - 1;
    return n;
}

static int virt_text(const char *p, char *o) {
    const char *t = "";
    char b[64];
    if (!kstrcmp(p, "/etc/resolv.conf")) {
        uint32_t d = net.dns ? net.dns : 0x08080808;
        ksnprintf(b, sizeof b, "nameserver %d.%d.%d.%d\n", d >> 24, (d >> 16) & 255, (d >> 8) & 255, d & 255);
        t = b;
    } else if (!kstrcmp(p, "/etc/hosts")) t = "127.0.0.1 localhost\n";
    else if (!kstrcmp(p, "/etc/hostname")) t = "friday\n";
    else if (!kstrcmp(p, "/etc/passwd")) t = "root:x:0:0:root:/:/bin/sh\n";
    else if (!kstrcmp(p, "/etc/group")) t = "root:x:0:\n";
    else if (!kstrcmp(p, "/etc/nsswitch.conf")) t = "hosts: files dns\n";
    int n = (int)kstrlen(t);
    memcpy(o, t, (size_t)n + 1);
    return n;
}

/* ---------------- open ---------------- */
static int do_open(lproc_t *lp, const char *path, int flags) {
    fs_dirent_t e; uint32_t parent; char leaf[64];
    int vk = virt_kind(path);
    bool found = vk ? false : lookup(lp, path, &e, &parent, leaf);
    int acc = flags & 3;
    int fd = fd_alloc(lp);
    if (fd < 0) return -24;
    lfd_t *f = &lp->fd[fd];
    memset(f, 0, sizeof *f);
    if (vk) {
        if (vk < 4) { f->type = vk == 1 ? FD_NULL : vk == 2 ? FD_ZERO : FD_RAND; return fd; }
        char tb[1024];
        int n = vk == 5 ? proc_text(lp, path, tb, (int)sizeof tb) : virt_text(path, tb);
        f->data = kmalloc(1024); if (!f->data) return -ENOMEM;
        memcpy(f->data, tb, (size_t)n); f->size = (uint64_t)n; f->cap = 1024;
        f->type = FD_FILE; f->ino = 0x7000 + (uint64_t)vk;
        return fd;
    }
    if (acc != 0 || (flags & 0x40)) {                              /* write / create */
        if (found && e.is_dir) return -EISDIR;
        if (!found && !(flags & 0x40)) return -ENOENT;
        if (!leaf[0]) return -EINVAL;
        if (sysprot_denies(parent, leaf)) return -13;               /* EACCES: protected system file */
        f->cap = 4096; f->data = kmalloc(f->cap);
        if (!f->data) return -ENOMEM;
        f->size = 0;
        if (found && !(flags & 0x200)) {                           /* keep old contents */
            if (e.size >= (32u << 20)) { kfree(f->data); f->data = NULL; return -ENOMEM; }
            kfree(f->data);
            f->cap = (uint64_t)e.size + 4096; f->data = kmalloc(f->cap);
            if (!f->data) return -ENOMEM;
            int got = fs_read_file(e.cluster, e.size, f->data, e.size);
            f->size = got > 0 ? (uint64_t)got : 0;
            if (flags & 0x400) f->pos = f->size;
        }
        f->type = FD_WFILE; f->pdir = parent; kstrcpy_n(f->leaf, leaf, sizeof f->leaf);
        return fd;
    }
    if (!found) return -ENOENT;
    if (e.is_dir) {
        f->ents = kmalloc(sizeof(fs_dirent_t) * 128);
        if (!f->ents) return -ENOMEM;
        f->nent = fs_list(e.cluster, f->ents, 128);
        if (f->nent < 0) f->nent = 0;
        f->type = FD_DIR;
        return fd;
    }
    if (e.size > (48u << 20)) return -ENOMEM;
    struct fcache *fc = fc_get(e.cluster, e.size);
    if (!fc) return -ENOMEM;
    f->fc = fc; f->data = fc->data; f->size = fc->size;
    f->type = FD_FILE;
    f->ino = e.cluster;
    return fd;
}

/* ---------------- sockets (AF_INET: TCP stream through the single stack connection, UDP datagrams) ---------------- */
#define EAGAIN_ 11
static bool sa_get(uint64_t va, uint64_t len, uint32_t *ip, uint16_t *port) {
    if (!uok(va, len) || len < 8 || *(const uint16_t *)va != 2) return false;
    const uint8_t *b = (const uint8_t *)va;
    *port = (uint16_t)(b[2] << 8 | b[3]);
    *ip = (uint32_t)b[4] << 24 | (uint32_t)b[5] << 16 | (uint32_t)b[6] << 8 | b[7];
    return true;
}
static bool un_get(lproc_t *lp, uint64_t va, uint64_t len, char *key, int *klen) {   /* sockaddr_un -> registry key (relative paths get the cwd in front) */
    if (!va || len < 3 || len > 110 || !uok(va, len) || *(const uint16_t *)va != 1) return false;
    const char *b = (const char *)va + 2; int n = (int)len - 2;
    if (b[0] == 0) { memcpy(key, b, (size_t)n); *klen = n; return true; }            /* abstract name: exact bytes */
    int l = 0; while (l < n && b[l]) l++;
    if (!l) return false;
    int o = 0;
    if (b[0] != '/') { int cl = (int)kstrlen(lp->cwd); if (cl + 1 + l >= 127) return false; memcpy(key, lp->cwd, (size_t)cl); o = cl; if (!o || key[o - 1] != '/') key[o++] = '/'; }
    if (o + l >= 127) return false;
    memcpy(key + o, b, (size_t)l); *klen = o + l; key[*klen] = 0;
    return true;
}
/* ---- named AF_UNIX datagram sockets (SOCK_DGRAM): bind(path), sendto(path), recvfrom with the sender's name, connect() for a default peer ---- */
static int dg_resolve(lproc_t *lp, uint64_t a, uint64_t alen, usock_t **out) {
    char key[128]; int kl;
    if (!un_get(lp, a, alen, key, &kl)) return -EINVAL;
    if (key[0]) { fs_dirent_t fe; if (!lookup(lp, key, &fe, NULL, NULL)) return -2; }       /* a path must exist on the volume */
    usock_t *t = NULL;
    for (int i = 0; i < 16; i++) if (ureg[i] && ureg[i]->plen == kl && !memcmp(ureg[i]->path, key, (size_t)kl)) t = ureg[i];
    if (!t) return key[0] ? -111 : -2;                                                        /* ECONNREFUSED / ENOENT */
    if (t->uty != 2) return -91;                                                              /* EPROTOTYPE */
    *out = t; return 0;
}
static int64_t dg_send(lproc_t *lp, usock_t *me, usock_t *dst, const void *buf, uint64_t n) {
    if (n > sizeof(((dmsg_t *)0)->data)) return -90;                                          /* EMSGSIZE */
    if (dst->ref - dst->peers <= 0) return -111;                                              /* every descriptor of the receiver is closed */
    if (!dst->dq && !(dst->dq = kzalloc(sizeof(dq_t)))) return -ENOMEM;
    for (;;) {
        dq_t *q = dst->dq;
        if (q->h - q->t < 8) {
            dmsg_t *m = &q->m[q->h % 8];
            m->len = (uint16_t)n; memcpy(m->data, buf, (size_t)n);
            m->flen = me->bound ? (uint8_t)me->plen : 0; if (m->flen) memcpy(m->from, me->path, m->flen);
            q->h++;
            return (int64_t)n;
        }
        if (me->nb) return -11;
        if (sig_wants_handler(lp)) return -4;
        sched_sleep_ms(10);
    }
}
static int64_t dg_recv(lproc_t *lp, usock_t *me, void *buf, uint64_t n, char *from, int *flen) {
    for (;;) {
        dq_t *q = me->dq;
        if (q && q->h != q->t) {
            dmsg_t *m = &q->m[q->t % 8];
            uint64_t k = m->len < n ? m->len : n;                                             /* a short buffer cuts the datagram */
            memcpy(buf, m->data, (size_t)k);
            if (flen) { *flen = m->flen; if (from) memcpy(from, m->from, m->flen); }
            q->t++;
            return (int64_t)k;
        }
        if (me->nb) return -11;
        if (sig_wants_handler(lp)) return -4;
        sched_sleep_ms(10);
    }
}
static void dg_putaddr(uint64_t a, uint64_t lenp, const char *from, int flen) {              /* sockaddr_un of the sender (family only when it was not bound) */
    if (!a || !lenp || !uok(lenp, 4)) return;
    uint32_t cap = *(uint32_t *)lenp, need = flen ? 2 + (uint32_t)flen + (from[0] ? 1 : 0) : 0;      /* an unbound sender has no address (length 0) */
    if (need && cap >= 2 && uok(a, cap < need ? cap : need)) {
        *(uint16_t *)a = 1;
        for (uint32_t i = 0; i + 2 < cap && i + 2 < need; i++) ((char *)a)[2 + i] = (int)i < flen ? from[i] : 0;
    }
    *(uint32_t *)lenp = need;
}
static void sa_put(uint64_t va, uint64_t lenp, uint32_t ip, uint16_t port) {
    if (va && lenp && uok(lenp, 4) && uok(va, 16)) {
        uint8_t *b = (uint8_t *)va;
        memset(b, 0, 16);
        *(uint16_t *)b = 2; b[2] = (uint8_t)(port >> 8); b[3] = (uint8_t)port;
        b[4] = (uint8_t)(ip >> 24); b[5] = (uint8_t)(ip >> 16); b[6] = (uint8_t)(ip >> 8); b[7] = (uint8_t)ip;
        *(uint32_t *)lenp = 16;
    }
}
static lsock_t *get_sock(lproc_t *lp, int fd) {
    if (fd < 0 || fd >= MAXFD || lp->fd[fd].type != FD_SOCK) return NULL;
    return lp->fd[fd].sk;
}

static int64_t sock_send(lproc_t *lp, lsock_t *sk, uint64_t buf, uint64_t n, uint32_t ip, uint16_t port, bool has_addr) { (void)lp;
    if (!uok(buf, n)) return -EFAULT;
    if (!net.bound) return -101;                                    /* ENETUNREACH */
    if (sk->type == 2) {
        if (!has_addr) { if (!sk->connected) return -89; ip = sk->rip; port = sk->rport; }       /* EDESTADDRREQ */
        if (n > 1472) return -90;                                   /* EMSGSIZE */
        return udp_sock_send(sk->udp, ip, port, (const void *)buf, n) ? (int64_t)n : -101;
    }
    if (!sk->owns || sk->shut_wr) return sk->owns ? -32 : -107;     /* EPIPE / ENOTCONN */
    uint64_t sent = 0;
    while (sent < n) {
        uint64_t c = n - sent > 8192 ? 8192 : n - sent;
        int k = tcp_hsend(sk->th, (const void *)(buf + sent), (int)c);
        if (k < 0) return sent ? (int64_t)sent : -32;
        sent += c;
    }
    return (int64_t)n;
}

static int64_t sock_recv(lproc_t *lp, lsock_t *sk, uint64_t buf, uint64_t n, int flags, uint64_t sa, uint64_t salen) {
    if (!uok(buf, n)) return -EFAULT;
    bool nb = sk->nb || (flags & 0x40);
    uint64_t waited = 0;
    for (;;) {
        net_poll();
        if (sk->type == 2) {
            uint32_t ip; uint16_t port;
            int got = udp_sock_recv(sk->udp, (void *)buf, (int)(n > 1472 ? 1472 : n), &ip, &port, !(flags & 2));
            if (got >= 0) { sa_put(sa, salen, ip, port); return (flags & 0x20) ? got : (got < (int)n ? got : (int64_t)n); }
        } else {
            if (!sk->owns) return -107;
            if (tcp_hready(sk->th) & 1) {
                int k = tcp_hrecv(sk->th, (void *)buf, (int)(n > 65536 ? 65536 : n), 0);
                if (k > 0) { sa_put(sa, salen, sk->rip, sk->rport); return k; }
            } else if (tcp_hready(sk->th) & 2) {
                int k = tcp_hrecv(sk->th, (void *)buf, 1, 0);
                return k == -2 ? -104 : 0;                          /* ECONNRESET / EOF */
            }
        }
        if (nb) return -EAGAIN_;
        if (sig_wants_handler(lp)) return -4;
        sched_sleep_ms(2);
        waited += 2;
    }
}

/* poll readiness of one descriptor: returns POLLIN(1) | POLLOUT(4) | POLLERR(8) | POLLHUP(0x10) | POLLNVAL(0x20) bits */
static int fd_ready(lproc_t *lp, int fd) {
    if (fd < 0 || fd >= MAXFD || !lp->fd[fd].type) return 0x20;
    lfd_t *f = &lp->fd[fd];
    switch (f->type) {
    case FD_IN: return (lp->tty->it != lp->tty->ih || lp->tty->eof) ? 1 : 0;
    case FD_OUT: return 4;
    case FD_USOCK: return f->us->uty == 2 ? (((f->us->dq && f->us->dq->h != f->us->dq->t) ? 1 : 0) | 4) : f->us->listening ? (f->us->nbl ? 1 : 0) : 4;
    case FD_UPAIR: {
        upair_t *u = f->up; int me = f->side, pe = 1 - me;
        bool peer_gone = u->open[pe] <= 0 || u->wshut[pe];
        return (u->ch[pe].h != u->ch[pe].t ? 1 : 0) | (peer_gone ? 0x10 : 0) |
               (u->ch[me].h - u->ch[me].t < sizeof u->ch[me].buf ? 4 : 0) | (u->open[pe] <= 0 ? 8 : 0);
    }
    case FD_PIPE_R: return (f->pipe->h != f->pipe->t ? 1 : 0) | (f->pipe->writers <= 0 ? 0x10 : 0);
    case FD_PIPE_W: return (f->pipe->h - f->pipe->t < sizeof f->pipe->buf ? 4 : 0) | (f->pipe->readers <= 0 ? 8 : 0);
    case FD_SOCK: {
        lsock_t *sk = f->sk;
        if (sk->type == 2) return (udp_sock_pending(sk->udp) > 0 ? 1 : 0) | 4;
        if (sk->listening) return tcp_lready(sk->lh) ? 1 : 0;
        if (!sk->owns) return 4 | 0x10;
        int t = tcp_hready(sk->th);
        return ((t & 1) ? 1 : 0) | ((t & 2) ? 0x11 : 0) | (sk->shut_wr ? 0 : 4);
    }
    default: return 5;
    }
}

/* poll/ppoll/select core: waits until something is ready, the timeout ends or a signal arrives */
static int64_t wait_ready(lproc_t *lp, int64_t timeout_ms, int (*scan)(lproc_t *, void *), void *ctx) {
    uint64_t end = timeout_ms < 0 ? 0 : ticks + (uint64_t)timeout_ms / 10 + (timeout_ms % 10 ? 1 : 0);
    for (;;) {
        net_poll();
        int n = scan(lp, ctx);
        if (n) return n;
        if (timeout_ms >= 0 && ticks >= end) return 0;
        if (sig_wants_handler(lp)) return -4;
        sched_sleep_ms(2);
    }
}
static int scan_poll(lproc_t *lp, void *ctx) {
    struct { uint8_t *p; uint64_t n; } *c = ctx;
    int cnt = 0;
    for (uint64_t i = 0; i < c->n; i++) {
        int fd = *(int *)(c->p + 8 * i);
        uint16_t ev = *(uint16_t *)(c->p + 8 * i + 4), rv = 0;
        if (fd >= 0) {
            int r = fd_ready(lp, fd);
            rv = (uint16_t)((r & (ev | 0x38)) );
        }
        *(uint16_t *)(c->p + 8 * i + 6) = rv;
        if (rv) cnt++;
    }
    return cnt;
}
static int scan_select(lproc_t *lp, void *ctx) {
    struct { int nfds; uint64_t *in[3]; uint64_t out[3][16]; } *c = ctx;
    int cnt = 0;
    memset(c->out, 0, sizeof c->out);
    for (int fd = 0; fd < c->nfds; fd++) {
        int bit = fd & 63, w = fd >> 6;
        bool want = false;
        for (int k = 0; k < 3; k++) if (c->in[k] && (c->in[k][w] >> bit & 1)) want = true;
        if (!want) continue;
        int r = fd_ready(lp, fd);
        if (c->in[0] && (c->in[0][w] >> bit & 1) && (r & 0x11)) { c->out[0][w] |= 1ULL << bit; cnt++; }
        if (c->in[1] && (c->in[1][w] >> bit & 1) && (r & 4)) { c->out[1][w] |= 1ULL << bit; cnt++; }
        if (c->in[2] && (c->in[2][w] >> bit & 1) && (r & 8)) { c->out[2][w] |= 1ULL << bit; cnt++; }
    }
    return cnt;
}

static uint64_t real_base;                                              /* wall clock = RTC seconds at the first call + HPET time since then */
static uint64_t wall_ms(uint64_t hn) { if (hn) { if (!real_base) real_base = epoch_now() * 1000000000ULL - hn; return (real_base + hn) / 1000000; } return epoch_now() * 1000 + (ticks % 100) * 10; }

/* ---- epoll: level-triggered by default; EPOLLET and EPOLLONESHOT supported. Interest list (32 entries) lives in the epoll fd's data buffer.
 * EPOLLET: report a bit only when it was not set at the previous report/scan (`last`). A read/write/accept syscall on the fd clears the matching
 * bit of `last` (ep_rearm), so data arriving after the program drained the fd is a new edge even if no scan ran in between. Spurious extra
 * reports are possible (a partial read re-arms), missed edges are not. EPOLLONESHOT: after one report the entry is disarmed until EPOLL_CTL_MOD. ---- */
#define EP_MAX 32
#define EP_ET   0x80000000u
#define EP_ONE  0x40000000u
typedef struct { int fd; uint32_t ev; uint64_t data; uint32_t last; uint32_t off; } epent_t;
struct epctx { epent_t *e; uint8_t *out; int max; };
static int scan_epoll(lproc_t *lp, void *ctx) {
    struct epctx *c = ctx;
    int cnt = 0;
    for (int i = 0; i < EP_MAX && cnt < c->max; i++) {
        epent_t *x = &c->e[i];
        if (x->fd < 0 || x->off) continue;
        int r = fd_ready(lp, x->fd);
        if (r & 0x20) continue;                                     /* closed behind our back */
        uint32_t cur = (uint32_t)r & (x->ev | 0x18);                /* POLLIN/OUT bits equal EPOLLIN/OUT; ERR and HUP are always reported */
        uint32_t rv = (x->ev & EP_ET) ? cur & ~x->last : cur;
        if (x->ev & EP_ET) x->last = cur;
        if (!rv) continue;
        uint8_t *o = c->out + (size_t)cnt * 12;                     /* struct epoll_event is packed on x86-64: u32 events, u64 data */
        memcpy(o, &rv, 4); memcpy(o + 4, &x->data, 8);
        if (x->ev & EP_ONE) x->off = 1;
        cnt++;
    }
    return cnt;
}
static void ep_rearm(lproc_t *lp, int fd, uint32_t bit) {
    for (int k = 0; k < MAXFD; k++) {
        if (lp->fd[k].type != FD_EPOLL) continue;
        epent_t *e = (epent_t *)lp->fd[k].data;
        for (int i = 0; i < EP_MAX; i++) if (e[i].fd == fd) e[i].last &= ~bit;
    }
}

static int64_t do_poll(lproc_t *lp, uint64_t fds, uint64_t n, int64_t tmo) {
    if (n > 1024 || !uok(fds, n * 8)) return -EFAULT;
    struct { uint8_t *p; uint64_t n; } c = { (uint8_t *)fds, n };
    return wait_ready(lp, tmo, scan_poll, &c);
}
static int64_t do_select(lproc_t *lp, int nfds, uint64_t rd, uint64_t wr, uint64_t ex, int64_t tmo) {
    if (nfds < 0 || nfds > 1024) return -EINVAL;
    struct { int nfds; uint64_t *in[3]; uint64_t out[3][16]; } c;
    c.nfds = nfds;
    uint64_t sv[3] = { rd, wr, ex };
    for (int k = 0; k < 3; k++) {
        c.in[k] = NULL;
        if (sv[k]) { if (!uok(sv[k], (uint64_t)((nfds + 63) / 64) * 8)) return -EFAULT; c.in[k] = (uint64_t *)sv[k]; }
    }
    /* the caller's masks are overwritten with results: keep a copy to scan against */
    uint64_t copy[3][16];
    for (int k = 0; k < 3; k++) { memset(copy[k], 0, sizeof copy[k]); if (c.in[k]) memcpy(copy[k], c.in[k], (size_t)((nfds + 63) / 64) * 8); c.in[k] = c.in[k] ? copy[k] : NULL; }
    int64_t r = wait_ready(lp, tmo, scan_select, &c);
    for (int k = 0; k < 3; k++) if (sv[k]) memcpy((void *)sv[k], r > 0 ? c.out[k] : (r == 0 ? c.out[k] : copy[k]), (size_t)((nfds + 63) / 64) * 8);
    return r;
}

static int64_t do_read(lproc_t *lp, int fd, uint64_t buf, uint64_t n) {
    if (fd < 0 || fd >= MAXFD) return -EBADF;
    lfd_t *f = &lp->fd[fd];
    if (!uok(buf, n)) return -EFAULT;
    if (f->type == FD_IN) {
        tty_t *t = lp->tty;
        for (;;) {
            if (t->it != t->ih) {
                uint64_t i = 0;
                while (i < n && t->it != t->ih) { ((char *)buf)[i++] = t->in[t->it % sizeof t->in]; t->it++; if (((char *)buf)[i - 1] == '\n') break; }
                return (int64_t)i;
            }
            if (t->eof) { t->eof = false; return 0; }
            if (sig_wants_handler(lp)) return -4;
            sched_sleep_ms(10);
        }
    }
    if (f->type == FD_SOCK) return sock_recv(lp, f->sk, buf, n, 0, 0, 0);
    if (f->type == FD_NULL) return 0;
    if (f->type == FD_ZERO) { memset((void *)buf, 0, n); return (int64_t)n; }
    if (f->type == FD_RAND) { for (uint64_t i = 0; i < n; i++) ((uint8_t *)buf)[i] = (uint8_t)(rng() >> 24); return (int64_t)n; }
    if (f->type == FD_USOCK && f->us->uty == 2) return dg_recv(lp, f->us, (void *)buf, n, NULL, NULL);
    if (f->type == FD_UPAIR) {
        upair_t *u = f->up; int pe = 1 - f->side; pipe_t *p = &u->ch[pe];
        for (;;) {
            if (u->msg && u->mh[pe] != u->mt[pe]) {                     /* one whole message per read, the rest of it is dropped if buf is short */
                uint32_t L = u->ml[pe][u->mt[pe] % 32]; u->mt[pe]++;
                uint64_t i = 0;
                for (uint32_t k = 0; k < L; k++) { uint8_t b = p->buf[p->t % sizeof p->buf]; p->t++; if (i < n) ((uint8_t *)buf)[i++] = b; }
                return (int64_t)i;
            }
            if (!u->msg && p->h != p->t) {
                uint64_t i = 0;
                while (i < n && p->h != p->t) { ((uint8_t *)buf)[i++] = p->buf[p->t % sizeof p->buf]; p->t++; }
                return (int64_t)i;
            }
            if (u->open[pe] <= 0 || u->wshut[pe]) return 0;
            if (u->nb[f->side]) return -11;                              /* EAGAIN */
            if (sig_wants_handler(lp)) return -4;
            sched_sleep_ms(10);
        }
    }
    if (f->type == FD_PIPE_R) {
        pipe_t *p = f->pipe;
        for (;;) {
            if (p->h != p->t) {
                uint64_t i = 0;
                while (i < n && p->h != p->t) { ((uint8_t *)buf)[i++] = p->buf[p->t % sizeof p->buf]; p->t++; }
                return (int64_t)i;
            }
            if (p->writers <= 0) return 0;
            if (sig_wants_handler(lp)) return -4;
            sched_sleep_ms(10);
        }
    }
    if (f->type == FD_FILE || f->type == FD_WFILE) {
        if (f->pos >= f->size) return 0;
        uint64_t c = f->size - f->pos; if (c > n) c = n;
        memcpy((void *)buf, f->data + f->pos, c);
        f->pos += c;
        return (int64_t)c;
    }
    return f->type == FD_DIR ? -EISDIR : -EBADF;
}

static int64_t do_write(lproc_t *lp, int fd, uint64_t buf, uint64_t n) {
    if (fd < 0 || fd >= MAXFD) return -EBADF;
    lfd_t *f = &lp->fd[fd];
    if (!uok(buf, n)) return -EFAULT;
    if (f->type == FD_OUT) { tty_put(lp->tty, (const char *)buf, n); return (int64_t)n; }
    if (f->type == FD_SOCK) return sock_send(lp, f->sk, buf, n, 0, 0, false);
    if (f->type == FD_NULL || f->type == FD_ZERO || f->type == FD_RAND) return (int64_t)n;
    if (f->type == FD_USOCK && f->us->uty == 2) return f->us->peer ? dg_send(lp, f->us, f->us->peer, (const void *)buf, n) : -107;   /* ENOTCONN */
    if (f->type == FD_UPAIR) {
        upair_t *u = f->up; int me = f->side; pipe_t *p = &u->ch[me];
        uint64_t i = 0;
        if (u->wshut[me]) return -32;
        if (u->msg) {                                                   /* a message is queued whole or not at all */
            if (n > 8192) return -90;                                    /* EMSGSIZE */
            for (;;) {
                if (u->open[1 - me] <= 0) return -32;
                if (p->h - p->t + n <= sizeof p->buf && u->mh[me] - u->mt[me] < 32) break;
                if (u->nb[me]) return -11;
                if (sig_wants_handler(lp)) return -4;
                sched_sleep_ms(10);
            }
            for (i = 0; i < n; i++) { p->buf[p->h % sizeof p->buf] = ((const uint8_t *)buf)[i]; p->h++; }
            u->ml[me][u->mh[me] % 32] = (uint16_t)n; u->mh[me]++;
            return (int64_t)n;
        }
        while (i < n) {
            if (u->open[1 - me] <= 0) return i ? (int64_t)i : -32;       /* EPIPE */
            if (p->h - p->t >= sizeof p->buf) {
                if (u->nb[me]) return i ? (int64_t)i : -11;
                if (sig_wants_handler(lp)) return i ? (int64_t)i : -4;
                sched_sleep_ms(10); continue;
            }
            p->buf[p->h % sizeof p->buf] = ((const uint8_t *)buf)[i++];
            p->h++;
        }
        return (int64_t)n;
    }
    if (f->type == FD_PIPE_W) {
        pipe_t *p = f->pipe;
        uint64_t i = 0;
        while (i < n) {
            if (p->readers <= 0) return i ? (int64_t)i : -32;       /* EPIPE */
            if (p->h - p->t >= sizeof p->buf) { sched_sleep_ms(10); continue; }
            p->buf[p->h % sizeof p->buf] = ((const uint8_t *)buf)[i++];
            p->h++;
        }
        return (int64_t)n;
    }
    if (f->type == FD_WFILE) {
        if (f->pos + n > (64u << 20)) return -ENOMEM;
        if (f->pos + n > f->cap) {
            uint64_t nc = f->cap * 2; while (nc < f->pos + n) nc *= 2;
            uint8_t *nd = kmalloc(nc);
            if (!nd) return -ENOMEM;
            memcpy(nd, f->data, f->size);
            kfree(f->data); f->data = nd; f->cap = nc;
        }
        memcpy(f->data + f->pos, (const void *)buf, n);
        f->pos += n;
        if (f->pos > f->size) f->size = f->pos;
        return (int64_t)n;
    }
    return -EBADF;
}

static bool user_str(uint64_t va, char *out, int max) {         /* copy a NUL-terminated user string */
    for (int i = 0; i < max; i++) {
        if (!uok(va + (uint64_t)i, 1)) return false;
        out[i] = ((const char *)va)[i];
        if (!out[i]) return true;
    }
    return false;
}

/* fork: copy the address space and descriptors, child resumes after the syscall with rax = 0 */
static int64_t do_fork(lproc_t *lp, struct regs *r, uint64_t stack) {
    lproc_t *c = kmalloc(sizeof *c);
    if (!c) return -ENOMEM;
    uint64_t pml4 = vmm_clone_space(sched_current_cr3());
    int pi = pml4 ? pt_new(lp->pid, lp->tty) : -1;
    if (!pml4 || pi < 0) { if (pml4) vmm_destroy_space(pml4); kfree(c); return -ENOMEM; }
    memcpy(c, lp, sizeof *c);
    for (int i = 0; i < MAXFD; i++) if (lp->fd[i].type) fd_dup(&c->fd[i], &lp->fd[i]);
    for (int i = 0; i < c->neseg; i++) c->eseg[i].fc->ref++;
    c->pid = ptab[pi].pid; c->ppid = lp->pid; c->root = false;
    struct regs cr = *r;
    cr.rax = 0;
    if (stack) cr.rsp = stack;
    const char *nm = lp->exe; for (const char *p = lp->exe; *p; p++) if (*p == '/') nm = p + 1;
    c->nthreads = 1;
    int id = sched_spawn_fork(nm, c, pml4, &cr, false, 0, 0);
    if (id < 0) {
        for (int i = 0; i < MAXFD; i++) if (c->fd[i].type) fd_close(&c->fd[i]);
        eseg_release(c);
        ptab[pi].state = 0; vmm_destroy_space(pml4); kfree(c);
        return -EAGAIN;
    }
    ptab[pi].tid = id; ptab[pi].lp = c;
    return c->pid;
}

static int64_t do_wait(lproc_t *lp, int pid, uint64_t status, int opts) {
    for (;;) {
        bool any = false;
        uint64_t fl = irq_save();
        for (int i = 0; i < MAXP; i++) {
            pent_t *p = &ptab[i];
            if (!p->state || p->ppid != lp->pid) continue;
            if (pid > 0 && p->pid != pid) continue;
            any = true;
            if (p->state == 2) {
                int rp = p->pid, st = p->status;
                p->state = 0;
                irq_restore(fl);
                if (status && uok(status, 4)) *(int *)status = st >= 129 ? (st - 128) : ((st & 0xFF) << 8);
                return rp;
            }
        }
        irq_restore(fl);
        if (!any) return -10;                                           /* ECHILD */
        if (opts & 1) return 0;                                         /* WNOHANG */
        if (sig_wants_handler(lp)) return -4;
        sched_sleep_ms(10);
    }
}

static int64_t do_execve(lproc_t *lp, struct regs *r, uint64_t path_va, uint64_t argv_va, uint64_t envp_va);

void lproc_stop(tty_t *t, bool stop) {
    uint64_t fl = irq_save();
    for (int i = 0; i < MAXP; i++)
        if (ptab[i].state == 1 && ptab[i].tty == t && ptab[i].tid >= 0) sched_stop_priv(ptab[i].lp, stop);
    irq_restore(fl);
}

void lproc_kill(tty_t *t) {
    uint64_t fl = irq_save();
    for (int i = 0; i < MAXP; i++)
        if (ptab[i].state && ptab[i].tty == t) {
            if (ptab[i].tid >= 0 && ptab[i].state == 1) { sched_kill_priv(ptab[i].lp, -1); sched_kill(ptab[i].tid); eseg_release(ptab[i].lp); }   /* killed threads never reach do_exit */
            ptab[i].state = 0;
        }
    irq_restore(fl);
}

/* Run a pending handler: the interrupted frame is kept in the kernel, the user stack just gets a return
 * address (the libc restorer, which calls rt_sigreturn) plus zeroed siginfo/ucontext areas. */
static void sig_deliver(lproc_t *lp, struct regs *r) {
    uint64_t m = lp->pending & ~lp->blocked;
    if (!m || lp->nsv >= 4) return;
    for (int s = 1; s < 65; s++) {
        if (!(m >> (s - 1) & 1)) continue;
        lp->pending &= ~(1ULL << (s - 1));
        uint64_t h = lp->sa[s].handler;
        if (h == 1) continue;
        if (h == 0) { if (sig_ignored_by_default(s)) continue; do_exit(lp, 128 + s); }
        uint64_t sp = (r->rsp - 128 - 1152) & ~15ULL;                   /* red zone, info+ucontext, align */
        if (!uok(sp, 1152 + 8) || !uok(sp - 8, 8)) { do_exit(lp, 139); }
        memset((void *)sp, 0, 1152);
        ((int *)sp)[0] = s;                                             /* siginfo.si_signo */
        uint64_t info = sp, uc = sp + 128;
        sp -= 8;
        *(uint64_t *)sp = lp->sa[s].restorer;
        lp->sv[lp->nsv] = *r; lp->svmask[lp->nsv] = lp->blocked; lp->nsv++;
        lp->blocked |= lp->sa[s].mask | ((lp->sa[s].flags & 0x40000000) ? 0 : (1ULL << (s - 1)));
        r->rip = h; r->rsp = sp; r->rdi = (uint64_t)s; r->rsi = info; r->rdx = uc; r->rax = 0;
        return;
    }
}

/* ---------------- threads and futexes ---------------- */
static struct { uint64_t cr3, addr; int tid; volatile bool woken; bool used; } fw[32];

static int futex_wake_addr(uint64_t addr, int n) {
    uint64_t cr3 = sched_current_cr3();
    int c = 0;
    uint64_t fl = irq_save();
    for (int i = 0; i < 32 && c < n; i++)
        if (fw[i].used && !fw[i].woken && fw[i].cr3 == cr3 && fw[i].addr == addr) { fw[i].woken = true; c++; }
    irq_restore(fl);
    return c;
}

static int64_t do_futex(lproc_t *lp, uint64_t uaddr, int op, uint32_t val, uint64_t tmo, uint64_t uaddr2, uint32_t val3) {
    int cmd = op & 0x7F;
    if (!uok(uaddr, 4)) return -EFAULT;
    if (cmd == 0 || cmd == 9) {                                         /* WAIT, WAIT_BITSET */
        int slot = -1;
        uint64_t fl = irq_save();
        if (*(volatile uint32_t *)uaddr != val) { irq_restore(fl); return -EAGAIN; }
        for (int i = 0; i < 32; i++) if (!fw[i].used) { slot = i; break; }
        if (slot < 0) { irq_restore(fl); return -ENOMEM; }
        fw[slot].used = true; fw[slot].woken = false; fw[slot].cr3 = sched_current_cr3(); fw[slot].addr = uaddr; fw[slot].tid = sched_current_id();
        irq_restore(fl);
        int64_t left = -1;
        if (tmo && uok(tmo, 16)) {
            uint64_t ms = ((uint64_t *)tmo)[0] * 1000 + ((uint64_t *)tmo)[1] / 1000000;
            if (cmd == 0) left = (int64_t)ms;                           /* WAIT: relative timeout */
            else {                                                      /* WAIT_BITSET: absolute (CLOCK_MONOTONIC, or REALTIME with op bit 256) */
                uint64_t hn = hpet_mono_ns(), now_ms = hn ? hn / 1000000 : ticks * 10;
                if (op & 256) now_ms = wall_ms(hn);
                left = ms > now_ms ? (int64_t)(ms - now_ms) : 0;
            }
            if (left < 1 && cmd == 0) left = 1;
        }
        uint64_t end = left < 0 ? 0 : ticks + (uint64_t)left / 10 + ((uint64_t)left % 10 ? 1 : 0);   /* deadline in ticks: sleeps may overshoot, a countdown would drift */
        int64_t ret = 0;
        for (int spin = 0; !fw[slot].woken; spin++) {
            if (sig_wants_handler(lp)) { ret = -4; break; }
            if (left >= 0 && ticks >= end) { ret = -110; break; }                       /* ETIMEDOUT */
            if (spin < 20) { schedule(); continue; }
            sched_sleep_ms(10);
        }
        fw[slot].used = false;
        return ret;
    }
    if (cmd == 1 || cmd == 10) return futex_wake_addr(uaddr, (int)val);       /* WAKE, WAKE_BITSET */
    if (cmd == 5) {                                                     /* WAKE_OP */
        if (!uok(uaddr2, 4)) return -EFAULT;
        uint32_t old = *(volatile uint32_t *)uaddr2, arg = (val3 >> 12) & 0xFFF, carg = val3 & 0xFFF;
        int opn = (val3 >> 28) & 7;
        if ((val3 >> 28) & 8) arg = 1u << (arg & 31);
        uint32_t nv = opn == 0 ? arg : opn == 1 ? old + arg : opn == 2 ? old | arg : opn == 3 ? old & ~arg : old ^ arg;
        *(volatile uint32_t *)uaddr2 = nv;
        int n = futex_wake_addr(uaddr, (int)val);
        int c = (val3 >> 24) & 0xF;
        bool hit = c == 0 ? old == carg : c == 1 ? old != carg : c == 2 ? (int32_t)old < (int32_t)carg : c == 3 ? (int32_t)old <= (int32_t)carg
                 : c == 4 ? (int32_t)old > (int32_t)carg : (int32_t)old >= (int32_t)carg;
        if (hit) n += futex_wake_addr(uaddr2, (int)tmo);
        return n;
    }
    if (cmd == 3 || cmd == 4) {                                         /* REQUEUE, CMP_REQUEUE */
        if (cmd == 4 && *(volatile uint32_t *)uaddr != val3) return -EAGAIN;
        int n = futex_wake_addr(uaddr, (int)val), moved = 0;
        uint64_t cr3 = sched_current_cr3();
        uint64_t fl = irq_save();
        for (int i = 0; i < 32 && moved < (int)tmo; i++)
            if (fw[i].used && !fw[i].woken && fw[i].cr3 == cr3 && fw[i].addr == uaddr) { fw[i].addr = uaddr2; moved++; }
        irq_restore(fl);
        return n + moved;
    }
    return -ENOSYS;
}

/* clone(CLONE_THREAD): another thread in the same address space and process state */
static int64_t do_clone_thread(lproc_t *lp, struct regs *r, uint64_t flags, uint64_t stack, uint64_t ptid, uint64_t ctid, uint64_t tls) {
    struct regs cr = *r;
    cr.rax = 0;
    if (stack) cr.rsp = stack;
    const char *nm = lp->exe; for (const char *p = lp->exe; *p; p++) if (*p == '/') nm = p + 1;
    lp->nthreads++;
    uint64_t fl = irq_save();                                           /* tid must be stored before the child can run */
    int id = sched_spawn_fork(nm, lp, sched_current_cr3(), &cr, (flags & 0x80000) != 0, tls, (flags & 0x200000) ? ctid : 0);
    if (id < 0) { irq_restore(fl); lp->nthreads--; return -EAGAIN; }
    if ((flags & 0x100000) && uok(ptid, 4)) *(int *)ptid = id;
    if ((flags & 0x1000000) && uok(ctid, 4)) *(int *)ctid = id;
    irq_restore(fl);
    return id;
}

bool lx_trace = false;
/* ---------------- the syscall table ---------------- */
void lsyscall_c(struct regs *r) {
    lproc_t *lp = sched_priv();
    __asm__ volatile ("sti");
    uint64_t no = r->rax, a0 = r->rdi, a1 = r->rsi, a2 = r->rdx, a3 = r->r10, a4 = r->r8, a5 = r->r9;
        int64_t ret = -ENOSYS;
    char path[200];
    if (!lp) { r->rax = neg(ENOSYS); return; }
    if (no == 0 || no == 17 || no == 19 || no == 43 || no == 45 || no == 47 || no == 288) ep_rearm(lp, (int)a0, 1);   /* EPOLLET: the program drained the fd */
    else if (no == 1 || no == 18 || no == 20 || no == 44 || no == 46) ep_rearm(lp, (int)a0, 4);
    switch (no) {
    case 0:  ret = do_read(lp, (int)a0, a1, a2); break;
    case 1:  ret = do_write(lp, (int)a0, a1, a2); break;
    case 2:  ret = user_str(a0, path, sizeof path) ? do_open(lp, path, (int)a1) : -EFAULT; break;
    case 257: ret = user_str(a1, path, sizeof path) ? do_open(lp, path, (int)a2) : -EFAULT; break;
    case 3:  if (a0 < MAXFD && lp->fd[a0].type) { fd_close(&lp->fd[a0]); ret = 0; } else ret = -EBADF; break;
    case 4: case 6: case 262: case 5: {
        uint64_t st = (no == 4 || no == 6) ? a1 : no == 5 ? a1 : a2;
        if (!uok(st, 144)) { ret = -EFAULT; break; }
        if (no == 5 || (no == 262 && a1 && uok(a1, 1) && *(const char *)a1 == 0 && (a3 & 0x1000))) {
            int fd = (int)a0;
            if (fd < 0 || fd >= MAXFD || !lp->fd[fd].type) { ret = -EBADF; break; }
            stat_fd((uint8_t *)st, &lp->fd[fd]); ret = 0; break;
        }
        uint64_t pp = (no == 262) ? a1 : a0;
        fs_dirent_t e;
        if (!user_str(pp, path, sizeof path)) { ret = -EFAULT; break; }
        { int vk = virt_kind(path); if (vk) { char tb[96]; fill_stat((uint8_t *)st, vk < 4 ? 0020666 : 0100444, vk == 4 ? (uint64_t)virt_text(path, tb) : 0, 0x7000 + (uint64_t)vk); ret = 0; break; } }
        if (lookup(lp, path, &e, NULL, NULL)) { stat_entry((uint8_t *)st, &e); ret = 0; } else ret = -ENOENT;
        break;
    }
    case 8: {                                                           /* lseek */
        if (a0 >= MAXFD) { ret = -EBADF; break; }
        lfd_t *f = &lp->fd[a0];
        if (f->type != FD_FILE && f->type != FD_WFILE) { ret = -29; break; }
        int64_t np = a2 == 0 ? (int64_t)a1 : a2 == 1 ? (int64_t)f->pos + (int64_t)a1 : (int64_t)f->size + (int64_t)a1;
        if (np < 0) { ret = -EINVAL; break; }
        f->pos = (uint64_t)np; ret = np; break;
    }
    case 17: {                                                          /* pread64 */
        if (a0 >= MAXFD || (lp->fd[a0].type != FD_FILE)) { ret = -EBADF; break; }
        lfd_t *f = &lp->fd[a0];
        if (!uok(a1, a2)) { ret = -EFAULT; break; }
        if (a3 >= f->size) { ret = 0; break; }
        uint64_t c = f->size - a3; if (c > a2) c = a2;
        memcpy((void *)a1, f->data + a3, c); ret = (int64_t)c; break;
    }
    case 19: case 20: {                                                 /* readv / writev */
        if (!uok(a1, a2 * 16)) { ret = -EFAULT; break; }
        const uint64_t *iov = (const uint64_t *)a1;
        int64_t tot = 0;
        for (uint64_t i = 0; i < a2; i++) {
            int64_t k = no == 19 ? do_read(lp, (int)a0, iov[2 * i], iov[2 * i + 1]) : do_write(lp, (int)a0, iov[2 * i], iov[2 * i + 1]);
            if (k < 0) { if (!tot) tot = k; break; }
            tot += k;
            if ((uint64_t)k < iov[2 * i + 1]) break;
        }
        ret = tot; break;
    }
    case 213: case 291: {                                               /* epoll_create / epoll_create1 */
        int fd = fd_alloc(lp);
        if (fd < 0) { ret = -24; break; }
        epent_t *e = kmalloc(sizeof(epent_t) * EP_MAX);
        int *rc = kzalloc(sizeof(int));
        if (!e || !rc) { kfree(e); kfree(rc); ret = -ENOMEM; break; }
        memset(e, 0, sizeof(epent_t) * EP_MAX); for (int i = 0; i < EP_MAX; i++) e[i].fd = -1;
        memset(&lp->fd[fd], 0, sizeof lp->fd[fd]);
        lp->fd[fd].type = FD_EPOLL; lp->fd[fd].data = (uint8_t *)e; lp->fd[fd].rc = rc; *rc = 1;
        ret = fd; break;
    }
    case 233: {                                                         /* epoll_ctl(epfd, op, fd, event*) */
        if (a0 >= MAXFD || lp->fd[a0].type != FD_EPOLL) { ret = -EBADF; break; }
        if (a2 >= MAXFD || !lp->fd[a2].type || a2 == a0) { ret = -EBADF; break; }
        epent_t *e = (epent_t *)lp->fd[a0].data;
        int idx = -1, freeslot = -1;
        for (int i = 0; i < EP_MAX; i++) { if (e[i].fd == (int)a2) idx = i; if (e[i].fd < 0 && freeslot < 0) freeslot = i; }
        if (a1 == 2) { if (idx < 0) { ret = -ENOENT; break; } e[idx].fd = -1; ret = 0; break; }
        if (!uok(a3, 12)) { ret = -EFAULT; break; }
        if (a1 == 1) { if (idx >= 0) { ret = -17; break; } if (freeslot < 0) { ret = -28; break; } idx = freeslot; }       /* EEXIST / ENOSPC */
        else if (a1 == 3) { if (idx < 0) { ret = -ENOENT; break; } }
        else { ret = -EINVAL; break; }
        e[idx].fd = (int)a2; memcpy(&e[idx].ev, (const void *)a3, 4); memcpy(&e[idx].data, (const uint8_t *)a3 + 4, 8);
        e[idx].last = 0; e[idx].off = 0;                                /* ADD / MOD re-arm the entry */
        ret = 0; break;
    }
    case 232: case 281: {                                               /* epoll_wait / epoll_pwait(epfd, events*, max, timeout_ms) */
        if (a0 >= MAXFD || lp->fd[a0].type != FD_EPOLL) { ret = -EBADF; break; }
        int mx = (int)a2;
        if (mx <= 0 || !uok(a1, (uint64_t)mx * 12)) { ret = mx <= 0 ? -EINVAL : -EFAULT; break; }
        struct epctx c = { (epent_t *)lp->fd[a0].data, (uint8_t *)a1, mx };
        ret = wait_ready(lp, (int)a3, scan_epoll, &c);
        break;
    }
    case 7: ret = do_poll(lp, a0, a1, (int)a2); break;
    case 271: {                                                         /* ppoll(fds, n, timespec*, sigmask) */
        int64_t t = -1;
        if (a2) { if (!uok(a2, 16)) { ret = -EFAULT; break; } t = (int64_t)(((uint64_t *)a2)[0] * 1000 + ((uint64_t *)a2)[1] / 1000000); }
        ret = do_poll(lp, a0, a1, t); break;
    }
    case 23: case 270: {                                                /* select / pselect6 */
        int64_t t = -1;
        if (a4) {
            if (!uok(a4, 16)) { ret = -EFAULT; break; }
            uint64_t x = ((uint64_t *)a4)[0], y = ((uint64_t *)a4)[1];
            t = (int64_t)(x * 1000 + (no == 23 ? y / 1000 : y / 1000000));
        }
        ret = do_select(lp, (int)a0, a1, a2, a3, t); break;
    }
    case 500: {                                                         /* gui_open(w, h, title) */
        if (!user_str(a2, path, 32)) { ret = -EFAULT; break; }
        path[31] = 0;
        ret = gui_open(lp->pid, (int)a0, (int)a1, path); break;
    }
    case 501: {                                                         /* gui_present(h, pixels, w, hgt) */
        if (!uok(a1, a2 * a3 * 4)) { ret = -EFAULT; break; }
        ret = gui_present((int)a0, lp->pid, (const uint32_t *)a1, (int)a2, (int)a3); break;
    }
    case 502: {                                                         /* gui_event(h, int[4], timeout_ms) */
        if (!uok(a1, 16)) { ret = -EFAULT; break; }
        int tmo = (int)a2;
        int out[4];
        for (;;) {                                                      /* poll in slices so signals still interrupt */
            ret = gui_event((int)a0, lp->pid, out, tmo < 0 || tmo > 50 ? 50 : tmo);
            if (ret != 0 || tmo == 0) break;
            if (tmo > 0) { tmo -= 50; if (tmo <= 0) break; }
            if (sig_wants_handler(lp)) { ret = -4; break; }
        }
        if (ret == 1) memcpy((void *)a1, out, 16);
        break;
    }
    case 503: gui_close((int)a0, lp->pid); ret = 0; break;
    case 41: {                                                          /* socket(domain, type, proto) */
        if (a0 == 1) {                                                  /* AF_UNIX: named sockets (stream semantics, also for SOCK_DGRAM) */
            int uty = (int)(a1 & 0xF);
            if (uty != 1 && uty != 2 && uty != 5) { ret = -94; break; }
            int fd = fd_alloc(lp);
            usock_t *u = fd >= 0 ? kzalloc(sizeof *u) : NULL;
            if (!u) { ret = fd < 0 ? -24 : -ENOMEM; break; }
            u->ref = 1; u->nb = (a1 & 0x800) != 0; u->uty = uty;
            memset(&lp->fd[fd], 0, sizeof lp->fd[fd]);
            lp->fd[fd].type = FD_USOCK; lp->fd[fd].us = u;
            ret = fd; break;
        }
        if (a0 != 2) { ret = -97; break; }                              /* only AF_INET */
        int ty = (int)(a1 & 0xF);
        if (ty != 1 && ty != 2) { ret = -94; break; }
        int fd = fd_alloc(lp);
        if (fd < 0) { ret = -24; break; }
        lsock_t *sk = kzalloc(sizeof *sk);
        if (!sk) { ret = -ENOMEM; break; }
        sk->ref = 1; sk->type = ty; sk->nb = (a1 & 0x800) ? 1 : 0; sk->udp = -1;
        if (ty == 2) { sk->udp = udp_sock_open(0); if (sk->udp < 0) { kfree(sk); ret = -24; break; } }
        memset(&lp->fd[fd], 0, sizeof lp->fd[fd]);
        lp->fd[fd].type = FD_SOCK; lp->fd[fd].sk = sk;
        ret = fd; break;
    }
    case 42: {                                                          /* connect */
        if (a0 < MAXFD && lp->fd[a0].type == FD_USOCK) {
            usock_t *c = lp->fd[a0].us; char key[128]; int kl;
            if (c->uty == 2) {                                          /* datagram: remember the peer, no connection is made */
                usock_t *t; ret = dg_resolve(lp, a1, a2, &t);
                if (ret) break;
                t->ref++; t->peers++; if (c->peer) { c->peer->peers--; us_unref(c->peer); } c->peer = t; ret = 0; break;
            }
            if (!un_get(lp, a1, a2, key, &kl)) { ret = -EINVAL; break; }
            usock_t *srv = NULL;
            for (int i = 0; i < 16; i++) if (ureg[i] && ureg[i]->plen == kl && !memcmp(ureg[i]->path, key, (size_t)kl)) srv = ureg[i];
            if (key[0] != 0) {                                          /* a path must still exist on the volume (unlink removes the name) */
                fs_dirent_t fe;
                if (!lookup(lp, key, &fe, NULL, NULL)) { ret = -2; break; }
                if (!srv) { ret = -111; break; }                        /* file without a live socket behind it: ECONNREFUSED */
            }
            if (!srv) { ret = -2; break; }                              /* ENOENT */
            if (!srv->listening) { ret = -111; break; }                 /* ECONNREFUSED */
            if (srv->nbl >= 8) { ret = (c->nb ? -11 : -111); break; }
            upair_t *u = kzalloc(sizeof *u);
            if (!u) { ret = -ENOMEM; break; }
            u->open[0] = u->open[1] = 1; u->nb[0] = c->nb;
            srv->bl[srv->nbl++] = u;
            memset(&lp->fd[a0], 0, sizeof lp->fd[a0]);                 /* the fd becomes the client end of a connected pair */
            lp->fd[a0].type = FD_UPAIR; lp->fd[a0].up = u; lp->fd[a0].side = 0;
            us_unref(c);
            ret = 0; break;
        }
        if (a0 < MAXFD && lp->fd[a0].type == FD_UPAIR) { ret = -106; break; }   /* EISCONN */
        lsock_t *sk = get_sock(lp, (int)a0);
        uint32_t ip; uint16_t port;
        if (!sk) { ret = -88; break; }
        if (!sa_get(a1, a2, &ip, &port)) { ret = -EINVAL; break; }
        if (sk->type == 2) { sk->rip = ip; sk->rport = port; sk->connected = true; ret = 0; break; }
        if (sk->owns) { ret = -106; break; }                            /* EISCONN */
        if (!net.bound) { ret = -101; break; }
        int th = tcp_open(ip, port, 5000);                              /* up to 3 sockets at the same time */
        if (th < 0) { ret = -111; break; }
        sk->th = th; sk->owns = true; sk->connected = true; sk->rip = ip; sk->rport = port;
        ret = 0; break;
    }
    case 53: {                                                          /* socketpair(domain, type, proto, sv[2]): AF_UNIX, stream semantics */
        if (a0 != 1) { ret = -97; break; }
        int ty = (int)(a1 & 0xF);
        if (ty != 1 && ty != 2 && ty != 5) { ret = -94; break; }
        if (!uok(a3, 8)) { ret = -EFAULT; break; }
        int f0 = fd_alloc(lp);
        if (f0 < 0) { ret = -24; break; }
        lp->fd[f0].type = FD_UPAIR;                                     /* reserve so fd_alloc finds another */
        int f1 = fd_alloc(lp);
        upair_t *u = f1 >= 0 ? kzalloc(sizeof *u) : NULL;
        if (!u) { lp->fd[f0].type = FD_FREE; ret = f1 < 0 ? -24 : -ENOMEM; break; }
        u->open[0] = u->open[1] = 1; u->msg = ty != 1;
        u->nb[0] = u->nb[1] = (a1 & 0x800) != 0;
        memset(&lp->fd[f0], 0, sizeof lp->fd[f0]); memset(&lp->fd[f1], 0, sizeof lp->fd[f1]);
        lp->fd[f0].type = FD_UPAIR; lp->fd[f0].up = u; lp->fd[f0].side = 0;
        lp->fd[f1].type = FD_UPAIR; lp->fd[f1].up = u; lp->fd[f1].side = 1;
        ((int *)a3)[0] = f0; ((int *)a3)[1] = f1; ret = 0; break;
    }
    case 44: {                                                          /* sendto(fd, buf, len, flags, addr, alen) */
        if (a0 < MAXFD && lp->fd[a0].type == FD_USOCK && lp->fd[a0].us->uty == 2) {
            usock_t *me = lp->fd[a0].us, *dst = me->peer;
            if (!uok(a1, a2)) { ret = -EFAULT; break; }
            if (a4) { ret = dg_resolve(lp, a4, a5, &dst); if (ret) break; }
            if (!dst) { ret = -107; break; }
            ret = dg_send(lp, me, dst, (const void *)a1, a2); break;
        }
        if (a0 < MAXFD && lp->fd[a0].type == FD_UPAIR) { ret = do_write(lp, (int)a0, a1, a2); break; }
        lsock_t *sk = get_sock(lp, (int)a0);
        if (!sk) { ret = -88; break; }
        uint32_t ip = 0; uint16_t port = 0;
        bool ha = a4 && sa_get(a4, a5, &ip, &port);
        ret = sock_send(lp, sk, a1, a2, ip, port, ha); break;
    }
    case 45: {                                                          /* recvfrom(fd, buf, len, flags, addr, alenp) */
        if (a0 < MAXFD && lp->fd[a0].type == FD_USOCK && lp->fd[a0].us->uty == 2) {
            usock_t *me = lp->fd[a0].us; char from[128]; int fl = 0;
            if (!uok(a1, a2)) { ret = -EFAULT; break; }
            bool wasnb = me->nb; if (a3 & 0x40) me->nb = true;           /* MSG_DONTWAIT */
            ret = dg_recv(lp, me, (void *)a1, a2, from, &fl); me->nb = wasnb;
            if (ret >= 0) dg_putaddr(a4, a5, from, fl);
            break;
        }
        if (a0 < MAXFD && lp->fd[a0].type == FD_UPAIR) {
            if ((a3 & 0x40) && !(fd_ready(lp, (int)a0) & 0x11)) { ret = -11; break; }       /* MSG_DONTWAIT */
            ret = do_read(lp, (int)a0, a1, a2); break;
        }
        lsock_t *sk = get_sock(lp, (int)a0);
        if (!sk) { ret = -88; break; }
        ret = sock_recv(lp, sk, a1, a2, (int)a3, a4, a5); break;
    }
    case 46: case 47: {                                                 /* sendmsg / recvmsg: first iovec only for recv */
        if (a0 < MAXFD && lp->fd[a0].type == FD_USOCK && lp->fd[a0].us->uty == 2) {
            if (!uok(a1, 56)) { ret = -EFAULT; break; }
            uint64_t *m = (uint64_t *)a1, iov = m[2], niov = m[3];
            if (niov > 16 || !uok(iov, niov * 16)) { ret = -EFAULT; break; }
            const uint64_t *v = (const uint64_t *)iov; usock_t *me = lp->fd[a0].us;
            if (no == 47) {
                char from[128]; int fl = 0; bool wasnb = me->nb; if (a2 & 0x40) me->nb = true;
                ret = niov && uok(v[0], v[1]) ? dg_recv(lp, me, (void *)v[0], v[1], from, &fl) : -EFAULT; me->nb = wasnb;
                if (ret >= 0) { dg_putaddr(m[0], a1 + 8, from, fl); m[5] = 0; m[6] = 0; }
                break;
            }
            usock_t *dst = me->peer;
            if (m[0]) { ret = dg_resolve(lp, m[0], (uint32_t)m[1], &dst); if (ret) break; }
            if (!dst) { ret = -107; break; }
            uint8_t *tmp = kmalloc(2048 + 1); uint64_t tot = 0;
            if (!tmp) { ret = -ENOMEM; break; }
            ret = 0;
            for (uint64_t i = 0; i < niov && !ret; i++) {
                if (!uok(v[2 * i], v[2 * i + 1])) { ret = -EFAULT; break; }
                if (tot + v[2 * i + 1] > 2048) { ret = -90; break; }
                memcpy(tmp + tot, (const void *)v[2 * i], v[2 * i + 1]); tot += v[2 * i + 1];
            }
            if (!ret) ret = dg_send(lp, me, dst, tmp, tot);
            kfree(tmp); break;
        }
        if (a0 < MAXFD && lp->fd[a0].type == FD_UPAIR) {
            if (!uok(a1, 56)) { ret = -EFAULT; break; }
            uint64_t *m = (uint64_t *)a1, iov = m[2], niov = m[3];
            if (!uok(iov, niov * 16)) { ret = -EFAULT; break; }
            const uint64_t *v = (const uint64_t *)iov;
            upair_t *up = lp->fd[a0].up; int sd = lp->fd[a0].side;
            if (no == 47) {
                ret = niov ? do_read(lp, (int)a0, v[0], v[1]) : 0;
                if (ret < 0) break;
                uint64_t cap = m[5], cb = m[4]; m[5] = 0; m[6] = 0;
                pipe_t *rp = &up->ch[1 - sd]; int got = 0, fds[8];
                while (up->npf[1 - sd] > 0 && up->po[1 - sd][0] < rp->t) {      /* files sent with bytes that have now been read */
                    lfd_t *h = (lfd_t *)up->pf[1 - sd][0];
                    int nfd = (cb && cap >= 16 + 4 * (uint64_t)(got + 1) && uok(cb, cap)) ? fd_alloc(lp) : -1;
                    if (nfd >= 0) { lp->fd[nfd] = *h; fds[got++] = nfd; kfree(h); }
                    else { fd_close(h); kfree(h); m[6] |= 8; }                 /* MSG_CTRUNC: no room, the file is closed */
                    int *n = &up->npf[1 - sd];
                    for (int i = 1; i < *n; i++) { up->pf[1 - sd][i - 1] = up->pf[1 - sd][i]; up->po[1 - sd][i - 1] = up->po[1 - sd][i]; }
                    (*n)--;
                }
                if (got) {
                    uint64_t *ch = (uint64_t *)cb; ch[0] = 16 + 4 * (uint64_t)got; ((int *)cb)[2] = 1; ((int *)cb)[3] = 1;
                    for (int i = 0; i < got; i++) ((int *)cb)[4 + i] = fds[i];
                    m[5] = (16 + 4 * (uint64_t)got + 7) & ~7ULL;
                }
                break;
            }
            if (m[5] >= 16 && m[4] && uok(m[4], m[5]) && niov && v[1] > 0) {     /* SCM_RIGHTS in the control data */
                uint64_t off = 0;
                while (off + 16 <= m[5]) {
                    uint64_t clen = *(uint64_t *)(m[4] + off); int lv = ((int *)(m[4] + off))[2], ty = ((int *)(m[4] + off))[3];
                    if (clen < 16 || off + clen > m[5]) break;
                    if (lv == 1 && ty == 1) for (uint64_t k = 0; k < (clen - 16) / 4; k++) {
                        int sfd = ((int *)(m[4] + off + 16))[k];
                        if (sfd < 0 || sfd >= MAXFD || !lp->fd[sfd].type) { ret = -EBADF; break; }
                        if (up->npf[sd] >= 8) { ret = -11; break; }
                        lfd_t *h = kzalloc(sizeof *h);
                        if (!h) { ret = -ENOMEM; break; }
                        fd_dup(h, &lp->fd[sfd]);
                        up->pf[sd][up->npf[sd]] = h; up->po[sd][up->npf[sd]] = up->ch[sd].h; up->npf[sd]++;
                    }
                    if (ret != -ENOSYS) break;
                    off += (clen + 7) & ~7ULL;
                }
                if (ret != -ENOSYS) break;
            }
            int64_t tot = 0;
            for (uint64_t i = 0; i < niov; i++) { int64_t k = do_write(lp, (int)a0, v[2 * i], v[2 * i + 1]); if (k < 0) { if (!tot) tot = k; break; } tot += k; }
            ret = tot; break;
        }
        lsock_t *sk = get_sock(lp, (int)a0);
        if (!sk) { ret = -88; break; }
        if (!uok(a1, 56)) { ret = -EFAULT; break; }
        uint64_t *m = (uint64_t *)a1, name = m[0], iov = m[2], niov = m[3];
        if (!uok(iov, niov * 16)) { ret = -EFAULT; break; }
        const uint64_t *v = (const uint64_t *)iov;
        if (no == 47) { ret = niov ? sock_recv(lp, sk, v[0], v[1], (int)a2, 0, 0) : 0; if (ret >= 0) m[5] = 0; break; }
        uint32_t ip = 0; uint16_t port = 0;
        bool ha = name && sa_get(name, (uint32_t)m[1], &ip, &port);
        int64_t tot = 0;
        for (uint64_t i = 0; i < niov; i++) { int64_t k = sock_send(lp, sk, v[2 * i], v[2 * i + 1], ip, port, ha); if (k < 0) { if (!tot) tot = k; break; } tot += k; }
        ret = tot; break;
    }
    case 307: {                                                         /* sendmmsg(fd, msgvec, vlen, flags): one datagram per entry */
        lsock_t *sk = get_sock(lp, (int)a0);
        if (!sk) { ret = -88; break; }
        if (!uok(a1, a2 * 64)) { ret = -EFAULT; break; }
        int done = 0;
        for (uint64_t k = 0; k < a2; k++) {
            uint64_t *m = (uint64_t *)(a1 + k * 64);
            uint64_t iov = m[2], niov = m[3];
            if (!niov || !uok(iov, niov * 16)) break;
            const uint64_t *v = (const uint64_t *)iov;
            uint32_t ip = 0; uint16_t port = 0;
            bool ha = m[0] && sa_get(m[0], (uint32_t)m[1], &ip, &port);
            int64_t r2 = sock_send(lp, sk, v[0], v[1], ip, port, ha);
            if (r2 < 0) { if (!done) done = (int)r2; break; }
            *(uint32_t *)(a1 + k * 64 + 56) = (uint32_t)r2;
            done++;
        }
        ret = done; break;
    }
    case 48: {                                                          /* shutdown */
        if (a0 < MAXFD && lp->fd[a0].type == FD_UPAIR) { if (a1 == 1 || a1 == 2) lp->fd[a0].up->wshut[lp->fd[a0].side] = true; ret = 0; break; }
        lsock_t *sk = get_sock(lp, (int)a0);
        if (!sk) { ret = -88; break; }
        if (a1 == 1 || a1 == 2) sk->shut_wr = true;
        ret = 0; break;
    }
    case 49: {                                                          /* bind: UDP only gets a real port; AF_UNIX registers a name */
        if (a0 < MAXFD && lp->fd[a0].type == FD_USOCK) {
            usock_t *u = lp->fd[a0].us; char key[128]; int kl;
            if (u->bound) { ret = -EINVAL; break; }
            if (!un_get(lp, a1, a2, key, &kl)) { ret = -EINVAL; break; }
            bool isfile = key[0] != 0;                                   /* a path (not an abstract name): needs a file on the volume */
            fs_dirent_t fe; uint32_t fparent = 0; char fleaf[64];
            bool fexists = isfile && lookup(lp, key, &fe, &fparent, fleaf);
            if (isfile && (fexists || !fleaf[0])) { ret = fexists ? -98 : -2; break; }   /* EADDRINUSE: the file exists / ENOENT: no such directory */
            int slot = -1;
            for (int i = 0; i < 16; i++) {
                if (ureg[i] && ureg[i]->plen == kl && !memcmp(ureg[i]->path, key, (size_t)kl)) {
                    if (isfile) { ureg[i]->plen = 0; ureg[i] = NULL; }    /* its file was unlinked: the name is free again, old connections keep working */
                    else { slot = -2; break; }
                }
                if (!ureg[i] && slot == -1) slot = i;
            }
            if (slot == -2) { ret = -98; break; }                       /* EADDRINUSE */
            if (slot < 0) { ret = -ENOMEM; break; }
            if (isfile && !fs_write_file(fparent, fleaf, SOCKMAGIC, 8)) { ret = sysprot_last_denied() ? -13 : -EINVAL; break; }
            memcpy(u->path, key, (size_t)kl); u->plen = kl; u->bound = true; ureg[slot] = u;
            ret = 0; break;
        }
        lsock_t *sk = get_sock(lp, (int)a0);
        uint32_t ip; uint16_t port;
        if (!sk) { ret = -88; break; }
        if (!sa_get(a1, a2, &ip, &port)) { ret = -EINVAL; break; }
        if (sk->type == 2 && port) { udp_sock_close(sk->udp); sk->udp = udp_sock_open(port); if (sk->udp < 0) { ret = -98; break; } }
        if (sk->type == 1) sk->bport = port;
        ret = 0; break;
    }
    case 50: {                                                          /* listen(fd, backlog): TCP server socket, or a bound AF_UNIX socket */
        if (a0 < MAXFD && lp->fd[a0].type == FD_USOCK) { usock_t *u = lp->fd[a0].us; if (u->uty == 2) { ret = -95; break; } if (!u->bound) { ret = -98; break; } u->listening = true; ret = 0; break; }
        lsock_t *sk = get_sock(lp, (int)a0);
        if (!sk) { ret = -88; break; }
        if (sk->type != 1 || sk->owns) { ret = -95; break; }
        if (sk->listening) { ret = 0; break; }
        if (!sk->bport) sk->bport = (uint16_t)(49152 + (ticks & 0x3FFF));
        sk->lh = tcp_listen(sk->bport);
        if (sk->lh < 0) { ret = -98; break; }                          /* EADDRINUSE */
        sk->listening = true;
        ret = 0; break;
    }
    case 43: case 288: {                                                /* accept(fd, addr, addrlen) / accept4(.., flags) */
        if (a0 < MAXFD && lp->fd[a0].type == FD_USOCK) {
            usock_t *u = lp->fd[a0].us;
            if (!u->listening) { ret = -EINVAL; break; }
            for (;;) {
                if (u->nbl) {
                    int fd = fd_alloc(lp);
                    if (fd < 0) { ret = -24; break; }
                    upair_t *c = u->bl[0];
                    for (int i = 1; i < u->nbl; i++) u->bl[i - 1] = u->bl[i];
                    u->nbl--;
                    c->nb[1] = (no == 288 && (a3 & 0x800)) != 0;
                    memset(&lp->fd[fd], 0, sizeof lp->fd[fd]);
                    lp->fd[fd].type = FD_UPAIR; lp->fd[fd].up = c; lp->fd[fd].side = 1;
                    if (a1 && a2 && uok(a2, 4) && uok(a1, 2)) { *(uint16_t *)a1 = 1; *(uint32_t *)a2 = 2; }
                    ret = fd; break;
                }
                if (u->nb) { ret = -EAGAIN_; break; }
                if (sig_wants_handler(lp)) { ret = -4; break; }
                sched_sleep_ms(2);
            }
            break;
        }
        lsock_t *sk = get_sock(lp, (int)a0);
        if (!sk) { ret = -88; break; }
        if (!sk->listening) { ret = -EINVAL; break; }
        for (;;) {
            net_poll();
            uint32_t ip; uint16_t port;
            int h = tcp_accept(sk->lh, &ip, &port, 0);
            if (h >= 0) {
                int fd = fd_alloc(lp);
                lsock_t *ns = fd >= 0 ? kzalloc(sizeof *ns) : NULL;
                if (!ns) { tcp_hclose(h); ret = fd < 0 ? -24 : -ENOMEM; break; }
                ns->ref = 1; ns->type = 1; ns->udp = -1; ns->th = h; ns->owns = true; ns->connected = true; ns->rip = ip; ns->rport = port;
                ns->nb = (no == 288 && (a3 & 0x800)) ? 1 : 0;
                memset(&lp->fd[fd], 0, sizeof lp->fd[fd]);
                lp->fd[fd].type = FD_SOCK; lp->fd[fd].sk = ns;
                sa_put(a1, a2, ip, port);
                ret = fd; break;
            }
            if (sk->nb) { ret = -EAGAIN_; break; }
            if (sig_wants_handler(lp)) { ret = -4; break; }
            sched_sleep_ms(2);
        }
        break;
    }
    case 51: case 52: {                                                 /* getsockname, getpeername */
        if (a0 < MAXFD && lp->fd[a0].type == FD_USOCK) {
            usock_t *u = lp->fd[a0].us;
            if (no == 52) { ret = -107; break; }                        /* not connected */
            if (a1 && a2 && uok(a2, 4)) {
                uint32_t cap = *(uint32_t *)a2, need = 2 + (u->bound ? (uint32_t)u->plen + (u->path[0] ? 1 : 0) : 0);
                if (uok(a1, cap < need ? cap : need) && cap >= 2) {
                    *(uint16_t *)a1 = 1;
                    for (uint32_t i = 0; i + 2 < cap && i + 2 < need; i++) ((char *)a1)[2 + i] = i < (uint32_t)u->plen ? u->path[i] : 0;
                    *(uint32_t *)a2 = need;
                }
            }
            ret = 0; break;
        }
        if (a0 < MAXFD && lp->fd[a0].type == FD_UPAIR) {                /* unnamed AF_UNIX socket: sockaddr_un with no path */
            if (a1 && a2 && uok(a2, 4) && uok(a1, 2)) { *(uint16_t *)a1 = 1; *(uint32_t *)a2 = 2; }
            ret = 0; break;
        }
        lsock_t *sk = get_sock(lp, (int)a0);
        if (!sk) { ret = -88; break; }
        if (no == 52) { if (!sk->connected) { ret = -107; break; } sa_put(a1, a2, sk->rip, sk->rport); }
        else sa_put(a1, a2, net.ip, sk->type == 2 ? udp_sock_port(sk->udp) : (sk->owns ? tcp_hport(sk->th) : sk->bport));
        ret = 0; break;
    }
    case 54: ret = (get_sock(lp, (int)a0) || (a0 < MAXFD && (lp->fd[a0].type == FD_UPAIR || lp->fd[a0].type == FD_USOCK))) ? 0 : -88; break;              /* setsockopt: accepted, ignored */
    case 55: {                                                          /* getsockopt: everything reads as 0 (SO_ERROR = no error) */
        if (!get_sock(lp, (int)a0) && !(a0 < MAXFD && (lp->fd[a0].type == FD_UPAIR || lp->fd[a0].type == FD_USOCK))) { ret = -88; break; }
        if (a3 && a4 && uok(a4, 4) && uok(a3, 4)) { *(int *)a3 = (a1 == 1 && a2 == 3) ? (a0 < MAXFD && lp->fd[a0].type == FD_UPAIR ? 1 : 65536) : 0; *(uint32_t *)a4 = 4; }
        ret = 0; break;
    }
    case 9: {                                                           /* mmap(addr, len, prot, flags, fd, off) */
        uint64_t len = (a1 + 0xFFF) & ~0xFFFULL;
        if (!len) { ret = -EINVAL; break; }
        bool fixed = (a3 & 0x10) && a0, anon = (a3 & 0x20) != 0;
        uint64_t va;
        if (fixed) va = a0 & ~0xFFFULL; else { va = lp->mmap_next; lp->mmap_next += len + 0x1000; }
        if (va + len >= USER_TOP || va + len < va) { ret = -ENOMEM; break; }
        if (!fixed && a2 == 0 && anon) { ret = (int64_t)va; break; }     /* PROT_NONE reservation: address space only, pages come with mprotect */
        if (!fixed && anon && lazy_add(lp, va, va + len)) { ret = (int64_t)va; break; }   /* demand-paged: frames arrive on first touch */
        uint64_t cr3 = sched_current_cr3();
        bool ok = true;
        for (uint64_t o = 0; ok && o < len; o += 4096) ok = map_page(cr3, va + o);
        if (!ok) { ret = -ENOMEM; break; }
        memset((void *)va, 0, len);                                      /* a fixed mapping replaces whatever was there */
        if (!anon && (int64_t)a4 >= 0 && a4 < MAXFD && (lp->fd[a4].type == FD_FILE || lp->fd[a4].type == FD_WFILE)) {   /* file-backed: copy */
            lfd_t *f = &lp->fd[a4];
            uint64_t off = a5;
            if (off < f->size) { uint64_t c = f->size - off; if (c > len) c = len; memcpy((void *)va, f->data + off, c); }
        }
        ret = (int64_t)va; break;
    }
    case 10: {                                                          /* mprotect: pages of a reserved range appear when it becomes accessible */
        if (a2 & 7) {
            uint64_t s0 = a0 & ~0xFFFULL, e0 = (a0 + a1 + 0xFFF) & ~0xFFFULL, cr3 = sched_current_cr3();
            bool ok = e0 < USER_TOP;
            for (uint64_t o = s0; ok && o < e0; o += 4096) ok = map_page(cr3, o);
            if (!ok) { ret = -ENOMEM; break; }
        }
        ret = 0; break;
    }
    case 28: case 131: case 273: case 24: case 157: ret = 0; break;
    case 13: {                                                          /* rt_sigaction(sig, act, oact, size) */
        if (a0 < 1 || a0 > 64 || a0 == 9 || a0 == 19) { ret = -EINVAL; break; }
        if (a2) { if (!uok(a2, 32)) { ret = -EFAULT; break; }
            uint64_t *o = (uint64_t *)a2; o[0] = lp->sa[a0].handler; o[1] = lp->sa[a0].flags; o[2] = lp->sa[a0].restorer; o[3] = lp->sa[a0].mask; }
        if (a1) { if (!uok(a1, 32)) { ret = -EFAULT; break; }
            const uint64_t *n = (const uint64_t *)a1;
            lp->sa[a0].handler = n[0]; lp->sa[a0].flags = n[1]; lp->sa[a0].restorer = n[2]; lp->sa[a0].mask = n[3]; }
        ret = 0; break;
    }
    case 14: {                                                          /* rt_sigprocmask(how, set, oset, size) */
        if (a2) { if (!uok(a2, 8)) { ret = -EFAULT; break; } *(uint64_t *)a2 = lp->blocked; }
        if (a1) {
            if (!uok(a1, 8)) { ret = -EFAULT; break; }
            uint64_t m = *(const uint64_t *)a1 & ~((1ULL << 8) | (1ULL << 18));       /* KILL, STOP cannot be blocked */
            if (a0 == 0) lp->blocked |= m; else if (a0 == 1) lp->blocked &= ~m; else lp->blocked = m;
        }
        ret = 0; break;
    }
    case 15:                                                            /* rt_sigreturn */
        if (lp->nsv > 0) { lp->nsv--; *r = lp->sv[lp->nsv]; lp->blocked = lp->svmask[lp->nsv]; ret = (int64_t)r->rax; }
        break;
    case 34: {                                                          /* pause */
        while (!sig_wants_handler(lp)) sched_sleep_ms(10);
        ret = -4; break;
    }

    case 99: {                                                          /* sysinfo: free, uptime, htop-style tools */
        if (!uok(a0, 112)) { ret = -EFAULT; break; }
        uint64_t *si = (uint64_t *)a0;
        memset(si, 0, 112);
        si[0] = ticks / 100;
        si[4] = mem_total_kb() * 1024; si[5] = mem_free_kb() * 1024;                 /* totalram, freeram (mem_unit = 1) */
        *(uint16_t *)((uint8_t *)si + 80) = 1;                                       /* procs */
        *(uint32_t *)((uint8_t *)si + 104) = 1;                                      /* mem_unit */
        ret = 0;
        break;
    }
    case 140: {                                                         /* getpriority: kernel value is 20 - nice */
        int pr = sched_get_pri();
        ret = 20 - (pr > 0 ? -5 : pr < 0 ? 10 : 0);
        break;
    }
    case 141: {                                                         /* setpriority(which, who, nice): low / normal / high only */
        int nice = (int)a2, pr = nice >= 5 ? -1 : nice <= -5 ? 1 : 0;
        if (a1 == 0 || (int)a1 == lp->pid) { sched_set_pri_priv(lp, pr); ret = 0; break; }
        ret = -3;                                                       /* ESRCH unless another process of ours has that pid */
        for (int i = 0; i < MAXP; i++) if (ptab[i].state == 1 && ptab[i].pid == (int)a1) { sched_set_pri_priv(ptab[i].lp, pr); ret = 0; break; }
        break;
    }

    case 11: {                                                          /* munmap: pages of the mmap area are freed at once */
        uint64_t s0 = a0 & ~0xFFFULL, e0 = (a0 + a1 + 0xFFF) & ~0xFFFULL, cr3 = sched_current_cr3();
        if ((a0 & 0xFFF) || !a1 || e0 < s0) { ret = -EINVAL; break; }
        if (s0 >= MMAP_BASE && e0 <= USER_TOP) {
            lazy_remove(lp, s0, e0);
            for (uint64_t o = s0; o < e0; o += 4096) vmm_unmap(cr3, o);
            if (e0 + 0x1000 == lp->mmap_next) lp->mmap_next = s0;           /* top of the bump area: reuse the address space */
        }
        ret = 0; break;
    }
    case 25: {                                                          /* mremap(old, oldlen, newlen, flags): grow by moving, shrink in place */
        uint64_t ol = (a1 + 0xFFF) & ~0xFFFULL, nl = (a2 + 0xFFF) & ~0xFFFULL, cr3 = sched_current_cr3();
        if ((a0 & 0xFFF) || !nl || a0 < MMAP_BASE) { ret = -EINVAL; break; }
        if (nl <= ol) { lazy_remove(lp, a0 + nl, a0 + ol); for (uint64_t o = nl; o < ol; o += 4096) vmm_unmap(cr3, a0 + o); ret = (int64_t)a0; break; }
        if (!(a3 & 1)) { ret = -ENOMEM; break; }                       /* MREMAP_MAYMOVE not given */
        uint64_t va = lp->mmap_next;
        if (va + nl >= USER_TOP) { ret = -ENOMEM; break; }
        lp->mmap_next += nl + 0x1000;
        bool ok = true;
        for (uint64_t o = 0; ok && o < nl; o += 4096) ok = map_page(cr3, va + o);
        if (!ok) { ret = -ENOMEM; break; }
        memset((void *)va, 0, nl);
        memcpy((void *)va, (const void *)a0, ol);
        lazy_remove(lp, a0, a0 + ol);
        for (uint64_t o = 0; o < ol; o += 4096) vmm_unmap(cr3, a0 + o);
        ret = (int64_t)va; break;
    }
    case 109: case 112: ret = 0; break;                                 /* setpgid, setsid */
    case 111: case 121: case 124: ret = lp->pid; break;                 /* getpgrp, getpgid, getsid */
    case 40: {                                                          /* sendfile(out, in, off*, count) */
        if (a0 >= MAXFD || a1 >= MAXFD || (lp->fd[a1].type != FD_FILE && lp->fd[a1].type != FD_WFILE)) { ret = -EBADF; break; }
        lfd_t *in = &lp->fd[a1], *ou = &lp->fd[a0];
        uint64_t pos = in->pos;
        if (a2) { if (!uok(a2, 8)) { ret = -EFAULT; break; } pos = *(uint64_t *)a2; }
        uint64_t n = pos >= in->size ? 0 : in->size - pos;
        if (n > a3) n = a3;
        const uint8_t *src = in->data + pos;
        int64_t done = 0;
        if (ou->type == FD_OUT) { tty_put(lp->tty, (const char *)src, n); done = (int64_t)n; }
        else if (ou->type == FD_NULL) done = (int64_t)n;
        else if (ou->type == FD_PIPE_W) {
            pipe_t *p = ou->pipe;
            while ((uint64_t)done < n) {
                if (p->readers <= 0) { if (!done) done = -32; break; }
                if (p->h - p->t >= sizeof p->buf) { sched_sleep_ms(10); continue; }
                p->buf[p->h % sizeof p->buf] = src[done++]; p->h++;
            }
        } else if (ou->type == FD_SOCK && ou->sk->type == 1 && ou->sk->owns) {
            while ((uint64_t)done < n) {
                int c = n - (uint64_t)done > 8192 ? 8192 : (int)(n - (uint64_t)done);
                if (tcp_hsend(ou->sk->th, src + done, c) < 0) { if (!done) done = -32; break; }
                done += c;
            }
        } else if (ou->type == FD_WFILE) {
            if (ou->pos + n > (64u << 20)) { ret = -ENOMEM; break; }
            if (ou->pos + n > ou->cap) {
                uint64_t nc = ou->cap * 2; while (nc < ou->pos + n) nc *= 2;
                uint8_t *nd = kmalloc(nc);
                if (!nd) { ret = -ENOMEM; break; }
                memcpy(nd, ou->data, ou->size); kfree(ou->data); ou->data = nd; ou->cap = nc;
            }
            memcpy(ou->data + ou->pos, src, n); ou->pos += n; if (ou->pos > ou->size) ou->size = ou->pos; done = (int64_t)n;
        } else { ret = -EBADF; break; }
        if (done > 0) { if (a2) *(uint64_t *)a2 = pos + (uint64_t)done; else in->pos = pos + (uint64_t)done; }
        ret = done; break;
    }
    case 12: {                                                          /* brk */
        if (a0 > lp->brk && a0 < lp->brk0 + (512ULL << 20)) {
            lp->brk = a0;                                               /* pages appear on first touch */
        }
        ret = (int64_t)lp->brk; break;
    }
    case 16: {                                                          /* ioctl */
        if (a0 < MAXFD && lp->fd[a0].type == FD_USOCK && uok(a2, 4)) { if (a1 == 0x5421) { lp->fd[a0].us->nb = *(int *)a2 != 0; ret = 0; } else ret = -ENOTTY; break; }
        if (a0 < MAXFD && lp->fd[a0].type == FD_UPAIR && uok(a2, 4)) {
            upair_t *u = lp->fd[a0].up; int sd = lp->fd[a0].side;
            if (a1 == 0x5421) { u->nb[sd] = *(int *)a2 != 0; ret = 0; }
            else if (a1 == 0x541B) { *(int *)a2 = (int)(u->ch[1 - sd].h - u->ch[1 - sd].t); ret = 0; }
            else ret = -ENOTTY;
            break;
        }
        if (a0 < MAXFD && lp->fd[a0].type == FD_SOCK) {
            lsock_t *sk = lp->fd[a0].sk;
            if (a1 == 0x5421 && uok(a2, 4)) { sk->nb = *(int *)a2 != 0; ret = 0; }
            else if (a1 == 0x541B && uok(a2, 4)) {
                int avail = 0;
                if (sk->type == 2) { uint8_t tmp[4]; net_poll(); int g = udp_sock_recv(sk->udp, tmp, 0, NULL, NULL, false); avail = g > 0 ? g : 0; }
                else if (sk->owns) { net_poll(); avail = tcp_havail(sk->th); }
                *(int *)a2 = avail; ret = 0;
            } else ret = -ENOTTY;
            break;
        }
        if (a0 > 2) { ret = -ENOTTY; break; }
        if (a1 == 0x5413 && uok(a2, 8)) { uint16_t *w = (uint16_t *)a2; w[0] = lp->tty->rows ? (uint16_t)lp->tty->rows : 22; w[1] = lp->tty->cols ? (uint16_t)lp->tty->cols : 64; w[2] = 0; w[3] = 0; ret = 0; }
        else if (a1 == 0x5401 && uok(a2, 36)) { memset((void *)a2, 0, 36); ((uint32_t *)a2)[0] = 0x500; ((uint32_t *)a2)[1] = 5; ((uint32_t *)a2)[2] = 0xBF; ((uint32_t *)a2)[3] = lp->tty->lflag ? lp->tty->lflag : 0xA3B; ret = 0; }
        else if ((a1 == 0x5402 || a1 == 0x5403 || a1 == 0x5404) && uok(a2, 36)) { lp->tty->lflag = ((uint32_t *)a2)[3] | 0x10000; ret = 0; }
        else ret = (a1 == 0x540F) ? 0 : -ENOTTY;
        break;
    }
    case 21: { fs_dirent_t e; ret = user_str(a0, path, sizeof path) ? (virt_kind(path) ? 0 : lookup(lp, path, &e, NULL, NULL) ? 0 : -ENOENT) : -EFAULT; break; }
    case 39: case 110: ret = no == 110 ? lp->ppid : lp->pid; break;
    case 186: ret = sched_current_id(); break;
    case 22: case 293: {                                                /* pipe, pipe2 */
        if (!uok(a0, 8)) { ret = -EFAULT; break; }
        int rfd = fd_alloc(lp);
        if (rfd < 0) { ret = -24; break; }
        lp->fd[rfd].type = FD_PIPE_R;
        int wfd = fd_alloc(lp);
        pipe_t *p = wfd >= 0 ? kzalloc(sizeof *p) : NULL;
        if (!p) { lp->fd[rfd].type = FD_FREE; ret = wfd < 0 ? -24 : -ENOMEM; break; }
        p->readers = p->writers = 1;
        lp->fd[rfd].pipe = p; lp->fd[wfd].type = FD_PIPE_W; lp->fd[wfd].pipe = p;
        ((int *)a0)[0] = rfd; ((int *)a0)[1] = wfd; ret = 0; break;
    }
    case 57: case 58: case 56: ret = (no == 56 && (a0 & 0x10000)) ? do_clone_thread(lp, r, a0, a1, a2, a3, a4) : do_fork(lp, r, no == 56 ? a1 : 0); break;   /* fork, vfork, clone */
    case 59: ret = do_execve(lp, r, a0, a1, a2); break;
    case 61: ret = do_wait(lp, (int)a0, a1, (int)a2); break;
    case 247: ret = -10; break;                                         /* waitid: ECHILD */
    case 102: case 104: case 107: case 108: case 95: ret = no == 95 ? 022 : 0; break;
    case 32: case 33: case 292: {                                       /* dup, dup2, dup3 */
        int src = (int)a0, dst = no == 32 ? fd_alloc(lp) : (int)a1;
        if (src < 0 || src >= MAXFD || !lp->fd[src].type) { ret = -EBADF; break; }
        if (dst < 0 || dst >= MAXFD) { ret = -24; break; }
        if (dst != src) { if (lp->fd[dst].type) fd_close(&lp->fd[dst]); fd_dup(&lp->fd[dst], &lp->fd[src]); }
        ret = dst; break;
    }
    case 72: if (a0 < MAXFD && lp->fd[a0].type == FD_USOCK && (a1 == 3 || a1 == 4)) { if (a1 == 4) lp->fd[a0].us->nb = (a2 & 0x800) != 0; ret = a1 == 3 ? (2 | (lp->fd[a0].us->nb ? 0x800 : 0)) : 0; break; }
        ret = (a1 == 0 || a1 == 1030) ? ({ int d = fd_alloc(lp); if (d >= 0 && a0 < MAXFD && lp->fd[a0].type) fd_dup(&lp->fd[d], &lp->fd[a0]); d; }) : (a1 == 3 ? 2 | ((a0 < MAXFD && ((lp->fd[a0].type == FD_SOCK && lp->fd[a0].sk->nb) || (lp->fd[a0].type == FD_UPAIR && lp->fd[a0].up->nb[lp->fd[a0].side]))) ? 0x800 : 0) :
        (a1 == 4 && a0 < MAXFD && lp->fd[a0].type == FD_SOCK) ? ({ lp->fd[a0].sk->nb = (a2 & 0x800) != 0; 0; }) :
        (a1 == 4 && a0 < MAXFD && lp->fd[a0].type == FD_UPAIR) ? ({ lp->fd[a0].up->nb[lp->fd[a0].side] = (a2 & 0x800) != 0; 0; }) : 0); break;
    case 35: case 230: {                                                /* nanosleep, clock_nanosleep */
        uint64_t req = no == 35 ? a0 : a2;
        if (no == 230 && (a1 & 1)) { ret = 0; break; }                  /* absolute deadlines: not supported, return at once */
        if (uok(req, 16)) {
            uint64_t ms = ((uint64_t *)req)[0] * 1000 + ((uint64_t *)req)[1] / 1000000;
            uint64_t end = ticks + ms / 10 + (ms % 10 ? 1 : 0);          /* absolute deadline: a countdown drifts when wake-ups are late */
            while (ticks < end && !sig_wants_handler(lp)) sched_sleep_ms(10);
            if (ticks < end) { ret = -4; break; }
        }
        ret = 0; break;
    }
    case 229: {                                                         /* clock_getres: timers tick at 100 Hz */
        if (a1) { if (!uok(a1, 16)) { ret = -EFAULT; break; } ((uint64_t *)a1)[0] = 0; ((uint64_t *)a1)[1] = 10000000ULL; }
        ret = 0; break;
    }
    case 228: case 96: case 201: {                                      /* clock_gettime, gettimeofday, time */
        uint64_t sec, ns;
        uint64_t hn = hpet_mono_ns();                                   /* fine-grained clock when the machine has an HPET */
        if (hn && !real_base) real_base = epoch_now() * 1000000000ULL - hn;
        if (no == 228 && a0 != 0 && a0 != 5) { sec = hn ? hn / 1000000000ULL : ticks / 100; ns = hn ? hn % 1000000000ULL : (ticks % 100) * 10000000ULL; }
        else if (hn) { uint64_t t = real_base + hn; sec = t / 1000000000ULL; ns = t % 1000000000ULL; }
        else { sec = epoch_now(); ns = (ticks % 100) * 10000000ULL; }
        if (no == 201) { if (a0 && uok(a0, 8)) *(uint64_t *)a0 = sec; ret = (int64_t)sec; break; }
        if (!uok(no == 228 ? a1 : a0, 16)) { ret = -EFAULT; break; }
        uint64_t *o = (uint64_t *)(no == 228 ? a1 : a0);
        o[0] = sec; o[1] = no == 228 ? ns : ns / 1000;
        ret = 0; break;
    }
    case 60:
        if (lp->nthreads > 1) {                                         /* one thread leaves, the process lives on */
            uint64_t ct = sched_clear_tid();
            if (ct && uok(ct, 4)) { *(uint32_t *)ct = 0; futex_wake_addr(ct, 1); }
            lp->nthreads--;
            sched_exit_current();
        }
        do_exit(lp, (int)(a0 & 0xFF)); break;
    case 231: sched_kill_priv(lp, sched_current_id()); do_exit(lp, (int)(a0 & 0xFF)); break;
    case 62: {                                                          /* kill */
        pent_t *pe = ((int)a0 == lp->pid || (int)a0 == 0) ? pt_find(lp->pid) : pt_find((int)a0);
        if (!pe || pe->state != 1) { ret = -3; break; }                 /* ESRCH */
        if (a1 == 0) { ret = 0; break; }
        if (a1 > 64) { ret = -EINVAL; break; }
        lproc_t *tl = pe->lp;
        bool force = a1 == 9 || a1 == 19;
        if (!force && tl->sa[a1].handler > 1) { sig_send(tl, (int)a1); ret = 0; break; }                       /* will run the handler */
        if (!force && (tl->sa[a1].handler == 1 || sig_ignored_by_default((int)a1))) { ret = 0; break; }
        if (tl == lp) do_exit(lp, 128 + (int)a1);                                                              /* default action: die */
        sched_kill_priv(pe->lp, -1);
        sched_kill(pe->tid);
        eseg_release(pe->lp);
        pe->status = 128 + (int)a1;
        if (pe->ppid && pt_find(pe->ppid)) pe->state = 2; else pe->state = 0;
        ret = 0; break;
    }
    case 234: do_exit(lp, 128 + (int)a2); break;
    case 63: {                                                          /* uname */
        if (!uok(a0, 390)) { ret = -EFAULT; break; }
        char *u = (char *)a0; memset(u, 0, 390);
        kstrcpy_n(u, "Linux", 65); kstrcpy_n(u + 65, "friday", 65); kstrcpy_n(u + 130, "6.1.0-friday", 65);
        kstrcpy_n(u + 195, "#1 Friday OS", 65); kstrcpy_n(u + 260, "x86_64", 65); kstrcpy_n(u + 325, "(none)", 65);
        ret = 0; break;
    }
    case 79: {                                                          /* getcwd */
        uint64_t n = kstrlen(lp->cwd) + 1;
        if (n > a1) { ret = -ERANGE; break; }
        if (!uok(a0, n)) { ret = -EFAULT; break; }
        memcpy((void *)a0, lp->cwd, n); ret = (int64_t)n; break;
    }
    case 80: {
        fs_dirent_t e;
        if (!user_str(a0, path, sizeof path)) { ret = -EFAULT; break; }
        if (!lookup(lp, path, &e, NULL, NULL)) { ret = -ENOENT; break; }
        if (!e.is_dir) { ret = -ENOTDIR; break; }
        if (path[0] == '/') kstrcpy_n(lp->cwd, path, sizeof lp->cwd);
        else { char t[128]; ksnprintf(t, sizeof t, "%s%s%s", lp->cwd, lp->cwd[1] ? "/" : "", path); kstrcpy_n(lp->cwd, t, sizeof lp->cwd); }
        ret = 0; break;
    }
    case 89: case 267: ret = -EINVAL; break;
    case 97: case 302: {                                                /* getrlimit / prlimit64 */
        uint64_t res = no == 97 ? a0 : a1, out = no == 97 ? a1 : a3;
        if (out && uok(out, 16)) { uint64_t *o = (uint64_t *)out; o[0] = o[1] = res == 3 ? (8ULL << 20) : ~0ULL; }
        ret = 0; break;
    }
    case 204: if (uok(a2, 8)) { *(uint64_t *)a2 = 1; ret = 8; } else ret = -EFAULT; break;
    case 158:                                                           /* arch_prctl */
        if (a0 == 0x1002) { sched_set_fs(a1); ret = 0; }
        else if (a0 == 0x1003 && uok(a1, 8)) { *(uint64_t *)a1 = rdmsr(0xC0000100); ret = 0; }
        else ret = -EINVAL;
        break;
    case 218: sched_set_clear_tid(a0); ret = sched_current_id(); break;
    case 202: ret = do_futex(lp, a0, (int)a1, (uint32_t)a2, a3, a4, (uint32_t)a5); break;
    case 217: {                                                         /* getdents64 */
        if (a0 >= MAXFD || lp->fd[a0].type != FD_DIR) { ret = -EBADF; break; }
        lfd_t *f = &lp->fd[a0];
        if (!uok(a1, a2)) { ret = -EFAULT; break; }
        uint64_t off = 0;
        for (;;) {
            int idx = (int)f->pos;
            if (idx >= f->nent + 2) break;
            const char *nm = idx == 0 ? "." : idx == 1 ? ".." : f->ents[idx - 2].name;
            bool isd = idx < 2 ? true : f->ents[idx - 2].is_dir;
            uint64_t L = (19 + kstrlen(nm) + 1 + 7) & ~7ULL;
            if (off + L > a2) break;
            uint8_t *d = (uint8_t *)a1 + off;
            memset(d, 0, L);
            *(uint64_t *)d = (uint64_t)idx + 1; *(uint64_t *)(d + 8) = (uint64_t)idx + 1;
            *(uint16_t *)(d + 16) = (uint16_t)L; d[18] = isd ? 4 : 8;
            memcpy(d + 19, nm, kstrlen(nm));
            off += L; f->pos++;
        }
        ret = (int64_t)off; break;
    }
    case 87: case 263: case 83: case 258: {
        uint64_t pp = (no == 87 || no == 83) ? a0 : a1;
        fs_dirent_t e; uint32_t parent; char leaf[64];
        if (!user_str(pp, path, sizeof path)) { ret = -EFAULT; break; }
        bool found = lookup(lp, path, &e, &parent, leaf);
        if (no == 83 || no == 258) ret = found ? -17 : (fs_mkdir(parent, leaf) ? 0 : (sysprot_last_denied() ? -13 : -EINVAL));
        else ret = !found ? -ENOENT : (fs_delete(parent, leaf) ? 0 : (sysprot_last_denied() ? -13 : -EINVAL));
        break;
    }
    case 318: {                                                         /* getrandom */
        if (!uok(a0, a1)) { ret = -EFAULT; break; }
        for (uint64_t i = 0; i < a1; i++) ((uint8_t *)a0)[i] = (uint8_t)(rng() >> 24);
        ret = (int64_t)a1; break;
    }
    case 334: ret = -ENOSYS; break;                                     /* rseq */
    default: {
        static uint32_t seen[8];
        bool dup = false;
        for (int i = 0; i < 8; i++) if (seen[i] == no + 1) dup = true;
        if (!dup) {
            for (int i = 0; i < 8; i++) if (!seen[i]) { seen[i] = (uint32_t)no + 1; break; }
            char m[64]; int n = ksnprintf(m, sizeof m, "[linux] unimplemented syscall %lu\n", (unsigned long)no);
            console_write(m, (size_t)n);
        }
    }
    }
    if (lx_trace) { char m[80]; int n = ksnprintf(m, sizeof m, "[lx] %lu(%lx,%lx,%lx) = %ld\n", (unsigned long)no, (unsigned long)a0, (unsigned long)a1, (unsigned long)a2, (long)ret); serial_puts(m); (void)n; }
    r->rax = (uint64_t)ret;
    sig_deliver(lp, r);
}

/* ---------------- ELF loader + process start ---------------- */
typedef struct { uint8_t ident[16]; uint16_t type, machine; uint32_t version; uint64_t entry, phoff, shoff; uint32_t flags; uint16_t ehsize, phentsize, phnum, shentsize, shnum, shstrndx; } __attribute__((packed)) ehdr_t;
typedef struct { uint32_t type, flags; uint64_t offset, vaddr, paddr, filesz, memsz, align; } __attribute__((packed)) phdr_t;

void linux_init(void) {
    uint64_t cr0, cr4;                                             /* enable SSE for user programs */
    __asm__ volatile ("mov %%cr0, %0" : "=r"(cr0));
    __asm__ volatile ("mov %%cr4, %0" : "=r"(cr4));
    cr0 = (cr0 & ~(1ULL << 2)) | (1ULL << 1);                      /* clear EM, set MP */
    cr4 |= (1ULL << 9) | (1ULL << 10);                             /* OSFXSR, OSXMMEXCPT */
    __asm__ volatile ("mov %0, %%cr0" : : "r"(cr0));
    __asm__ volatile ("mov %0, %%cr4" : : "r"(cr4));
    wrmsr(0xC0000080, rdmsr(0xC0000080) | 1);                      /* EFER.SCE */
    wrmsr(0xC0000081, (0x10ULL << 48) | (0x08ULL << 32));          /* STAR: kernel CS 0x08, user base 0x10 (SS 0x18, CS 0x20) */
    extern void syscall_entry(void);
    wrmsr(0xC0000082, (uint64_t)syscall_entry);
    wrmsr(0xC0000084, 0x200 | 0x400 | 0x100);                      /* SFMASK: IF, DF, TF */
}

static void push_str(uint64_t pml4, uint64_t *sp, const char *s, uint64_t *addr) {
    size_t n = kstrlen(s) + 1;
    *sp -= n; copy_in(pml4, *sp, s, n); *addr = *sp;
}

#define MAXARG 32
/* Load an ELF into a fresh address space and build its initial stack. Touches *lp only on success. */
static int load_image(lproc_t *lp, const char *path, char **argv, int argc, char **envp, int envc,
                      uint64_t *pml4o, uint64_t *entryo, uint64_t *spo) {
    fs_dirent_t e;
    if (!lookup(lp, path, &e, NULL, NULL) || e.is_dir || e.size < 64 || e.size > (64u << 20)) return -ENOENT;
    struct fcache *mfc = fc_get(e.cluster, e.size);                                   /* shared file cache: repeated exec of the same program reads the disk once */
    const uint8_t *img = NULL;
    if (mfc && mfc->size == e.size) img = mfc->data;
    else {
        if (mfc) mfc->ref--;
        mfc = NULL;
        uint8_t *m = kmalloc(e.size);
        if (!m) return -ENOMEM;
        if (fs_read_file(e.cluster, e.size, m, e.size) != (int)e.size) { kfree(m); return -ENOMEM; }
        img = m;
    }
    eseg_t es[12]; int nes = 0;                                                        /* lazily filled segments, committed to lp on success */
#define IMG_DROP() do { if (mfc) mfc->ref--; else kfree((void *)img); for (int q_ = 0; q_ < nes; q_++) es[q_].fc->ref--; } while (0)
    const ehdr_t *h = (const ehdr_t *)img;
    if (h->ident[0] != 0x7F || h->ident[1] != 'E' || h->ident[2] != 'L' || h->ident[3] != 'F' || h->ident[4] != 2 || h->machine != 62 ||
        (h->type != 2 && h->type != 3) || h->phoff + (uint64_t)h->phnum * sizeof(phdr_t) > e.size) { IMG_DROP(); return -8; }

    uint64_t pml4 = vmm_new_space();
    if (!pml4) { IMG_DROP(); return -ENOMEM; }
    uint64_t bias = h->type == 3 ? 0x10000000ULL : 0, maxend = 0, phdr_va = 0, interp_base = 0, interp_entry = 0;
    char interp[64]; interp[0] = 0;
    bool ok = true;
    for (int i = 0; ok && i < h->phnum; i++) {
        const phdr_t *p = (const phdr_t *)(img + h->phoff + (uint64_t)i * h->phentsize);
        if (p->type == 3) {                                                           /* PT_INTERP: dynamic binary */
            if (p->offset + p->filesz > e.size || p->filesz > sizeof interp) { ok = false; break; }
            for (uint64_t k = 0; k < p->filesz; k++) interp[k] = (char)img[p->offset + k];
            interp[sizeof interp - 1] = 0;
            continue;
        }
        if (p->type != 1) continue;
        uint64_t va = p->vaddr + bias;
        if (va < 0x10000 || va + p->memsz >= MMAP_BASE || p->offset + p->filesz > e.size || p->filesz > p->memsz) { ok = false; break; }
        if (mfc && nes < 12) { es[nes].s = va; es[nes].e = va + p->memsz; es[nes].filesz = p->filesz; es[nes].off = p->offset; es[nes].fc = mfc; mfc->ref++; nes++; }   /* pages arrive on first touch */
        else {
            for (uint64_t a = va & ~0xFFFULL; ok && a < va + p->memsz; a += 4096) ok = map_page(pml4, a);
            if (!ok) break;
            copy_in(pml4, va, img + p->offset, p->filesz);
        }
        if (va + p->memsz > maxend) maxend = va + p->memsz;
        if (p->offset <= h->phoff && h->phoff < p->offset + p->filesz) phdr_va = va + (h->phoff - p->offset);
    }
    if (ok && interp[0]) {                                                            /* load the dynamic linker next to the program */
        fs_dirent_t ie;
        const uint8_t *iimg = NULL; uint8_t *imal = NULL; struct fcache *ifc = NULL;
        ok = lookup(lp, interp, &ie, NULL, NULL) && !ie.is_dir && ie.size >= 64 && ie.size <= (8u << 20);
        if (ok) {
            ifc = fc_get(ie.cluster, ie.size);
            if (ifc && ifc->size == ie.size) iimg = ifc->data;
            else { if (ifc) ifc->ref--; ifc = NULL; imal = kmalloc(ie.size); ok = imal && fs_read_file(ie.cluster, ie.size, imal, ie.size) == (int)ie.size; iimg = imal; }
        }
        const ehdr_t *ih = ok ? (const ehdr_t *)iimg : NULL;
        if (ok) ok = ih->ident[0] == 0x7F && ih->ident[1] == 'E' && ih->type == 3 && ih->machine == 62 && ih->phoff + (uint64_t)ih->phnum * sizeof(phdr_t) <= ie.size;
        interp_base = INTERP_BASE;
        for (int i = 0; ok && i < ih->phnum; i++) {
            const phdr_t *p = (const phdr_t *)(iimg + ih->phoff + (uint64_t)i * ih->phentsize);
            if (p->type != 1) continue;
            uint64_t va = p->vaddr + interp_base;
            if (va + p->memsz >= STACK_TOP - (STACK_PAGES + 1) * 4096ULL || p->offset + p->filesz > ie.size || p->filesz > p->memsz) { ok = false; break; }
            if (ifc && nes < 12) { es[nes].s = va; es[nes].e = va + p->memsz; es[nes].filesz = p->filesz; es[nes].off = p->offset; es[nes].fc = ifc; ifc->ref++; nes++; }
            else {
                for (uint64_t a = va & ~0xFFFULL; ok && a < va + p->memsz; a += 4096) ok = map_page(pml4, a);
                if (!ok) break;
                copy_in(pml4, va, iimg + p->offset, p->filesz);
            }
        }
        if (ok) interp_entry = ih->entry + interp_base;
        if (ifc) ifc->ref--;
        kfree(imal);
        if (!ok) { vmm_destroy_space(pml4); IMG_DROP(); return -ENOENT; }
    }
    for (int i = 0; ok && i < STACK_PAGES; i++) ok = map_page(pml4, STACK_TOP - (uint64_t)(i + 1) * 4096);
    if (!ok) { vmm_destroy_space(pml4); IMG_DROP(); return -8; }

    /* initial stack: strings, random bytes, then argc/argv/envp/auxv */
    uint64_t sp = STACK_TOP - 64;
    uint64_t aptr[MAXARG + 2], eptr[MAXARG + 2], rnd, plat;
    for (int i = argc - 1; i >= 0; i--) push_str(pml4, &sp, argv[i], &aptr[i]);
    for (int i = envc - 1; i >= 0; i--) push_str(pml4, &sp, envp[i], &eptr[i]);
    push_str(pml4, &sp, "x86_64", &plat);
    sp -= 16; rnd = sp;
    { uint8_t rb[16]; for (int i = 0; i < 16; i++) rb[i] = (uint8_t)(rng() >> 20); copy_in(pml4, rnd, rb, 16); }
    uint64_t aux[][2] = { {3, phdr_va}, {4, sizeof(phdr_t)}, {5, h->phnum}, {6, 4096}, {9, h->entry + bias}, {7, interp_base}, {11, 0}, {12, 0}, {13, 0}, {14, 0},
                          {15, plat}, {16, 0}, {17, 100}, {23, 0}, {25, rnd}, {0, 0} };
    int naux = (int)(sizeof aux / sizeof aux[0]);
    int words = 1 + argc + 1 + envc + 1 + naux * 2;
    sp = (sp - (uint64_t)words * 8) & ~15ULL;
    uint64_t *w = kmalloc((size_t)words * 8);
    if (!w) { vmm_destroy_space(pml4); IMG_DROP(); return -ENOMEM; }
    int k = 0;
    w[k++] = (uint64_t)argc;
    for (int i = 0; i < argc; i++) w[k++] = aptr[i];
    w[k++] = 0;
    for (int i = 0; i < envc; i++) w[k++] = eptr[i];
    w[k++] = 0;
    for (int i = 0; i < naux; i++) { w[k++] = aux[i][0]; w[k++] = aux[i][1]; }
    copy_in(pml4, sp, w, (size_t)words * 8);
    kfree(w);

    lp->brk0 = lp->brk = (maxend + 0xFFF) & ~0xFFFULL;
    lp->mmap_next = MMAP_BASE;
    lp->nlazy = 0;
    eseg_release(lp);                                                                  /* the old image's segments (exec) */
    for (int i = 0; i < nes; i++) lp->eseg[i] = es[i];
    lp->neseg = nes;
    kstrcpy_n(lp->exe, path, sizeof lp->exe);
    *pml4o = pml4; *entryo = interp_entry ? interp_entry : h->entry + bias; *spo = sp;
    if (mfc) mfc->ref--; else kfree((void *)img);                                      /* segments hold their own references */
    return 0;
#undef IMG_DROP
}

static const char *default_env[] = { "PATH=/BIN:/", "HOME=/", "TERM=xterm", "USER=friday", "LANG=C", "PYTHONHOME=/PY", "PYTHONDONTWRITEBYTECODE=1", "PYTHONUTF8=1" };
#define NDEFENV ((int)(sizeof default_env / sizeof default_env[0]))

/* execve: replace this process image. Everything that can fail happens before the old space is dropped. */
static int64_t do_execve(lproc_t *lp, struct regs *r, uint64_t path_va, uint64_t argv_va, uint64_t envp_va) {
    char path[200];
    if (!user_str(path_va, path, sizeof path)) return -EFAULT;
    char *pool = kmalloc(8192);
    if (!pool) return -ENOMEM;
    char *av[MAXARG], *ev[MAXARG];
    int ac = 0, ec = 0, used = 0, err = 0;
    for (int pass = 0; pass < 2 && !err; pass++) {
        uint64_t va = pass == 0 ? argv_va : envp_va;
        if (!va) continue;
        for (int i = 0; i < MAXARG - 1; i++) {
            if (!uok(va + (uint64_t)i * 8, 8)) { err = -EFAULT; break; }
            uint64_t sp = ((uint64_t *)va)[i];
            if (!sp) break;
            if (!user_str(sp, pool + used, 8192 - used)) { err = -EFAULT; break; }
            if (pass == 0) av[ac++] = pool + used; else ev[ec++] = pool + used;
            used += (int)kstrlen(pool + used) + 1;
        }
    }
    if (err) { kfree(pool); return err; }
    if (ac == 0) av[ac++] = path;
    if (!envp_va) for (int i = 0; i < NDEFENV && ec < MAXARG; i++) ev[ec++] = (char *)default_env[i];
    uint64_t pml4, entry, sp;
    int rc = load_image(lp, path, av, ac, ev, ec, &pml4, &entry, &sp);
    if (rc == -ENOENT) {                                            /* "/BIN/grep" etc. -> run BusyBox as that applet */
        const char *base = path; for (const char *p = path; *p; p++) if (*p == '/') base = p + 1;
        int slashes = 0; for (const char *p = path + 1; *p; p++) if (*p == '/') slashes++;
        if (*base && (path[0] != '/' || slashes == 0 || !kstrncmp(path, "/BIN/", 5)) && lproc_applet(base)) {
            av[0] = (char *)base;
            rc = load_image(lp, "/BIN/BUSYBOX", av, ac, ev, ec, &pml4, &entry, &sp);
        }
    }
    kfree(pool);
    if (rc < 0) return rc;
    for (int i = 1; i < 65; i++) if (lp->sa[i].handler > 1) memset(&lp->sa[i], 0, sizeof lp->sa[i]);   /* handlers reset on exec */
    lp->nsv = 0;
    uint64_t old = sched_swap_cr3(pml4);
    vmm_destroy_space(old);
    sched_set_fs(0);
    memset(r, 0, 15 * 8);                                           /* all GPRs zero (rdx = rtld_fini = 0) */
    r->rip = entry; r->rsp = sp; r->rflags = 0x202;
    return 0;
}

int lproc_spawn(const char *path, const char *arg, tty_t *tty) {
    lproc_t *lp = kzalloc(sizeof *lp);
    if (!lp) return -1;
    kstrcpy_n(lp->cwd, "/", sizeof lp->cwd);
    lp->tty = tty;
    char argbuf[160]; kstrcpy_n(argbuf, arg ? arg : "", sizeof argbuf);
    char *av[18]; int argc = 0;
    av[argc++] = (char *)path;
    for (char *s = argbuf; *s && argc < 17; ) {
        while (*s == ' ') s++;
        if (!*s) break;
        av[argc++] = s;
        while (*s && *s != ' ') s++;
        if (*s) *s++ = 0;
    }
    char *ev[NDEFENV];
    for (int i = 0; i < NDEFENV; i++) ev[i] = (char *)default_env[i];
    uint64_t pml4, entry, sp;
    int rc = load_image(lp, path, av, argc, ev, NDEFENV, &pml4, &entry, &sp);
    if (rc < 0) { kfree(lp); return rc == -ENOENT ? -2 : rc == -ENOMEM ? -1 : -3; }

    lp->fd[0].type = FD_IN; lp->fd[1].type = FD_OUT; lp->fd[2].type = FD_OUT;
    lp->root = true; lp->nthreads = 1;
    int pi = pt_new(0, tty);
    if (pi < 0) { vmm_destroy_space(pml4); kfree(lp); return -1; }
    lp->pid = ptab[pi].pid;
    tty->running = true; tty->eof = false; tty->status = 0; tty->lflag = 0;
    const char *nm = path; for (const char *c = path; *c; c++) if (*c == '/') nm = c + 1;
    int id = sched_spawn(nm, NULL, lp, pml4, entry, sp, true);
    if (id < 0) { tty->running = false; ptab[pi].state = 0; vmm_destroy_space(pml4); kfree(lp); return -1; }
    ptab[pi].tid = id; ptab[pi].lp = lp;
    tty->pid = id;
    return id;
}

static const char *applets[] = { "ash", "sh", "ls", "cat", "pwd", "mkdir", "rm", "rmdir", "echo", "clear", "grep", "egrep", "fgrep", "sed", "awk", "head", "tail", "wc", "sort", "uniq", "tr", "cut", "find", "xargs",
    "tar", "gzip", "gunzip", "zcat", "bzip2", "wget", "nc", "vi", "ps", "kill", "sleep", "date", "env", "printenv", "touch", "chmod", "diff", "cmp", "expr",
    "test", "true", "false", "basename", "dirname", "seq", "yes", "tee", "od", "hexdump", "xxd", "df", "du", "free", "uname", "id", "whoami", "ping",
    "nslookup", "top", "less", "more", "cp", "mv", "ln", "readlink", "stat", "md5sum", "sha256sum", "sha1sum", "base64", "rev", "tac", "nl", "fold",
    "paste", "split", "strings", "which", "ed", "bc", "dc", "hostname", "uptime", "sync", "mktemp", "realpath", "install", "patch", "cpio", "unzip",
    "watch", "time", "timeout", "nohup", "lsof", "dmesg", "mount", "umount", "stty", "reset", "printf", "cal", "factor", "shuf", "truncate", NULL };
bool lproc_applet(const char *name) {
    for (int i = 0; applets[i]; i++) if (!kstrcmp(name, applets[i])) return true;
    return false;
}

/* Find an executable for a terminal command: /BIN/NAME, /NAME, or an explicit path. */
bool lproc_find(const char *cmd, char *out, int max) {
    lproc_t tmp; fs_dirent_t e;
    if (!fs_ready()) return false;
    memset(&tmp, 0, sizeof tmp);
    kstrcpy_n(tmp.cwd, "/", sizeof tmp.cwd);
    char cand[3][96];
    kstrcpy_n(cand[0], cmd, sizeof cand[0]);
    ksnprintf(cand[1], sizeof cand[1], "/BIN/%s", cmd);
    ksnprintf(cand[2], sizeof cand[2], "/%s", cmd);
    for (int i = cmd[0] == '/' ? 0 : 1; i < 3; i++)
        if (lookup(&tmp, cand[i], &e, NULL, NULL) && !e.is_dir) { kstrcpy_n(out, cand[i], (size_t)max); return true; }
    return false;
}
