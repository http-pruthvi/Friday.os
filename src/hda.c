#include "kernel.h"

/* Intel High Definition Audio controller + generic codec setup (QEMU "intel-hda", VirtualBox "Intel HD
 * Audio", most real PCs).  One output stream plays a ring of DMA buffers (48 kHz, 16-bit, stereo); the
 * caller (audio.c) fills the buffers and asks hda_index() where the hardware currently is. */

static volatile uint8_t *reg;
static uint32_t *corb;
static uint64_t *rirb;
static uint32_t rirb_rp;
static int sd_off;                        /* offset of the first output stream descriptor */
static int nbuf, buf_bytes;

static inline uint8_t  r8(int o)  { return *(volatile uint8_t *)(reg + o); }
static inline uint16_t r16(int o) { return *(volatile uint16_t *)(reg + o); }
static inline uint32_t r32(int o) { return *(volatile uint32_t *)(reg + o); }
static inline void w8(int o, uint8_t v)   { *(volatile uint8_t *)(reg + o) = v; }
static inline void w16(int o, uint16_t v) { *(volatile uint16_t *)(reg + o) = v; }
static inline void w32(int o, uint32_t v) { *(volatile uint32_t *)(reg + o) = v; }
static void spin(int n) { for (int i = 0; i < n; i++) io_wait(); }

/* send one verb (20 bits: 12-bit id + 8-bit payload, or 4-bit id + 16-bit payload); returns the response or ~0 on timeout */
static uint32_t verb(int cad, int nid, uint32_t v) {
    uint32_t wp = ((uint32_t)r16(0x48) + 1) & 255;
    corb[wp] = ((uint32_t)cad << 28) | ((uint32_t)nid << 20) | (v & 0xFFFFF);
    w16(0x48, (uint16_t)wp);
    for (int i = 0; i < 200000; i++) {
        if ((uint32_t)(r16(0x58) & 255) != rirb_rp) {
            rirb_rp = (rirb_rp + 1) & 255;
            w8(0x5D, 0x05);                                           /* clear response-interrupt status / count */
            return (uint32_t)rirb[rirb_rp];
        }
        io_wait();
    }
    return 0xFFFFFFFFu;
}
static uint32_t getp(int cad, int nid, int param) { return verb(cad, nid, 0xF0000 | (uint32_t)param); }

static int conn_list(int cad, int nid, int *out, int max) {      /* connection list of a widget */
    uint32_t len = getp(cad, nid, 0x0E);
    int n = (int)(len & 0x7F), lf = (len >> 7) & 1;
    if (n > max) n = max;
    for (int i = 0; i < n; ) {
        uint32_t r = verb(cad, nid, 0xF0200 | (uint32_t)i);
        if (lf) { for (int k = 0; k < 2 && i < n; k++, i++) out[i] = (int)((r >> (16 * k)) & 0xFFFF) & 0x7FFF; }
        else    { for (int k = 0; k < 4 && i < n; k++, i++) out[i] = (int)((r >> (8 * k)) & 0xFF); }
    }
    return n;
}

static int afg_amp_out = 0, afg_amp_in = 0;
static void unmute_out(int cad, int nid, uint32_t caps) {
    uint32_t ac = getp(cad, nid, 0x12);
    if (!(ac & 0x7FFFFFFF) || !(caps & 8)) ac = (uint32_t)afg_amp_out;
    verb(cad, nid, 0x30000 | 0xB000 | (ac & 0x7F));                  /* set output amp, both channels, unmuted, 0 dB */
}
static void unmute_in(int cad, int nid, uint32_t caps, int idx) {
    uint32_t ac = getp(cad, nid, 0x0D);
    if (!(ac & 0x7FFFFFFF) || !(caps & 8)) ac = (uint32_t)afg_amp_in;
    verb(cad, nid, 0x30000 | 0x7000 | ((uint32_t)idx << 8) | (ac & 0x7F));
}

/* walk from `nid` towards a DAC; every widget on the way is powered and unmuted; returns the DAC nid or 0 */
static int route(int cad, int nid, int depth) {
    uint32_t caps = getp(cad, nid, 0x09);
    int type = (int)((caps >> 20) & 0xF);
    verb(cad, nid, 0x70500);                                          /* power state D0 */
    if (type == 0) {                                                  /* audio output converter */
        if (caps & 4) unmute_out(cad, nid, caps);
        return nid;
    }
    if (depth >= 4 || (type != 2 && type != 3 && type != 4)) return 0;
    int conns[16], n = conn_list(cad, nid, conns, 16);
    for (int i = 0; i < n; i++) {
        int dac = route(cad, conns[i], depth + 1);
        if (!dac) continue;
        if (caps & 4) unmute_out(cad, nid, caps);
        if (caps & 2) unmute_in(cad, nid, caps, i);
        if (n > 1 && type != 2) verb(cad, nid, 0x70100 | (uint32_t)i);   /* select this input (mixers add all) */
        return dac;
    }
    return 0;
}

