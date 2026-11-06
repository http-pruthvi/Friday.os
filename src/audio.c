#include "kernel.h"

/* Intel ICH AC97 driver (VirtualBox "ICH AC97", QEMU "AC97") + a tiny two-voice chiptune sequencer
 * + 16-bit PCM WAV playback.  The codec runs at 48 kHz; the engine renders stereo frames into a ring
 * of DMA buffers that main-loop polling keeps topped up. */

#define RATE   48000
#define NBUF   32
#define BUFFR  1024                  /* frames per buffer (21 ms) */
#define AHEAD  12                    /* buffers kept queued (about 250 ms) */

typedef struct { uint32_t addr; uint16_t samples; uint16_t flags; } __attribute__((packed)) bd_t;

static bool ok;
static uint16_t nam, nabm;
static bd_t *bdl;
static int16_t *bufs[NBUF];
static int fill_idx;
static bool started, use_hda;

/* ---------------------------------------------------------------- engine */
typedef struct { const char *name; const uint8_t *mel; int mn; const uint8_t *bass; int bn; int tpm; } tune_t;

#define N(n, d) n, d
static const uint8_t ode_mel[] = {
 N(64,2),N(64,2),N(65,2),N(67,2), N(67,2),N(65,2),N(64,2),N(62,2), N(60,2),N(60,2),N(62,2),N(64,2), N(64,3),N(62,1),N(62,4),
 N(64,2),N(64,2),N(65,2),N(67,2), N(67,2),N(65,2),N(64,2),N(62,2), N(60,2),N(60,2),N(62,2),N(64,2), N(62,3),N(60,1),N(60,4),
 N(62,2),N(62,2),N(64,2),N(60,2), N(62,2),N(64,1),N(65,1),N(64,2),N(60,2), N(62,2),N(64,1),N(65,1),N(64,2),N(62,2), N(60,2),N(62,2),N(55,4),
 N(64,2),N(64,2),N(65,2),N(67,2), N(67,2),N(65,2),N(64,2),N(62,2), N(60,2),N(60,2),N(62,2),N(64,2), N(62,3),N(60,1),N(60,4),
};
static const uint8_t ode_bass[] = {
 N(48,4),N(55,4), N(43,4),N(50,4), N(48,4),N(55,4), N(43,4),N(48,4),
 N(48,4),N(55,4), N(43,4),N(50,4), N(48,4),N(55,4), N(43,4),N(48,4),
 N(43,4),N(50,4), N(43,4),N(50,4), N(43,4),N(50,4), N(48,4),N(43,4),
 N(48,4),N(55,4), N(43,4),N(50,4), N(48,4),N(55,4), N(43,4),N(48,4),
};
static const uint8_t elise_mel[] = {
 N(76,1),N(75,1),N(76,1),N(75,1),N(76,1),N(71,1),N(74,1),N(72,1), N(69,3),N(0,1),N(60,1),N(64,1),N(69,1),
 N(71,3),N(0,1),N(64,1),N(68,1),N(71,1), N(72,3),N(0,1),N(64,1),N(76,1),N(75,1),
 N(76,1),N(75,1),N(76,1),N(71,1),N(74,1),N(72,1), N(69,3),N(0,1),N(60,1),N(64,1),N(69,1),
 N(71,3),N(0,1),N(64,1),N(72,1),N(71,1), N(69,4),N(0,4),
};
static uint8_t run_mel[64 * 2], run_bass[16 * 2];       /* generated at init: original arpeggio tune */

static tune_t tunes[3] = {
    { "Ode to Joy (Beethoven)",  ode_mel,   sizeof ode_mel / 2,   ode_bass, sizeof ode_bass / 2, 480 },
    { "Fur Elise (Beethoven)",   elise_mel, sizeof elise_mel / 2, NULL, 0, 600 },
    { "Mouse Run (original)",    run_mel,   64,                   run_bass, 16, 600 },
};

static uint32_t note_inc(int n) {
    static const uint32_t f100[12] = { 26163,27718,29366,31113,32963,34923,36999,39200,41530,44000,46616,49388 };
    int oct = n / 12 - 5;
    uint64_t f = f100[n % 12];
    if (oct >= 0) f <<= oct; else f >>= -oct;
    return (uint32_t)(f * 4294967296ull / (RATE * 100ull));
}

typedef struct { int idx, left, total; uint32_t ph, inc; } voice_t;

