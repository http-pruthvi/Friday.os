#include "kernel.h"

#define QSIZE 64
static volatile uint16_t q[QSIZE];
static volatile uint32_t q_head, q_tail;

static bool shift, ctrl;
static bool ushift, uctrl;                           /* modifiers reported by a USB keyboard */
bool kbd_shift_down(void) { return shift || ushift; }
bool kbd_ctrl_down(void) { return ctrl || uctrl; }
void kbd_set_mods(bool s, bool c) { ushift = s; uctrl = c; }
static bool ext;                       /* saw 0xE0 prefix */

/* scancode set 1 (the PS/2 controller translates set 2 to this by default) */
static const char normal_map[0x3A] =
    "\0\033" "1234567890-=\b\t" "qwertyuiop[]\n\0" "asdfghjkl;'`\0\\" "zxcvbnm,./\0*\0 ";
static const char shift_map[0x3A] =
    "\0\033" "!@#$%^&*()_+\b\t" "QWERTYUIOP{}\n\0" "ASDFGHJKL:\"~\0|" "ZXCVBNM<>?\0*\0 ";

static void push(uint16_t c) {
    uint32_t next = (q_head + 1) % QSIZE;
    if (next == q_tail) return;        /* full: drop */
    q[q_head] = c;
    q_head = next;
}

void kbd_inject(uint16_t key) { uint64_t fl = irq_save(); push(key); irq_restore(fl); }

int kbd_get(void) {
    if (q_tail == q_head) return -1;
    uint16_t c = q[q_tail];
    q_tail = (q_tail + 1) % QSIZE;
    return c;
}

void kbd_init(void) {
    for (int i = 0; i < 64 && (inb(0x64) & 0x01); i++) (void)inb(0x60);   /* bounded: a PC without PS/2 reads 0xFF forever */
}

void kbd_irq_c(void) {
    uint8_t status = inb(0x64);
    if ((status & 0x01) && !(status & 0x20)) {
        uint8_t sc = inb(0x60);
        if (sc == 0xE0) { ext = true; }
        else {
            bool release = sc & 0x80;
            uint8_t code = sc & 0x7F;
            if (ext && code == 0x1D) ctrl = !release;                /* right Ctrl */
            else if (ext) {
                if (!release) {
                    switch (code) {
                    case 0x48: push(KEY_UP);    break;
                    case 0x50: push(KEY_DOWN);  break;
                    case 0x4B: push(KEY_LEFT);  break;
                    case 0x4D: push(KEY_RIGHT); break;
                    case 0x47: push(KEY_HOME);  break;
                    case 0x4F: push(KEY_END);   break;
                    case 0x49: push(KEY_PGUP);  break;
                    case 0x51: push(KEY_PGDN);  break;
                    case 0x53: push(KEY_DEL);   break;
                    default: break;
                    }
                }
            } else {
                if (code == 0x2A || code == 0x36) shift = !release;
                else if (code == 0x1D) ctrl = !release;                    /* left Ctrl */
                else if (!release && code < 0x3A) {
                    char c = shift ? shift_map[code] : normal_map[code];
                    if (ctrl && normal_map[code] >= 'a' && normal_map[code] <= 'z') push((uint16_t)(KEY_CTRL | (uint8_t)normal_map[code]));   /* Ctrl+letter */
                    else if (c) push((uint8_t)c);
                }
            }
            ext = false;
        }
    }
    outb(0x20, 0x20);                  /* EOI master */
}
