#include "kernel.h"

#define PS2_DATA   0x60
#define PS2_STATUS 0x64
#define PS2_CMD    0x64

volatile mouse_state_t mouse;

/* Event queue: every packet is kept, so a quick press+release is never lost when the
 * main loop is busy redrawing. */
#define MQ 128
static volatile mouse_event_t mq[MQ];
static volatile uint32_t mq_head, mq_tail;

static void mq_push(int x, int y, int b, int dz) {
    uint32_t next = (mq_head + 1) % MQ;
    if (next == mq_tail) {                       /* full: merge into the newest event if possible */
        uint32_t last = (mq_head + MQ - 1) % MQ;
        if (mq[last].buttons == b && !dz) { mq[last].x = x; mq[last].y = y; }
        return;
    }
    mq[mq_head].x = x; mq[mq_head].y = y; mq[mq_head].buttons = b; mq[mq_head].dz = dz;
    mq_head = next;
}

bool mouse_pop(mouse_event_t *e) {
    uint64_t fl = irq_save();
    bool ok = (mq_tail != mq_head);
    if (ok) {
        e->x = mq[mq_tail].x; e->y = mq[mq_tail].y;
        e->buttons = mq[mq_tail].buttons; e->dz = mq[mq_tail].dz;
        mq_tail = (mq_tail + 1) % MQ;
    }
    irq_restore(fl);
    return ok;
}

static int     packet_len = 3;                   /* 4 when the wheel (IntelliMouse) is enabled */
/* counters (Terminal `mouse`): a rising "resync" or "timeout" number means PS/2 bytes are being lost (slow interrupts in a VM) */
static uint32_t st_pkts, st_resync, st_timeout, st_ovf, st_usb, st_jump;
static uint64_t last_byte_tick;
/* ring of the last 64 pointer events for the Terminal `mouse trace` command: raw numbers as the hardware gave them and the position they produced */
typedef struct { uint64_t t; char k; int a, b, c, d; } mtr_t;
static mtr_t mtr[64]; static unsigned mtr_n;
static void mtrace(char k, int a, int b, int c, int d) { mtr_t *e = &mtr[mtr_n++ & 63]; e->t = ticks; e->k = k; e->a = a; e->b = b; e->c = c; e->d = d; }
void mouse_trace_raw(int x, int y, int sx, int sy) { mtrace('A', x, y, sx, sy); }          /* USB tablet: raw x,y and the screen position they were scaled to */
void mouse_trace_clear(void) { mtr_n = 0; }
int mouse_trace_line(int i, char *out, size_t n) {                                          /* i = 0 is the oldest of the last <= 24 events; returns 0 when there is no such event */
    unsigned total = mtr_n > 24 ? 24 : mtr_n;
    if ((unsigned)i >= total) return 0;
    mtr_t *e = &mtr[(mtr_n - total + (unsigned)i) & 63];
    uint64_t t0 = mtr[(mtr_n - 1) & 63].t;
    if (e->k == 'P') ksnprintf(out, n, "-%lu ms  PS/2 b0=0x%02x dx=%d dy=%d -> %d,%d\n", (unsigned long)((t0 - e->t) * 10), e->a, e->b, e->c, e->d >> 16, e->d & 0xFFFF);
    else if (e->k == 'A') ksnprintf(out, n, "-%lu ms  tablet raw %d,%d -> %d,%d\n", (unsigned long)((t0 - e->t) * 10), e->a, e->b, e->c, e->d);
    else ksnprintf(out, n, "-%lu ms  USB rel dx=%d dy=%d -> %d,%d\n", (unsigned long)((t0 - e->t) * 10), e->a, e->b, e->c, e->d);
    return 1;
}
void mouse_stats(char *out, size_t n) {
    ksnprintf(out, n, "PS/2 packets %u (%d-byte), bad first byte %u, timeouts %u, overflow drops %u, jumps filtered %u; USB reports %u; pos %d,%d\n",
              st_pkts, packet_len, st_resync, st_timeout, st_ovf, st_jump, st_usb, mouse.x, mouse.y);
}

static uint8_t packet[4];
static int     packet_idx;

static bool wait_write(void) {
    for (int i = 0; i < 100000; i++)
        if (!(inb(PS2_STATUS) & 0x02)) return true;
    return false;
}

static bool wait_read(void) {
    for (int i = 0; i < 100000; i++)
        if (inb(PS2_STATUS) & 0x01) return true;
    return false;
}

static bool mouse_write(uint8_t v) {
    if (!wait_write()) return false;
    outb(PS2_CMD, 0xD4);              /* next byte goes to the mouse */
    if (!wait_write()) return false;
    outb(PS2_DATA, v);
    if (!wait_read()) return false;
    return inb(PS2_DATA) == 0xFA;     /* ACK */
}

