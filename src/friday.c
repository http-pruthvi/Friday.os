#include "kernel.h"

/* "Friday" voice bridge. A host program (Python/Whisper/Groq...) turns speech into a tiny binary
 * packet and writes it to VirtualBox COM2 (Named Pipe). The kernel only parses packets:
 *
 *   0xAA 0x55 CMD ARG [ARG bytes of text for CMD_TEXT]
 *
 * CMD_LAUNCH app | CMD_CLOSE | CMD_LAUNCHER | CMD_TEXT len | CMD_PING | CMD_MINIMIZE |
 * CMD_REBOOT 0xA5 | CMD_SHUTDOWN 0xA5 | CMD_PLAY track | CMD_PAUSE (toggle) | CMD_VOLUME 0..100.  Every accepted packet is acknowledged with 0x06 on COM2. */

#define COM2 0x2F8
enum { CMD_LAUNCH = 1, CMD_CLOSE, CMD_LAUNCHER, CMD_TEXT, CMD_PING, CMD_MINIMIZE, CMD_REBOOT, CMD_SHUTDOWN, CMD_PLAY, CMD_PAUSE, CMD_VOLUME, CMD_ASK };

#define RB 512
static volatile uint8_t rb[RB];
static volatile uint32_t rb_h, rb_t;

static int  st, cmd, arg, plen;
static char payload[256];
static uint64_t beep_end, heard_until;
static char heard[48];

static bool uart_ok;

void friday_init(void) {
    outb(COM2 + 7, 0xA5);                                               /* no UART at 0x2F8? (floating bus reads 0xFF) */
    if (inb(COM2 + 7) != 0xA5) { serial_puts("friday: COM2 not present (bridge disabled)\n"); return; }
    outb(COM2 + 7, 0x5A);
    if (inb(COM2 + 7) != 0x5A) { serial_puts("friday: COM2 not present (bridge disabled)\n"); return; }
    uart_ok = true;
    outb(COM2 + 1, 0x00);
    outb(COM2 + 3, 0x80); outb(COM2 + 0, 0x01); outb(COM2 + 1, 0x00);   /* 115200 baud */
    outb(COM2 + 3, 0x03);                                               /* 8N1 */
    outb(COM2 + 2, 0x07);                                               /* FIFO on, interrupt on every byte */
    outb(COM2 + 4, 0x0B);                                               /* DTR, RTS, OUT2 (IRQ enable) */
    outb(COM2 + 1, 0x01);                                               /* interrupt on received data */
}

void friday_irq_c(void) {
    for (int n = 0; uart_ok && n < 64 && (inb(COM2 + 5) & 1); n++) {
        uint8_t c = inb(COM2);
        uint32_t n = (rb_h + 1) % RB;
        if (n != rb_t) { rb[rb_h] = c; rb_h = n; }
    }
    outb(0x20, 0x20);
}

static void ack(void) {
    if (!uart_ok) return;
    for (int i = 0; i < 1000 && !(inb(COM2 + 5) & 0x20); i++) io_wait();
    outb(COM2, 0x06);
}

static void tx_byte(uint8_t c) {
    for (int i = 0; i < 2000 && !(inb(COM2 + 5) & 0x20); i++) io_wait();
    outb(COM2, c);
}
/* text for the host to speak: 0x02 <ascii text> 0x03 (the host bridge reads it, the ack byte stays 0x06) */
void friday_say(const char *s) {
    if (!uart_ok) return;
    tx_byte(0x02);
    for (int i = 0; i < 400 && s[i]; i++) tx_byte((uint8_t)(s[i] == '\n' ? ' ' : (s[i] >= 32 && s[i] < 127) ? s[i] : '?'));
    tx_byte(0x03);
}

void beep(int hz, int ms) {
    if (!theme.snd || hz <= 0) return;
    uint32_t d = 1193180u / (uint32_t)hz;
    outb(0x43, 0xB6); outb(0x42, d & 255); outb(0x42, (d >> 8) & 255);
    outb(0x61, inb(0x61) | 3);
    beep_end = ticks + (uint64_t)(ms + 9) / 10;
}

const char *friday_status(void) { return ticks < heard_until ? heard : NULL; }

static void run(void) {
    bool ok = true;
    switch (cmd) {
    case CMD_LAUNCH:
        if (arg >= 0 && arg < NAPPS) { wm_launch(arg); notify("Friday", app_names[arg]); } else ok = false;
        break;
    case CMD_CLOSE:    { window_t *w = wm_front(); if (w) wm_close(w); break; }
    case CMD_MINIMIZE: { window_t *w = wm_front(); if (w) w->minimized = true; break; }
    case CMD_LAUNCHER: desk_toggle_launcher(); break;
    case CMD_TEXT:
        payload[plen] = 0;
        kstrcpy_n(heard, payload, sizeof heard);
        heard_until = ticks + 400;
        notify("Friday heard", payload);
        break;
    case CMD_ASK:                                                       /* spoken question: Friday AI answers (and may open an app); the answer goes back over COM2 for text-to-speech */
        payload[plen] = 0;
        ai_voice_ask(payload);
        break;
    case CMD_PING: break;
    case CMD_PLAY:   audio_play_tune(arg); notify("Friday", audio_title()); break;
    case CMD_PAUSE:  audio_pause(!audio_paused()); break;
    case CMD_VOLUME: audio_set_volume(arg); break;
    case CMD_REBOOT:   if (arg == 0xA5) power_reboot(); else ok = false; break;
    case CMD_SHUTDOWN: if (arg == 0xA5) power_shutdown(); else ok = false; break;
    default: ok = false;
    }
    if (ok) { beep(1320, 30); ack(); serial_puts("friday: ok\n"); }
}

static void drain(void) {
    for (int n = 0; uart_ok && n < 64 && (inb(COM2 + 5) & 1); n++) {
        uint8_t c = inb(COM2);
        uint32_t n = (rb_h + 1) % RB;
        if (n != rb_t) { rb[rb_h] = c; rb_h = n; }
    }
}

bool friday_poll(void) {
    bool dirty = false;
    uint64_t fl = irq_save();                    /* the PIC is edge-triggered: also poll so no byte is stranded */
    drain();
    irq_restore(fl);
    if (beep_end && ticks >= beep_end) { outb(0x61, inb(0x61) & ~3); beep_end = 0; }
    while (rb_t != rb_h) {
        uint8_t c = rb[rb_t]; rb_t = (rb_t + 1) % RB;
        switch (st) {
        case 0: st = (c == 0xAA) ? 1 : 0; break;
        case 1: st = (c == 0x55) ? 2 : (c == 0xAA ? 1 : 0); break;
        case 2: cmd = c; st = 3; break;
        case 3:
            arg = c;
            if ((cmd == CMD_TEXT || cmd == CMD_ASK) && arg > 0) { plen = 0; st = 4; if (arg > (int)sizeof payload - 1) arg = (int)sizeof payload - 1; }
            else { plen = 0; st = 0; run(); dirty = true; }
            break;
        case 4:
            if (c >= 32 && c < 127) payload[plen++] = (char)c; else payload[plen++] = '?';
            if (plen >= arg) { st = 0; run(); dirty = true; }
            break;
        }
    }
    return dirty;
}