static enum { SRC_NONE, SRC_TUNE, SRC_WAV } src;
static int cur_tune;
static voice_t mv, bv;
static uint64_t frames_played, tick_len;
static uint8_t *wav; static size_t wav_len, wav_data, wav_data_len; static int wav_ch, wav_rate;
static uint64_t wav_pos16;                  /* 16.16 source frame position */
static char title[40];
static bool paused, ended_flag;
static int vol = 70;
static int hist[16], hist_n, level_acc, level_cnt;

static void voice_next(voice_t *v, const uint8_t *seq, int n, int tick) {
    v->idx = (v->idx + 1) % n;
    int note = seq[v->idx * 2], dur = seq[v->idx * 2 + 1];
    v->total = v->left = dur * tick;
    v->inc = note ? note_inc(note) : 0;
}

static void start_tune(int i) {
    cur_tune = i; src = SRC_TUNE; frames_played = 0; ended_flag = false;
    const tune_t *t = &tunes[i];
    kstrcpy_n(title, t->name, sizeof title);
    tick_len = (uint64_t)RATE * 60 / t->tpm / 2;
    mv.idx = t->mn - 1; mv.left = 0; mv.ph = 0;
    bv.idx = t->bn ? t->bn - 1 : 0; bv.left = 0; bv.ph = 0;
    voice_next(&mv, t->mel, t->mn, (int)tick_len);
    if (t->bn) voice_next(&bv, t->bass, t->bn, (int)tick_len);
}

static int render_tune(int16_t *o, int frames) {
    const tune_t *t = &tunes[cur_tune];
    for (int i = 0; i < frames; i++) {
        int s = 0;
        if (mv.inc) {
            int env = 256 - 190 * (mv.total - mv.left) / (mv.total ? mv.total : 1);
            int sq = (mv.ph & 0x80000000u) ? 1 : -1;
            if ((mv.ph >> 30) == 1) sq = 1;                      /* 75% duty: brighter, more 8-bit */
            s += sq * 5500 * env / 256;
            mv.ph += mv.inc;
        }
        if (t->bn && bv.inc) {
            int p = (int)(bv.ph >> 16);
            int tri = (p < 32768 ? p * 2 : (65535 - p) * 2) - 32768;
            s += tri * 3500 / 32768;
            bv.ph += bv.inc;
        }
        o[i * 2] = o[i * 2 + 1] = (int16_t)s;
        if (--mv.left <= 0) voice_next(&mv, t->mel, t->mn, (int)tick_len);
        if (t->bn && --bv.left <= 0) voice_next(&bv, t->bass, t->bn, (int)tick_len);
    }
    frames_played += (uint64_t)frames;
    if (mv.idx == 0 && mv.left > mv.total - frames && frames_played > (uint64_t)RATE * 2) { /* wrapped: tune finished */ }
    return frames;
}

static uint32_t rdle(const uint8_t *p, int n) { uint32_t v = 0; for (int i = 0; i < n; i++) v |= (uint32_t)p[i] << (8 * i); return v; }

static int render_wav(int16_t *o, int frames) {
    uint64_t total = (uint64_t)wav_data_len / (uint64_t)(wav_ch * 2);
    uint64_t step = ((uint64_t)wav_rate << 16) / RATE;
    for (int i = 0; i < frames; i++) {
        uint64_t f = wav_pos16 >> 16;
        if (f >= total) { for (; i < frames; i++) o[i * 2] = o[i * 2 + 1] = 0; ended_flag = true; src = SRC_NONE; return frames; }
        const uint8_t *p = wav + wav_data + f * wav_ch * 2;
        int l = (int16_t)rdle(p, 2), r = wav_ch == 2 ? (int16_t)rdle(p + 2, 2) : l;
        o[i * 2] = (int16_t)l; o[i * 2 + 1] = (int16_t)r;
        wav_pos16 += step;
    }
    return frames;
}