static bool setup_codec(int cad) {
    uint32_t sub = getp(cad, 0, 0x04);
    int fg0 = (int)((sub >> 16) & 0xFF), nfg = (int)(sub & 0xFF), afg = 0;
    for (int i = 0; i < nfg; i++)
        if ((getp(cad, fg0 + i, 0x05) & 0xFF) == 1) { afg = fg0 + i; break; }
    if (!afg) return false;
    verb(cad, afg, 0x70500);                                          /* AFG to D0 */
    afg_amp_out = (int)getp(cad, afg, 0x12) & 0x7F; afg_amp_in = (int)getp(cad, afg, 0x0D) & 0x7F;
    spin(2000);
    uint32_t ws = getp(cad, afg, 0x04);
    int w0 = (int)((ws >> 16) & 0xFF), nw = (int)(ws & 0xFF), used = 0;
    for (int i = 0; i < nw && used < 3; i++) {
        int nid = w0 + i;
        uint32_t caps = getp(cad, nid, 0x09);
        if (((caps >> 20) & 0xF) != 4) continue;                      /* pin complex only */
        uint32_t pc = getp(cad, nid, 0x0C), cfg = verb(cad, nid, 0xF1C00);
        if (!(pc & 0x10)) continue;                                   /* cannot output */
        int conn = (int)(cfg >> 30), dev = (int)((cfg >> 20) & 0xF);
        if (conn == 1 || dev > 2) continue;                           /* not connected / not line-out, speaker, headphone */
        int dac = route(cad, nid, 0);
        if (!dac) continue;
        if (caps & 4) unmute_out(cad, nid, caps);
        verb(cad, nid, 0x70700 | (dev == 2 ? 0xC0u : 0x40u));         /* pin: output enable (+ headphone amp) */
        if (pc & 0x10000) verb(cad, nid, 0x70C02);                    /* EAPD on */
        verb(cad, dac, 0x70600 | 0x10);                               /* DAC listens to stream 1, channel 0 */
        verb(cad, dac, 0x20000 | 0x0011);                             /* 48 kHz, 16 bit, 2 channels */
        used++;
    }
    return used > 0;
}

bool hda_init(uint8_t b, uint8_t d, uint8_t f, uint64_t buf_phys, int nb, int bytes) {
    uint32_t cmd = pci_read32(b, d, f, 0x04);
    pci_write32(b, d, f, 0x04, (cmd & 0xFFFF) | 0x06);                /* memory space + bus master */
    uint32_t lo = pci_read32(b, d, f, 0x10), hi = pci_read32(b, d, f, 0x14);
    uint64_t phys = (lo & 0xFFFFFFF0u) | (((lo & 6) == 4) ? (uint64_t)hi << 32 : 0);
    reg = vmm_map_mmio(phys, 0x4000);
    if (!reg) return false;
    nbuf = nb; buf_bytes = bytes;

    w32(0x08, 0);                                                     /* controller reset */
    for (int i = 0; i < 100000 && (r32(0x08) & 1); i++) io_wait();
    spin(1000);
    w32(0x08, 1);
    for (int i = 0; i < 100000 && !(r32(0x08) & 1); i++) io_wait();
    spin(60000);                                                      /* codecs announce themselves */
    uint16_t sts = r16(0x0E);
    if (!sts) { serial_puts("hda: no codec\n"); return false; }

    uint8_t *page = pmm_alloc_contig(1);
    if (!page) return false;
    memset(page, 0, 4096);
    uint64_t hh = mem_hhdm(), pp = (uint64_t)page - hh;
    corb = (uint32_t *)page; rirb = (uint64_t *)(page + 1024);
    w8(0x4C, 0); w8(0x5C, 0);
    w32(0x40, (uint32_t)pp); w32(0x44, (uint32_t)(pp >> 32)); w8(0x4E, 0x02);        /* CORB: 256 entries */
    w16(0x4A, 0x8000); spin(100); w16(0x4A, 0);
    w16(0x48, 0);
    w32(0x50, (uint32_t)(pp + 1024)); w32(0x54, (uint32_t)((pp + 1024) >> 32)); w8(0x5E, 0x02);   /* RIRB: 256 entries */
    w16(0x58, 0x8000); rirb_rp = 0;
    w16(0x5A, 255);                                                   /* RINTCNT (some controllers stall the CORB at 0) */
    w8(0x4C, 0x02); w8(0x5C, 0x02);                                   /* run both DMA engines */
    spin(1000);

    int cad = -1;
    for (int i = 0; i < 15; i++) if (sts & (1 << i)) { cad = i; break; }
    if (cad < 0 || !setup_codec(cad)) { serial_puts("hda: no usable output path\n"); return false; }

    int iss = (r16(0x00) >> 8) & 0xF;                                 /* GCAP: input streams come first */
    sd_off = 0x80 + iss * 0x20;
    w32(sd_off, r32(sd_off) | 1);                                     /* stream reset */
    for (int i = 0; i < 100000 && !(r32(sd_off) & 1); i++) io_wait();
    w32(sd_off, r32(sd_off) & ~1u);
    for (int i = 0; i < 100000 && (r32(sd_off) & 1); i++) io_wait();

    uint64_t *bdl = (uint64_t *)(page + 3072);                        /* 16-byte entries: address, length, flags */
    for (int i = 0; i < nb; i++) { bdl[i * 2] = buf_phys + (uint64_t)i * (uint64_t)bytes; bdl[i * 2 + 1] = (uint64_t)bytes; }
    uint64_t bp = pp + 3072;
    w8(sd_off + 2, 0x10);                                             /* stream tag 1 */
    w32(sd_off + 0x08, (uint32_t)(nb * bytes));
    w16(sd_off + 0x0C, (uint16_t)(nb - 1));
    w16(sd_off + 0x12, 0x0011);
    w32(sd_off + 0x18, (uint32_t)bp); w32(sd_off + 0x1C, (uint32_t)(bp >> 32));
    char m[80]; ksnprintf(m, sizeof m, "audio: Intel HDA ready (codec %d, %d buffers)\n", cad, nb); serial_puts(m);
    return true;
}

void hda_start(void) { w32(sd_off, r32(sd_off) | 2); }                 /* RUN */
int  hda_index(void) { return (int)((r32(sd_off + 0x04) / (uint32_t)buf_bytes) % (uint32_t)nbuf); }
