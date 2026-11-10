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

static uint8_t packet[4];
static int     packet_idx;
static int     packet_len = 3;                   /* 4 when the wheel (IntelliMouse) is enabled */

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
    if (b0 & 0xC0) return;            /* x/y overflow: drop */

    int dx = (int)packet[1] - ((b0 & 0x10) ? 256 : 0);
    int dy = (int)packet[2] - ((b0 & 0x20) ? 256 : 0);
    int dz = 0;
    if (packet_len == 4) {
        uint8_t z = packet[3] & 0x0F;
        dz = (z & 0x08) ? (int)z - 16 : (int)z;
    }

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
    mouse.x = nx; mouse.y = ny;
    mouse.left = buttons & 1; mouse.right = buttons & 2; mouse.middle = buttons & 4;
    mouse.moved = true;
    mq_push(nx, ny, buttons & 7, wheel);
    irq_restore(fl);
}

/* called from irq12_stub in cpu.asm */
void mouse_irq_c(void) {
    uint8_t status = inb(PS2_STATUS);
    while ((status & 0x01) && (status & 0x20)) {   /* data present, from aux */
        uint8_t d = inb(PS2_DATA);

        if (packet_idx == 0 && !(d & 0x08)) {
            /* out of sync: first byte must have bit 3 set */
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