static void render(int16_t *o, int frames) {
    if (paused || src == SRC_NONE) { memset(o, 0, (size_t)frames * 4); return; }
    if (src == SRC_TUNE) render_tune(o, frames); else render_wav(o, frames);
    int peak = 0;
    for (int i = 0; i < frames * 2; i++) {
        int v = o[i] * vol / 100;
        o[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
        int a = v < 0 ? -v : v; if (a > peak) peak = a;
    }
    level_acc = peak > level_acc ? peak : level_acc;
    if (++level_cnt >= 1) { hist[hist_n++ & 15] = level_acc * 100 / 20000; level_acc = 0; level_cnt = 0; }
}

static inline uint16_t inw_(uint16_t port) { uint16_t v; __asm__ volatile ("inw %1, %0" : "=a"(v) : "Nd"(port)); return v; }
/* ----------------------------------------------------------------- driver */
const char *audio_name(void) { return !ok ? "none (no working AC97/HD Audio controller)" : use_hda ? "Intel HD Audio" : "AC97"; }

bool audio_init(void) {
    uint8_t b, d, f;
    bool ac97 = pci_find_class(0x04, 0x01, 0x00, &b, &d, &f);
    if (!ac97 && !pci_find_class(0x04, 0x03, 0x00, &b, &d, &f)) { serial_puts("audio: no AC97 or HD Audio controller\n"); return false; }
    use_hda = !ac97;
    if (use_hda) {                                                       /* Intel HDA: same buffers, different controller */
        uint8_t *hm = pmm_alloc_contig(NBUF * BUFFR * 4 / 4096);
        if (!hm) return false;
        memset(hm, 0, NBUF * BUFFR * 4);
        for (int i = 0; i < NBUF; i++) bufs[i] = (int16_t *)(hm + (size_t)i * BUFFR * 4);
        if (!hda_init(b, d, f, (uint64_t)hm - mem_hhdm(), NBUF, BUFFR * 4)) return false;
        for (int i = 0; i < 64; i++) { static const int root[4] = { 57, 53, 60, 55 }, pat[4] = { 0, 7, 12, 7 }; run_mel[i * 2] = (uint8_t)(root[i / 16] + 12 + pat[i % 4]); run_mel[i * 2 + 1] = 1; }
        for (int i = 0; i < 16; i++) { static const int r[4] = { 45, 41, 48, 43 }; run_bass[i * 2] = (uint8_t)r[i / 4]; run_bass[i * 2 + 1] = 16; }
        ok = true;
        return true;
    }
    uint32_t cmd = pci_read32(b, d, f, 0x04);
    pci_write32(b, d, f, 0x04, (cmd & 0xFFFF) | 0x05);                   /* I/O space + bus master */
    nam = (uint16_t)(pci_read32(b, d, f, 0x10) & 0xFFFC);
    nabm = (uint16_t)(pci_read32(b, d, f, 0x14) & 0xFFFC);

    outl(nabm + 0x2C, 0x02);                                             /* cold reset released */
    for (int i = 0; i < 100000 && !(inl(nabm + 0x30) & 0x100); i++) io_wait();
    outw(nam + 0x00, 1);
    for (int i = 0; i < 1000; i++) io_wait();
    outw(nam + 0x02, 0x0000);                                            /* master: 0 dB, unmuted */
    outw(nam + 0x18, 0x0808);                                            /* PCM out */
    outb(nabm + 0x1B, 0x02);                                             /* reset PCM-out registers */
    for (int i = 0; i < 10000 && (inb(nabm + 0x1B) & 2); i++) io_wait();

    bdl = pmm_alloc_contig(1);
    uint8_t *mem = pmm_alloc_contig(NBUF * BUFFR * 4 / 4096);
    if (!bdl || !mem) return false;
    memset(mem, 0, NBUF * BUFFR * 4);
    uint64_t hh = mem_hhdm();
    for (int i = 0; i < NBUF; i++) {
        bufs[i] = (int16_t *)(mem + (size_t)i * BUFFR * 4);
        bdl[i].addr = (uint32_t)((uint64_t)bufs[i] - hh);
        bdl[i].samples = BUFFR * 2;
        bdl[i].flags = 0;
    }
    outl(nabm + 0x10, (uint32_t)((uint64_t)bdl - hh));

    for (int i = 0; i < 64; i++) {                                        /* "Mouse Run": Am - F - C - G arpeggios */
        static const int root[4] = { 57, 53, 60, 55 }, pat[4] = { 0, 7, 12, 7 };
        run_mel[i * 2] = (uint8_t)(root[i / 16] + 12 + pat[i % 4] + ((i / 4) % 2 ? 0 : 0));
        run_mel[i * 2 + 1] = 1;
    }
    for (int i = 0; i < 16; i++) { static const int r[4] = { 45, 41, 48, 43 }; run_bass[i * 2] = (uint8_t)r[i / 4]; run_bass[i * 2 + 1] = 16; }
    run_mel[0] = run_mel[0];
    ok = true;
    { char m[96]; ksnprintf(m, sizeof m, "audio: AC97 ready nam=%x nabm=%x master=%x pcm=%x vid=%x%x\n", nam, nabm, inw_(nam+2), inw_(nam+0x18), inw_(nam+0x7C), inw_(nam+0x7E)); serial_puts(m); }
    return true;
}

bool audio_ready(void) { return ok; }

void audio_poll(void) {
    if (!ok) return;
    if (!started) {
        for (int i = 0; i < AHEAD; i++) { render(bufs[fill_idx], BUFFR); fill_idx = (fill_idx + 1) % NBUF; }
        if (use_hda) hda_start();
        else { outb(nabm + 0x15, (uint8_t)((fill_idx + NBUF - 1) % NBUF)); outb(nabm + 0x1B, 0x01); }   /* run */
        started = true;
        return;
    }
    for (;;) {
        int civ = use_hda ? hda_index() : inb(nabm + 0x14) & 31;
        int ahead = (fill_idx - civ + NBUF) % NBUF;
        if (ahead >= AHEAD) break;
        render(bufs[fill_idx], BUFFR);
        fill_idx = (fill_idx + 1) % NBUF;
        if (!use_hda) outb(nabm + 0x15, (uint8_t)((fill_idx + NBUF - 1) % NBUF));
    }
    if (!use_hda && (inb(nabm + 0x16) & 0x01)) outb(nabm + 0x1B, 0x01);           /* DMA halted (underrun): kick it again */
}

/* ------------------------------------------------------------------- API */
int tune_count(void) { return 3; }
const char *tune_name(int i) { return tunes[i % 3].name; }
void audio_play_tune(int i) { kfree(wav); wav = NULL; paused = false; start_tune(i % 3); }

void audio_play_wav(uint8_t *data, size_t len, const char *name) {
    uint8_t *old = wav; wav = NULL; src = SRC_NONE; kfree(old);
    paused = false; ended_flag = false;
    if (len < 44 || kstrncmp((const char *)data, "RIFF", 4) || kstrncmp((const char *)data + 8, "WAVE", 4)) { kfree(data); return; }
    size_t p = 12; bool got_fmt = false, got_data = false;
    while (p + 8 <= len) {
        uint32_t cl = rdle(data + p + 4, 4);
        if (!kstrncmp((const char *)data + p, "fmt ", 4) && p + 8 + 16 <= len) {
            uint32_t fmt = rdle(data + p + 8, 2); wav_ch = (int)rdle(data + p + 10, 2);
            wav_rate = (int)rdle(data + p + 12, 4); uint32_t bits = rdle(data + p + 22, 2);
            got_fmt = (fmt == 1 && bits == 16 && (wav_ch == 1 || wav_ch == 2) && wav_rate >= 8000 && wav_rate <= 96000);
        } else if (!kstrncmp((const char *)data + p, "data", 4)) {
            wav_data = p + 8; wav_data_len = cl; if (wav_data + cl > len) wav_data_len = len - wav_data;
            got_data = true; break;
        }
        p += 8 + cl + (cl & 1);
    }
    if (!got_fmt || !got_data) { kfree(data); return; }
    wav = data; wav_len = len; wav_pos16 = 0; frames_played = 0;
    kstrcpy_n(title, name, sizeof title);
    src = SRC_WAV;
}

void audio_pause(bool p) { paused = p; }
bool audio_paused(void) { return paused; }
bool audio_playing(void) { return src != SRC_NONE && !paused; }
bool audio_ended(void) { bool e = ended_flag; ended_flag = false; return e; }
void audio_set_volume(int v) { vol = v < 0 ? 0 : v > 100 ? 100 : v; }
int  audio_volume(void) { return vol; }
const char *audio_title(void) { return src == SRC_NONE && !title[0] ? "Nothing playing" : title; }
int audio_pos_ms(void) {
    if (src == SRC_WAV) return (int)((wav_pos16 >> 16) * 1000 / (uint64_t)wav_rate);
    return (int)(frames_played * 1000 / RATE);
}
int audio_len_ms(void) {
    if (src == SRC_WAV && wav_ch) return (int)((uint64_t)wav_data_len / (uint64_t)(wav_ch * 2) * 1000 / (uint64_t)wav_rate);
    return 0;
}
int audio_level(int band) { return hist[(hist_n - 1 - band) & 15]; }