bool mouse_init(void) {
    /* flush any stale output */
    for (int i = 0; i < 64 && (inb(PS2_STATUS) & 0x01); i++) (void)inb(PS2_DATA);   /* bounded: no PS/2 controller reads 0xFF forever */
    if (inb(PS2_STATUS) == 0xFF) { mouse.x = (int)fb.width / 2; mouse.y = (int)fb.height / 2; return false; }   /* floating bus: no controller (USB-only PC) */

    if (!wait_write()) return false;
    outb(PS2_CMD, 0xA8);              /* enable auxiliary device */

    if (!wait_write()) return false;
    outb(PS2_CMD, 0x20);              /* read controller config */
    if (!wait_read()) return false;
    uint8_t cfg = inb(PS2_DATA);
    cfg |= 0x03;                      /* enable IRQ1 (keyboard) and IRQ12 (mouse) */
    cfg &= ~0x20;                     /* enable mouse clock */

    if (!wait_write()) return false;
    outb(PS2_CMD, 0x60);              /* write controller config */
    if (!wait_write()) return false;
    outb(PS2_DATA, cfg);

    if (!mouse_write(0xF6)) return false;   /* defaults */

    /* IntelliMouse magic sequence: sample rates 200,100,80 then read the device ID (3 = wheel) */
    if (mouse_write(0xF3) && mouse_write(200) && mouse_write(0xF3) && mouse_write(100) &&
        mouse_write(0xF3) && mouse_write(80) && mouse_write(0xF2) && wait_read()) {
        uint8_t id = inb(PS2_DATA);
        if (id == 3 || id == 4) packet_len = 4;
    }
    if (!mouse_write(0xF4)) return false;   /* enable streaming */

    mouse.x = (int)fb.width  / 2;   /* gfx_init() must have run */
    mouse.y = (int)fb.height / 2;
    packet_idx = 0;
    return true;
}

static void handle_packet(void) {
    uint8_t b0 = packet[0];
    if (b0 & 0xC0) { st_ovf++; return; }            /* x/y overflow: drop */

    int dx = (int)packet[1] - ((b0 & 0x10) ? 256 : 0);
    int dy = (int)packet[2] - ((b0 & 0x20) ? 256 : 0);
    int dz = 0;
    if (packet_len == 4) {
        uint8_t z = packet[3] & 0x0F;
        dz = (z & 0x08) ? (int)z - 16 : (int)z;
    }

    if (dx > 127 || dx < -127 || dy > 127 || dy < -127) { st_jump++; return; }    /* -128 only comes from a misaligned packet */
    st_pkts++;
    int nx = mouse.x + dx;
    int ny = mouse.y - dy;            /* PS/2 y grows upward */
    if (nx < 0) nx = 0;
    if (ny < 0) ny = 0;
    if (nx >= (int)fb.width)  nx = (int)fb.width  - 1;
    if (ny >= (int)fb.height) ny = (int)fb.height - 1;

    mouse.x = nx;
    mouse.y = ny;
    mouse.left   = b0 & 0x01;
    mouse.right  = b0 & 0x02;
    mouse.middle = b0 & 0x04;
    mouse.moved  = true;
    mtrace('P', b0, dx, dy, (nx << 16) | (ny & 0xFFFF));
    mq_push(nx, ny, (b0 & 7), dz);
}

/* USB mouse: same state and event queue as the PS/2 mouse */
void mouse_move(int dx, int dy, int buttons, int wheel) {
    uint64_t fl = irq_save();
    int nx = mouse.x + dx, ny = mouse.y + dy;
    if (nx < 0) nx = 0;
    if (ny < 0) ny = 0;
    if (nx >= (int)fb.width)  nx = (int)fb.width  - 1;
    if (ny >= (int)fb.height) ny = (int)fb.height - 1;
    st_usb++;
    mtrace('R', dx, dy, nx, ny);
    mouse.x = nx; mouse.y = ny;
    mouse.left = buttons & 1; mouse.right = buttons & 2; mouse.middle = buttons & 4;
    mouse.moved = true;
    mq_push(nx, ny, buttons & 7, wheel);
    irq_restore(fl);
}

void mouse_abs(int x, int y, int buttons, int wheel) {
    uint64_t fl = irq_save();
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x >= (int)fb.width)  x = (int)fb.width  - 1;
    if (y >= (int)fb.height) y = (int)fb.height - 1;
    st_usb++;
    mouse.x = x; mouse.y = y;
    mouse.left = buttons & 1; mouse.right = buttons & 2; mouse.middle = buttons & 4;
    mouse.moved = true;
    mq_push(x, y, buttons & 7, wheel);
    irq_restore(fl);
}

/* called from irq12_stub in cpu.asm.
 * The bytes of one packet arrive within a millisecond or two. If the next byte comes much later, a byte was lost (a VM that delays the interrupt overwrites
 * the one-byte output buffer), so the half packet is dropped; otherwise the whole stream stays shifted and the pointer jumps around. */
void mouse_irq_c(void) {
    uint8_t status = inb(PS2_STATUS);
    for (int guard = 0; guard < 32 && (status & 0x01) && (status & 0x20); guard++) {   /* data present, from aux */
        uint8_t d = inb(PS2_DATA);

        if (packet_idx > 0 && ticks - last_byte_tick >= 3) { packet_idx = 0; st_timeout++; }
        last_byte_tick = ticks;
        if (packet_idx == 0 && ((d & 0x08) == 0 || d == 0xFA || d == 0xAA)) {
            st_resync++;                  /* out of sync: the first byte must have bit 3 set (ACK / self-test bytes are not packets) */
        } else {
            packet[packet_idx++] = d;
            if (packet_idx == packet_len) {
                packet_idx = 0;
                handle_packet();
            }
        }
        status = inb(PS2_STATUS);
    }
    outb(0xA0, 0x20);                 /* EOI slave */
    outb(0x20, 0x20);                 /* EOI master */
}
