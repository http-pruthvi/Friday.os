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
static const char us_n[0x3A] =
    "\0\033" "1234567890-=\b\t" "qwertyuiop[]\n\0" "asdfghjkl;'`\0\\" "zxcvbnm,./\0*\0 ";
static const char us_s[0x3A] =
    "\0\033" "!@#$%^&*()_+\b\t" "QWERTYUIOP{}\n\0" "ASDFGHJKL:\"~\0|" "ZXCVBNM<>?\0*\0 ";

static char normal_map[0x3A], shift_map[0x3A];
static int layout; static bool lay_ok;
static const char *const lay_name[] = { "US English (QWERTY)", "UK English", "Dvorak" };
int kbd_layout_count(void) { return 3; }
const char *kbd_layout_name(int i) { return i >= 0 && i < 3 ? lay_name[i] : "?"; }
int kbd_layout(void) { return layout; }
static void put(int sc0, const char *n, const char *sh) {
    for (int i = 0; n[i]; i++) { normal_map[sc0 + i] = n[i]; shift_map[sc0 + i] = sh[i]; }
}
void kbd_set_layout(int l) {
    if (l < 0 || l > 2) l = 0;
    uint64_t fl = irq_save();
    for (int i = 0; i < 0x3A; i++) { normal_map[i] = us_n[i]; shift_map[i] = us_s[i]; }
    if (l == 1) {                                  /* UK: " on 2, @ on ', # key (no pound sign: font is ASCII) */
        shift_map[0x03] = '"'; shift_map[0x28] = '@'; shift_map[0x04] = '#';
        normal_map[0x2B] = '#'; shift_map[0x2B] = '~';
    } else if (l == 2) {                           /* Dvorak */
        put(0x10, "',.pyfgcrl/=", "\"<>PYFGCRL?+");
        put(0x1E, "aoeuidhtns-", "AOEUIDHTNS_");
        put(0x2C, ";qjkxbmwvz", ":QJKXBMWVZ");
        put(0x0C, "[]", "{}");
    }
    layout = l; lay_ok = true;
    irq_restore(fl);
}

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
    if (!lay_ok) kbd_set_layout(layout);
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
