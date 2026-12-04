#include "kernel.h"

/* Intel e1000 (QEMU "e1000", VirtualBox "Intel PRO/1000 MT Desktop") and a small polled IPv4 stack. */

#define R_CTRL 0x0000
#define R_STATUS 0x0008
#define R_IMC  0x00D8
#define R_RCTL 0x0100
#define R_TCTL 0x0400
#define R_TIPG 0x0410
#define R_RDBAL 0x2800
#define R_RDBAH 0x2804
#define R_RDLEN 0x2808
#define R_RDH  0x2810
#define R_RDT  0x2818
#define R_TDBAL 0x3800
#define R_TDBAH 0x3804
#define R_TDLEN 0x3808
#define R_TDH  0x3810
#define R_TDT  0x3818
#define R_MTA  0x5200
#define R_RAL  0x5400
#define R_RAH  0x5404

typedef struct { uint64_t addr; uint16_t len, csum; uint8_t status, errors; uint16_t special; } __attribute__((packed)) rxd_t;
typedef struct { uint64_t addr; uint16_t len; uint8_t cso, cmd, status, css; uint16_t special; } __attribute__((packed)) txd_t;

#define NRX 32
#define NTX 16
#define BUFSZ 2048

net_info_t net;
static volatile uint8_t *mmio;
static rxd_t *rxd; static txd_t *txd;
static uint8_t *rxbuf, *txbuf;
static int rx_cur, tx_cur;

static inline uint32_t rd(uint32_t r) { return *(volatile uint32_t *)(mmio + r); }
static inline void wr(uint32_t r, uint32_t v) { *(volatile uint32_t *)(mmio + r) = v; }
static uint64_t phys(void *v) { return (uint64_t)v - mem_hhdm(); }

static inline uint16_t be16(uint16_t v) { return (uint16_t)((v >> 8) | (v << 8)); }
static inline uint32_t be32(uint32_t v) { return (v >> 24) | ((v >> 8) & 0xFF00) | ((v << 8) & 0xFF0000) | (v << 24); }
static inline uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }
static inline uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static inline void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static inline void wr32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }

/* ------------------------------------------------------------------ helpers */
bool net_parse_ip(const char *s, uint32_t *ip) {
    uint32_t v = 0; int parts = 0;
    for (;;) {
        if (*s < '0' || *s > '9') return false;
        uint32_t n = 0;
        while (*s >= '0' && *s <= '9') { n = n * 10 + (uint32_t)(*s++ - '0'); if (n > 255) return false; }
        v = v << 8 | n; parts++;
        if (*s == '.') { s++; continue; }
        break;
    }
    if (*s || parts != 4) return false;
    *ip = v;
    return true;
}

void net_ip_str(uint32_t ip, char *out) {
    ksnprintf(out, 16, "%d.%d.%d.%d", (int)(ip >> 24), (int)((ip >> 16) & 255), (int)((ip >> 8) & 255), (int)(ip & 255));
}


/* --------------------------------------------------------------- tx / eth */
static void net_tx(const uint8_t *frame, size_t len) {
    if (!net.present || len > BUFSZ) return;
    int spins = 0;
    while (txd[tx_cur].cmd && !(txd[tx_cur].status & 1) && spins++ < 100000) io_wait();
    uint8_t *b = txbuf + (size_t)tx_cur * BUFSZ;
    memcpy(b, frame, len);
    if (len < 60) { memset(b + len, 0, 60 - len); len = 60; }
    txd[tx_cur].addr = phys(b);
    txd[tx_cur].len = (uint16_t)len;
    txd[tx_cur].cmd = 0x0B;                              /* EOP | IFCS | RS */
    txd[tx_cur].status = 0;
    tx_cur = (tx_cur + 1) % NTX;
    wr(R_TDT, (uint32_t)tx_cur);
}

static const uint8_t BCAST[6] = { 255, 255, 255, 255, 255, 255 };
static uint8_t frame[1600];

static void eth_send(const uint8_t *dst, uint16_t type, const uint8_t *payload, size_t len) {
    if (len > 1500) return;
    memcpy(frame, dst, 6); memcpy(frame + 6, net.mac, 6); wr16(frame + 12, type);
    memcpy(frame + 14, payload, len);
    net_tx(frame, 14 + len);
}

/* --------------------------------------------------------------------- ARP */
static struct { uint32_t ip; uint8_t mac[6]; bool ok; } arp[8];

static void arp_put(uint32_t ip, const uint8_t *mac) {
    int slot = -1;
    for (int i = 0; i < 8; i++) if (arp[i].ok && arp[i].ip == ip) slot = i;
    if (slot < 0) for (int i = 0; i < 8; i++) if (!arp[i].ok) { slot = i; break; }
    if (slot < 0) slot = (int)(ticks % 8);
    arp[slot].ip = ip; memcpy(arp[slot].mac, mac, 6); arp[slot].ok = true;
}

static void arp_send(uint16_t op, const uint8_t *dmac, uint32_t tip) {
    uint8_t p[28];
    wr16(p, 1); wr16(p + 2, 0x0800); p[4] = 6; p[5] = 4; wr16(p + 6, op);
    memcpy(p + 8, net.mac, 6); wr32(p + 14, net.ip);
    if (op == 1) memset(p + 18, 0, 6); else memcpy(p + 18, dmac, 6);
    wr32(p + 24, tip);
    eth_send(op == 1 ? BCAST : dmac, 0x0806, p, 28);
}

static bool arp_resolve(uint32_t ip, uint8_t *mac) {
    for (int attempt = 0; attempt < 3; attempt++) {
        for (int i = 0; i < 8; i++) if (arp[i].ok && arp[i].ip == ip) { memcpy(mac, arp[i].mac, 6); return true; }
        arp_send(1, NULL, ip);
        uint64_t end = ticks + 50;
        while (ticks < end) {
            net_poll();
            for (int i = 0; i < 8; i++) if (arp[i].ok && arp[i].ip == ip) { memcpy(mac, arp[i].mac, 6); return true; }
        }
    }
    return false;
}

/* -------------------------------------------------------------------- IPv4 */
static uint16_t csum(const uint8_t *d, size_t n) {
    uint32_t s = 0;
    for (; n > 1; n -= 2, d += 2) s += (uint32_t)(d[0] << 8 | d[1]);
    if (n) s += (uint32_t)(d[0] << 8);
    while (s >> 16) s = (s & 0xFFFF) + (s >> 16);
    return (uint16_t)~s;
}

static uint8_t pkt[1600];
static uint16_t ip_id;

/* send an IPv4 packet; dmac NULL = resolve via ARP / gateway */
static bool ip_send_raw(uint32_t src, uint32_t dst, uint8_t proto, const uint8_t *pl, size_t len, const uint8_t *dmac) {
    if (len + 20 > 1500) return false;
    uint8_t mac[6];
    if (dmac) memcpy(mac, dmac, 6);
    else {
        uint32_t hop = ((dst & net.mask) == (net.ip & net.mask)) ? dst : net.gw;
        if (!hop || !arp_resolve(hop, mac)) return false;
    }
    uint8_t *h = pkt;
    h[0] = 0x45; h[1] = 0; wr16(h + 2, (uint16_t)(20 + len)); wr16(h + 4, ip_id++); wr16(h + 6, 0x4000);
    h[8] = 64; h[9] = proto; wr16(h + 10, 0); wr32(h + 12, src); wr32(h + 16, dst);
    wr16(h + 10, csum(h, 20));
    memcpy(h + 20, pl, len);
    eth_send(mac, 0x0800, h, 20 + len);
    return true;
}

static bool ip_send(uint32_t dst, uint8_t proto, const uint8_t *pl, size_t len) { return ip_send_raw(net.ip, dst, proto, pl, len, NULL); }

/* -------------------------------------------------------------------- UDP */
static uint8_t udp_buf[1500];

static bool udp_send_to(uint32_t src, uint32_t dst, uint16_t sport, uint16_t dport, const uint8_t *data, size_t len, const uint8_t *dmac) {
    if (len + 8 > sizeof udp_buf) return false;
    wr16(udp_buf, sport); wr16(udp_buf + 2, dport); wr16(udp_buf + 4, (uint16_t)(8 + len)); wr16(udp_buf + 6, 0);
    memcpy(udp_buf + 8, data, len);
    return ip_send_raw(src, dst, 17, udp_buf, 8 + len, dmac);
}

/* ---- UDP sockets for the Linux layer: a bound port + a small queue of received datagrams ---- */
#define US_MAX 8
#define US_Q   8
typedef struct { uint32_t ip; uint16_t port, len; uint8_t d[1472]; } udg_t;
static struct { bool used; uint16_t port; udg_t *q; uint32_t h, t; } usk[US_MAX];
static uint16_t usk_next = 49152;

int udp_sock_open(uint16_t port) {
    for (int i = 0; i < US_MAX; i++)
        if (!usk[i].used) {
            if (!usk[i].q) usk[i].q = kmalloc(sizeof(udg_t) * US_Q);
            if (!usk[i].q) return -1;
            usk[i].used = true; usk[i].h = usk[i].t = 0;
            usk[i].port = port ? port : usk_next++;
            return i;
        }
    return -1;
}
void udp_sock_close(int i) { if (i >= 0 && i < US_MAX) usk[i].used = false; }
uint16_t udp_sock_port(int i) { return usk[i].port; }
bool udp_sock_send(int i, uint32_t ip, uint16_t port, const void *data, size_t len) {
    if (!net.bound || i < 0 || !usk[i].used) return false;
    return udp_send_to(net.ip, ip, usk[i].port, port, data, len, NULL);
}
int udp_sock_pending(int i) { return (i >= 0 && usk[i].used) ? (int)(usk[i].h - usk[i].t) : 0; }
int udp_sock_recv(int i, void *buf, int max, uint32_t *ip, uint16_t *port, bool consume) {     /* datagram length, -1 if nothing queued */
    if (i < 0 || !usk[i].used || usk[i].h == usk[i].t) return -1;
    udg_t *g = &usk[i].q[usk[i].t % US_Q];
    int n = g->len < max ? g->len : max;
    memcpy(buf, g->d, (size_t)n);
    if (ip) *ip = g->ip;
    if (port) *port = g->port;
    if (consume) usk[i].t++;
    return g->len;
}
static void udp_sock_rx(uint16_t dport, uint32_t src, uint16_t sport, const uint8_t *d, size_t n) {
    for (int i = 0; i < US_MAX; i++)
        if (usk[i].used && usk[i].port == dport && usk[i].h - usk[i].t < US_Q) {
            udg_t *g = &usk[i].q[usk[i].h % US_Q];
            g->ip = src; g->port = sport; g->len = (uint16_t)(n > sizeof g->d ? sizeof g->d : n);
            memcpy(g->d, d, g->len);
            usk[i].h++;
            return;
        }
}

/* ------------------------------------------------------------------- DHCP */
enum { D_INIT, D_SELECTING, D_REQUESTING, D_BOUND };
static int dh_state = D_INIT;
static uint32_t dh_xid = 0x46524459, dh_offer, dh_server;
static uint64_t dh_next;

static void dhcp_send(int type) {
    uint8_t b[300];
    memset(b, 0, sizeof b);
    b[0] = 1; b[1] = 1; b[2] = 6; wr32(b + 4, dh_xid); wr16(b + 10, 0x8000);   /* broadcast flag */
    memcpy(b + 28, net.mac, 6);
    wr32(b + 236, 0x63825363);
    int o = 240;
    b[o++] = 53; b[o++] = 1; b[o++] = (uint8_t)type;
    if (type == 3) {
        b[o++] = 50; b[o++] = 4; wr32(b + o, dh_offer); o += 4;
        b[o++] = 54; b[o++] = 4; wr32(b + o, dh_server); o += 4;
    }
    b[o++] = 55; b[o++] = 3; b[o++] = 1; b[o++] = 3; b[o++] = 6;
    b[o++] = 255;
    udp_send_to(0, 0xFFFFFFFF, 68, 67, b, (size_t)(o < 300 ? 300 : o), BCAST);
}

static void dhcp_rx(const uint8_t *d, size_t n) {
    if (n < 241 || d[0] != 2 || rd32(d + 4) != dh_xid || rd32(d + 236) != 0x63825363) return;
    uint32_t yi = rd32(d + 16), mask = 0, gw = 0, dns = 0, srv = 0; int type = 0;
    for (size_t o = 240; o + 1 < n && d[o] != 255;) {
        if (d[o] == 0) { o++; continue; }
        uint8_t code = d[o], l = d[o + 1];
        if (o + 2 + l > n) break;
        const uint8_t *v = d + o + 2;
        if (code == 53) type = v[0];
        else if (code == 1 && l >= 4) mask = rd32(v);
        else if (code == 3 && l >= 4) gw = rd32(v);
        else if (code == 6 && l >= 4) dns = rd32(v);
        else if (code == 54 && l >= 4) srv = rd32(v);
        o += 2 + l;
    }
    if (type == 2 && dh_state == D_SELECTING) {
        dh_offer = yi; dh_server = srv; dh_state = D_REQUESTING; dh_next = 0;
        dhcp_send(3);
        dh_next = ticks + 200;
    } else if (type == 5 && dh_state == D_REQUESTING) {
        net.ip = yi; net.mask = mask ? mask : 0xFFFFFF00; net.gw = gw; net.dns = dns ? dns : gw;
        net.bound = true; dh_state = D_BOUND;
        char a[16], m[160]; net_ip_str(net.ip, a);
        ksnprintf(m, sizeof m, "net: DHCP bound %s\n", a);
        serial_puts(m);
        notify("Network", a);
    }
}

/* -------------------------------------------------------------------- ICMP */
static uint16_t ping_seq, ping_got;
static uint64_t ping_t0, ping_rtt;

static void icmp_rx(uint32_t src, const uint8_t *d, size_t n) {
    if (n < 8) return;
    if (d[0] == 8) {                                           /* echo request -> reply */
        uint8_t r[1480];
        if (n > sizeof r) return;
        memcpy(r, d, n); r[0] = 0; wr16(r + 2, 0); wr16(r + 2, csum(r, n));
        ip_send(src, 1, r, n);
    } else if (d[0] == 0 && rd16(d + 4) == 0x4652 && rd16(d + 6) == ping_seq) {
        ping_got = ping_seq; ping_rtt = ticks - ping_t0;
    }
}

int net_ping(uint32_t ip, int timeout_ms) {
    if (!net.bound) return -1;
    uint8_t p[40];
    memset(p, 0, sizeof p);
    p[0] = 8; wr16(p + 4, 0x4652); wr16(p + 6, ++ping_seq);
    for (int i = 8; i < 40; i++) p[i] = (uint8_t)('a' + i % 23);
    wr16(p + 2, csum(p, 40));
    ping_t0 = ticks;
    if (!ip_send(ip, 1, p, 40)) return -1;
    ping_t0 = ticks;
    uint64_t end = ticks + (uint64_t)timeout_ms / 10;
    while (ticks < end) {
        net_poll();
        if (ping_got == ping_seq) return (int)(ping_rtt * 10);
    }
    return -1;
}

/* --------------------------------------------------------------------- DNS */
static uint16_t dns_id, dns_port = 40000;
static uint32_t dns_ans; static bool dns_done, dns_fail;

static void dns_rx(const uint8_t *d, size_t n) {
    if (n < 12 || rd16(d) != dns_id || !(d[2] & 0x80)) return;
    if ((d[3] & 15) != 0) { dns_fail = true; dns_done = true; return; }
    int qd = rd16(d + 4), an = rd16(d + 6);
    size_t o = 12;
    for (int i = 0; i < qd; i++) {                               /* skip questions */
        while (o < n && d[o]) { if ((d[o] & 0xC0) == 0xC0) { o++; break; } o += (size_t)d[o] + 1; }
        o += 1 + 4;
    }
    for (int i = 0; i < an && o < n; i++) {
        while (o < n && d[o]) { if ((d[o] & 0xC0) == 0xC0) { o++; break; } o += (size_t)d[o] + 1; }
        o++;
        if (o + 10 > n) return;
        int type = rd16(d + o), rl = rd16(d + o + 8);
        o += 10;
        if (type == 1 && rl == 4 && o + 4 <= n) { dns_ans = rd32(d + o); dns_done = true; return; }
        o += (size_t)rl;
    }
    dns_fail = true; dns_done = true;
}

bool net_resolve(const char *name, uint32_t *ip) {
    if (net_parse_ip(name, ip)) return true;
    if (!net.bound || !net.dns) return false;
    uint8_t q[300]; size_t o = 12;
    memset(q, 0, 12);
    dns_id = (uint16_t)(dns_id + 0x1d3b + ticks); dns_port++;
    wr16(q, dns_id); wr16(q + 2, 0x0100); wr16(q + 4, 1);
    const char *p = name;
    while (*p) {
        const char *e = p; while (*e && *e != '.') e++;
        size_t l = (size_t)(e - p);
        if (l == 0 || l > 63 || o + l + 6 > sizeof q) return false;
        q[o++] = (uint8_t)l; memcpy(q + o, p, l); o += l;
        p = *e ? e + 1 : e;
    }
    q[o++] = 0; wr16(q + o, 1); wr16(q + o + 2, 1); o += 4;
    dns_done = dns_fail = false;
    for (int attempt = 0; attempt < 3 && !dns_done; attempt++) {
        udp_send_to(net.ip, net.dns, dns_port, 53, q, o, NULL);
        uint64_t end = ticks + 100;
        while (ticks < end && !dns_done) net_poll();
    }
    if (!dns_done || dns_fail) return false;
    *ip = dns_ans;
    return true;
}


/* --------------------------------------------------------------------- TCP */
#define RBS 32768
enum { T_CLOSED, T_SYN, T_EST, T_SYNRCVD };
typedef struct {
    int state; uint32_t rip; uint16_t lport, rport;
    uint32_t snd_nxt, snd_una, rcv_nxt;
    uint8_t *rb; uint32_t rh, rt; bool fin_rx, rst, held;
    int lis; uint64_t t0;                 /* server side: listener that spawned this connection, time of the SYN */
} tcp_t;
#define NCONN 8                      /* slot 0 = kernel API (wget, browser, TLS); slots 1..7 = Linux sockets (tcp_open / tcp_accept) */
#define NLIS 4
typedef struct { bool used; uint16_t port; int q[8]; int nq; } lis_t;     /* listening socket: accept queue of established connections */
static lis_t listeners[NLIS];
static tcp_t conn[NCONN];
static uint16_t tcp_next_port = 50000;

static uint32_t rb_used(const tcp_t *c) { return (c->rh - c->rt) % RBS; }

static void tcp_seg(tcp_t *c, uint8_t flags, const uint8_t *data, size_t len, bool mss) {
    uint8_t seg[1500];
    size_t hl = mss ? 24 : 20;
    if (hl + len > sizeof seg) return;
    wr16(seg, c->lport); wr16(seg + 2, c->rport);
    wr32(seg + 4, (flags & 2) ? c->snd_nxt - 0 : c->snd_nxt);
    wr32(seg + 8, (flags & 0x10) ? c->rcv_nxt : 0);
    seg[12] = (uint8_t)(hl / 4 << 4); seg[13] = flags;
    uint32_t freew = RBS - 1 - rb_used(c);
    wr16(seg + 14, (uint16_t)(freew > 65535 ? 65535 : freew));
    wr16(seg + 16, 0); wr16(seg + 18, 0);
    if (mss) { seg[20] = 2; seg[21] = 4; wr16(seg + 22, 1460); }
    if (len) memcpy(seg + hl, data, len);
    uint8_t ph[12 + 1500];
    wr32(ph, net.ip); wr32(ph + 4, c->rip); ph[8] = 0; ph[9] = 6; wr16(ph + 10, (uint16_t)(hl + len));
    memcpy(ph + 12, seg, hl + len);
    wr16(seg + 16, csum(ph, 12 + hl + len));
    ip_send(c->rip, 6, seg, hl + len);
}

static void tcp_rx1(tcp_t *c, uint32_t src, const uint8_t *d, size_t n) {
    if (n < 20 || c->state == T_CLOSED || src != c->rip) return;
    if (rd16(d) != c->rport || rd16(d + 2) != c->lport) return;
    size_t hl = (size_t)(d[12] >> 4) * 4;
    if (hl < 20 || hl > n) return;
    uint8_t fl = d[13];
    uint32_t seq = rd32(d + 4), ack = rd32(d + 8);
    const uint8_t *pl = d + hl; size_t pn = n - hl;
    if (c->state == T_SYNRCVD && (fl & 4)) { c->state = T_CLOSED; c->held = false; return; }
    if (fl & 4) { c->rst = true; c->state = T_CLOSED; return; }
    if (c->state == T_SYNRCVD) {                                  /* third step of the handshake */
        if (!((fl & 0x10) && ack == c->snd_nxt)) return;
        c->snd_una = ack; c->state = T_EST;
        lis_t *l = &listeners[c->lis];
        if (l->used && l->nq < 8) l->q[l->nq++] = (int)(c - conn);
        else { c->state = T_CLOSED; c->held = false; return; }
    }
    if (c->state == T_SYN) {
        if ((fl & 0x12) == 0x12 && ack == c->snd_nxt) {
            c->rcv_nxt = seq + 1; c->snd_una = ack; c->state = T_EST;
            tcp_seg(c, 0x10, NULL, 0, false);
        }
        return;
    }
    if ((fl & 0x10) && (int32_t)(ack - c->snd_una) > 0 && (int32_t)(ack - c->snd_nxt) <= 0) c->snd_una = ack;
    bool need_ack = false;
    if (pn) {
        if (seq == c->rcv_nxt) {
            size_t room = RBS - 1 - rb_used(c), take = pn < room ? pn : room;
            for (size_t i = 0; i < take; i++) { c->rb[c->rh] = pl[i]; c->rh = (c->rh + 1) % RBS; }
            c->rcv_nxt += (uint32_t)take;
            if (take < pn) pn = take;                          /* the rest will be retransmitted */
        }
        need_ack = true;
    }
    if ((fl & 1) && seq + (uint32_t)pn == c->rcv_nxt && !c->fin_rx) { c->rcv_nxt++; c->fin_rx = true; need_ack = true; }
    if (need_ack) tcp_seg(c, 0x10, NULL, 0, false);
}

static bool tcp_connect_c(tcp_t *c, uint32_t ip, uint16_t port, int timeout_ms) {
    if (!net.bound) return false;
    if (!c->rb) c->rb = kmalloc(RBS);
    if (!c->rb) return false;
    c->rip = ip; c->rport = port; c->lport = tcp_next_port++;
    c->rh = c->rt = 0; c->fin_rx = c->rst = false;
    c->snd_nxt = c->snd_una = (uint32_t)(ticks * 7919u + 12345u); c->rcv_nxt = 0;
    c->state = T_SYN;
    uint64_t end = ticks + (uint64_t)timeout_ms / 10;
    while (ticks < end && c->state == T_SYN) {
        c->snd_nxt = c->snd_una;
        tcp_seg(c, 0x02, NULL, 0, true);
        c->snd_nxt = c->snd_una + 1;                         /* SYN consumes one sequence number */
        uint64_t t = ticks + 100;
        while (ticks < t && ticks < end && c->state == T_SYN) net_poll();
    }
    if (c->state != T_EST) { c->state = T_CLOSED; return false; }
    return true;
}

static int tcp_send_c(tcp_t *c, const void *data, int len) {
    const uint8_t *p = data;
    int sent = 0;
    while (sent < len) {
        if (c->state != T_EST) return -1;
        int chunk = len - sent > 1400 ? 1400 : len - sent;
        uint32_t start = c->snd_nxt;
        c->snd_nxt += (uint32_t)chunk;
        bool acked = false;
        for (int tries = 0; tries < 8 && !acked; tries++) {
            uint32_t keep = c->snd_nxt; c->snd_nxt = start;
            tcp_seg(c, 0x18, p + sent, (size_t)chunk, false);
            c->snd_nxt = keep;
            uint64_t t = ticks + 50;
            while (ticks < t) { net_poll(); if ((int32_t)(c->snd_una - c->snd_nxt) >= 0 || c->state != T_EST) break; }
            acked = (int32_t)(c->snd_una - c->snd_nxt) >= 0;
        }
        if (!acked) return -1;
        sent += chunk;
    }
    return sent;
}

static int tcp_recv_c(tcp_t *c, void *buf, int max, int timeout_ms) {
    uint8_t *o = buf;
    uint64_t end = ticks + (uint64_t)timeout_ms / 10;
    for (;;) {
        net_poll();
        uint32_t avail = rb_used(c);
        if (avail) {
            int n = 0;
            while (n < max && c->rt != c->rh) { o[n++] = c->rb[c->rt]; c->rt = (c->rt + 1) % RBS; }
            if (rb_used(c) < RBS / 2 && n) tcp_seg(c, 0x10, NULL, 0, false);      /* window update */
            return n;
        }
        if (c->fin_rx) return 0;
        if (c->rst || c->state == T_CLOSED) return -2;
        if (ticks >= end) return -1;
    }
}

static void tcp_close_c(tcp_t *c) {
    if (c->state == T_EST) {
        uint32_t start = c->snd_nxt;
        tcp_seg(c, 0x11, NULL, 0, false);
        c->snd_nxt = start + 1;
        uint64_t t = ticks + 50;
        while (ticks < t && (int32_t)(c->snd_una - c->snd_nxt) < 0 && c->state == T_EST) net_poll();
    }
    c->state = T_CLOSED;
}

/* a SYN for a port somebody listens on: claim a free slot and answer SYN-ACK */
static void tcp_syn_in(uint32_t src, const uint8_t *d, size_t n) {
    if (n < 20 || (d[13] & 0x12) != 0x02) return;
    uint16_t sp = rd16(d), dp = rd16(d + 2);
    int li = -1;
    for (int i = 0; i < NLIS; i++) if (listeners[i].used && listeners[i].port == dp) li = i;
    if (li < 0) return;
    for (int i = 1; i < NCONN; i++) {
        tcp_t *c = &conn[i];
        if (c->state == T_SYNRCVD && ticks - c->t0 > 500) { c->state = T_CLOSED; c->held = false; }          /* stale half-open */
        if (c->state != T_CLOSED && c->rip == src && c->rport == sp && c->lport == dp) {
            if (c->state == T_SYNRCVD) { uint32_t keep = c->snd_nxt; c->snd_nxt = c->snd_una; tcp_seg(c, 0x12, NULL, 0, true); c->snd_nxt = keep; }   /* SYN retransmit */
            return;
        }
    }
    if (listeners[li].nq >= 8) return;
    tcp_t *c = NULL;
    for (int i = 1; i < NCONN; i++) if (conn[i].state == T_CLOSED && !conn[i].held) { c = &conn[i]; break; }
    if (!c) return;
    if (!c->rb) c->rb = kmalloc(RBS);
    if (!c->rb) return;
    c->held = true; c->rip = src; c->rport = sp; c->lport = dp; c->lis = li; c->t0 = ticks;
    c->rh = c->rt = 0; c->fin_rx = c->rst = false;
    c->rcv_nxt = rd32(d + 4) + 1;
    c->snd_una = c->snd_nxt = (uint32_t)(ticks * 7919u + 12345u);
    c->state = T_SYNRCVD;
    tcp_seg(c, 0x12, NULL, 0, true);
    c->snd_nxt = c->snd_una + 1;                                   /* our SYN uses one sequence number */
}

static void tcp_rx(uint32_t src, const uint8_t *d, size_t n) {
    tcp_syn_in(src, d, n);
    for (int i = 0; i < NCONN; i++) tcp_rx1(&conn[i], src, d, n);
}
static int rdy(const tcp_t *c) { return (rb_used(c) ? 1 : 0) | ((c->fin_rx || c->rst || c->state == T_CLOSED) ? 2 : 0); }   /* 1 = data, 2 = EOF/reset */
/* kernel API: one stream at a time (slot 0) */
bool tcp_connect(uint32_t ip, uint16_t port, int timeout_ms) { return tcp_connect_c(&conn[0], ip, port, timeout_ms); }
int  tcp_send(const void *data, int len) { return tcp_send_c(&conn[0], data, len); }
int  tcp_recv(void *buf, int max, int timeout_ms) { return tcp_recv_c(&conn[0], buf, max, timeout_ms); }
void tcp_close(void) { tcp_close_c(&conn[0]); }
bool tcp_busy(void) { return conn[0].state != T_CLOSED; }
/* handle API: several connections at once (Linux sockets) */
int  tcp_open(uint32_t ip, uint16_t port, int timeout_ms) {
    int h = -1;
    for (int i = 1; i < NCONN; i++) if (conn[i].state == T_CLOSED && !conn[i].held) { h = i; break; }
    if (h < 0) return -1;
    conn[h].held = true;
    if (!tcp_connect_c(&conn[h], ip, port, timeout_ms)) { conn[h].held = false; return -1; }
    return h;
}
int  tcp_hsend(int h, const void *d, int n) { return h > 0 && h < NCONN ? tcp_send_c(&conn[h], d, n) : -1; }
int  tcp_hrecv(int h, void *b, int max, int ms) { return h > 0 && h < NCONN ? tcp_recv_c(&conn[h], b, max, ms) : -1; }
void tcp_hclose(int h) { if (h > 0 && h < NCONN) { tcp_close_c(&conn[h]); conn[h].held = false; } }
int  tcp_hready(int h) { return h > 0 && h < NCONN ? rdy(&conn[h]) : 2; }
int  tcp_havail(int h) { return h > 0 && h < NCONN ? (int)rb_used(&conn[h]) : 0; }
uint16_t tcp_hport(int h) { return h > 0 && h < NCONN ? conn[h].lport : 0; }
/* server sockets */
int  tcp_listen(uint16_t port) {
    for (int i = 0; i < NLIS; i++) if (listeners[i].used && listeners[i].port == port) return -1;
    for (int i = 0; i < NLIS; i++) if (!listeners[i].used) { listeners[i].used = true; listeners[i].port = port; listeners[i].nq = 0; return i; }
    return -1;
}
int  tcp_accept(int lh, uint32_t *ip, uint16_t *port, int timeout_ms) {          /* connection handle, or -1 when nothing arrived in time */
    if (lh < 0 || lh >= NLIS || !listeners[lh].used) return -1;
    uint64_t end = ticks + (uint64_t)timeout_ms / 10;
    for (;;) {
        net_poll();
        lis_t *l = &listeners[lh];
        if (l->nq > 0) {
            int h = l->q[0];
            for (int i = 1; i < l->nq; i++) l->q[i - 1] = l->q[i];
            l->nq--;
            if (ip) *ip = conn[h].rip;
            if (port) *port = conn[h].rport;
            return h;
        }
        if (ticks >= end) return -1;
    }
}
int  tcp_lready(int lh) { return lh >= 0 && lh < NLIS && listeners[lh].used && listeners[lh].nq > 0; }
void tcp_lclose(int lh) {
    if (lh < 0 || lh >= NLIS || !listeners[lh].used) return;
    for (int i = 0; i < listeners[lh].nq; i++) { int h = listeners[lh].q[i]; tcp_close_c(&conn[h]); conn[h].held = false; }
    listeners[lh].nq = 0; listeners[lh].used = false;
}
/* legacy names used by tls/wget code paths */
int  tcp_ready(void) { return rdy(&conn[0]); }
int  tcp_avail(void) { return (int)rb_used(&conn[0]); }
uint16_t tcp_local_port(void) { return conn[0].lport; }

char http_location[160];

static bool hdr_has(const char *h, int hn, const char *name, char *val, int vmax) {      /* case-insensitive header lookup */
    int nl = (int)kstrlen(name);
    for (int i = 0; i + nl < hn; i++) {
        if (i && h[i - 1] != '\n') continue;
        int k = 0;
        while (k < nl && ((h[i + k] | 32) == (name[k] | 32))) k++;
        if (k < nl) continue;
        int j = i + nl;
        while (j < hn && (h[j] == ' ' || h[j] == ':')) j++;
        int v = 0;
        while (j < hn && h[j] != '\r' && h[j] != '\n' && v < vmax - 1) val[v++] = h[j++];
        val[v] = 0;
        return true;
    }
    return false;
}

int http_get(const char *host, uint16_t port, const char *path, char *body, int max, int *status) {
    return http_get_ex(host, port, path, body, max, status, false);
}

/* HTTP keep-alive: the connection of the last request stays open (slot 0) and is reused when the next request goes to the same
 * host:port:scheme within 10 s. A reply is only trusted to leave the connection open when its end is known (Content-Length or
 * chunked) and the server did not say "Connection: close". */
static struct { bool open; bool tls; uint16_t port; char host[48]; uint64_t last; } ka;
static void ka_drop(void) {
    if (!ka.open) return;
    if (ka.tls) tls_close();
    tcp_close();
    ka.open = false;
}
int http_keepalive_reused;                                       /* statistics for tests / the Terminal */

static int find_hdr_end(const char *b, int n) {
    for (int i = 0; i + 3 < n; i++) if (b[i] == '\r' && b[i + 1] == '\n' && b[i + 2] == '\r' && b[i + 3] == '\n') return i + 4;
    return -1;
}

/* Send the request and read one response into body. Returns bytes read (>=0, raw incl. headers) or -3 on a send failure.
 * *reusable tells whether the connection can serve another request. */
static int http_exchange(bool tls, const char *req, const char *pl, int plen, char *body, int max, bool *reusable) {
    *reusable = false;
    if ((tls ? tls_send(req, (int)kstrlen(req)) : tcp_send(req, (int)kstrlen(req))) < 0) return -3;
    if (plen > 0 && (tls ? tls_send(pl, plen) : tcp_send(pl, plen)) < 0) return -3;
    int n = 0, off = -1;
    long clen = -1; bool chunked = false, closing = false;
    for (;;) {
        int r = tls ? tls_recv(body + n, max - 1 - n, 5000) : tcp_recv(body + n, max - 1 - n, 5000);
        if (r <= 0) break;
        n += r;
        if (n >= max - 1) break;
        if (off < 0 && n >= 12) {
            body[n] = 0;
            off = find_hdr_end(body, n);
            if (off >= 0) {
                char val[40];
                int st = (body[9] - '0') * 100 + (body[10] - '0') * 10 + (body[11] - '0');
                if (hdr_has(body, off, "content-length", val, sizeof val)) { clen = 0; for (int i = 0; val[i] >= '0' && val[i] <= '9'; i++) clen = clen * 10 + (val[i] - '0'); }
                chunked = hdr_has(body, off, "transfer-encoding", val, sizeof val) && val[0] && (val[0] | 32) == 'c';
                closing = hdr_has(body, off, "connection", val, sizeof val) && (val[0] | 32) == 'c';
                if (body[7] == '0' && !hdr_has(body, off, "connection", val, sizeof val)) closing = true;          /* HTTP/1.0 without keep-alive */
                if (st == 204 || st == 304 || (st >= 100 && st < 200)) clen = 0;
            }
        }
        if (off >= 0) {                                              /* is the message complete? */
            if (chunked) { if (n - off >= 5 && !kstrncmp(body + n - 5, "0\r\n\r\n", 5)) { *reusable = !closing; break; } }
            else if (clen >= 0 && n - off >= clen) { *reusable = !closing; break; }
        }
    }
    return n;
}

/* One request/response. GET reuses the keep-alive connection; POST (payload != NULL) always opens a fresh one, so a retry can never send the
 * same POST twice. extra = extra header lines, each ending in \r\n (e.g. Authorization). */
static int http_req(const char *host, uint16_t port, const char *path, const char *extra, const char *payload, int plen, char *body, int max, int *status, bool tls) {
    uint32_t ip;
    *status = 0; http_location[0] = 0;
    char req[700];
    if (payload)
        ksnprintf(req, sizeof req, "POST %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: FridayOS/0.5\r\nAccept: application/json\r\nContent-Type: application/json\r\nContent-Length: %d\r\n%sConnection: close\r\n\r\n", path, host, plen, extra ? extra : "");
    else
        ksnprintf(req, sizeof req, "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: FridayOS/0.5\r\nAccept: text/html,*/*\r\nConnection: keep-alive\r\n\r\n", path, host);
    bool reuse = !payload && ka.open && ka.tls == tls && ka.port == port && !kstrcmp(ka.host, host) && ticks - ka.last < 1000 && tcp_busy();
    if (payload) ka_drop();
    if (!reuse) ka_drop();
    int n = -3; bool keep = false;
    if (reuse) {                                                     /* a stale connection (server timed out) shows up as an empty or failed exchange */
        n = http_exchange(tls, req, payload, plen, body, max, &keep);
        if (n <= 0) { ka_drop(); n = -3; reuse = false; } else http_keepalive_reused++;
    }
    if (!reuse) {
        if (!net_resolve(host, &ip)) return -1;
        if (!tcp_connect(ip, port, 4000)) return -2;
        if (tls && !tls_connect(host, 8000)) { tcp_close(); return -5; }
        ka.open = true; ka.tls = tls; ka.port = port; ka.last = ticks; kstrcpy_n(ka.host, host, sizeof ka.host);
        n = http_exchange(tls, req, payload, plen, body, max, &keep);
        if (n == -3) { ka_drop(); return -3; }
    }
    if (keep) ka.last = ticks; else ka_drop();
    body[n] = 0;
    if (n < 12 || body[0] != 'H') { ka_drop(); return -4; }
    *status = (body[9] - '0') * 100 + (body[10] - '0') * 10 + (body[11] - '0');
    int off = -1;
    for (int i = 0; i + 3 < n; i++) if (body[i] == '\r' && body[i + 1] == '\n' && body[i + 2] == '\r' && body[i + 3] == '\n') { off = i + 4; break; }
    if (off < 0) return -4;
    char val[40];
    hdr_has(body, off, "location", http_location, sizeof http_location);
    bool chunked = hdr_has(body, off, "transfer-encoding", val, sizeof val) && val[0] && (val[0] | 32) == 'c';
    memmove(body, body + off, (size_t)(n - off));
    n -= off;
    if (chunked) {                                              /* de-chunk in place */
        int rp = 0, wp = 0;
        while (rp < n) {
            int sz = 0, digits = 0;
            while (rp < n && body[rp] != '\r') {
                char c = body[rp++]; int v = c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1;
                if (v < 0) { while (rp < n && body[rp] != '\r') rp++; break; }
                sz = sz * 16 + v; digits++;
            }
            rp += 2;
            if (!digits || sz == 0) break;
            if (rp + sz > n) sz = n - rp;
            memmove(body + wp, body + rp, (size_t)sz);
            wp += sz; rp += sz + 2;
        }
        n = wp;
    }
    body[n] = 0;
    return n;
}

int http_get_ex(const char *host, uint16_t port, const char *path, char *body, int max, int *status, bool tls) {
    return http_req(host, port, path, 0, 0, 0, body, max, status, tls);
}
int http_post_json(const char *host, uint16_t port, const char *path, const char *extra, const char *json, char *body, int max, int *status, bool tls) {
    return http_req(host, port, path, extra, json, (int)kstrlen(json), body, max, status, tls);
}

/* ---------------------------------------------------------------- rx path */
static void ip_rx(const uint8_t *d, size_t n) {
    if (n < 20 || (d[0] >> 4) != 4) return;
    size_t ihl = (size_t)(d[0] & 15) * 4, tl = rd16(d + 2);
    if (ihl < 20 || tl > n || tl < ihl) return;
    uint32_t src = rd32(d + 12), dst = rd32(d + 16);
    if (dst != net.ip && dst != 0xFFFFFFFF && !(net.bound && dst == (net.ip | ~net.mask)) && net.ip) return;
    if (rd16(d + 6) & 0x3FFF) return;                            /* fragments are not supported */
    const uint8_t *pl = d + ihl; size_t pn = tl - ihl;
    if (d[9] == 1) icmp_rx(src, pl, pn);
    else if (d[9] == 6) tcp_rx(src, pl, pn);
    else if (d[9] == 17 && pn >= 8) {
        uint16_t dp = rd16(pl + 2);
        if (dp == 68) dhcp_rx(pl + 8, pn - 8);
        else if (dp == dns_port) dns_rx(pl + 8, pn - 8);
        else udp_sock_rx(dp, src, rd16(pl), pl + 8, pn - 8);
    }
}

static void handle(const uint8_t *f, size_t n) {
    if (n < 14) return;
    uint16_t type = rd16(f + 12);
    if (type == 0x0806 && n >= 42) {
        const uint8_t *a = f + 14;
        uint32_t sip = rd32(a + 14), tip = rd32(a + 24);
        if (rd16(a + 6) == 1 && net.ip && tip == net.ip) { arp_put(sip, a + 8); arp_send(2, a + 8, sip); }
        else if (rd16(a + 6) == 2) arp_put(sip, a + 8);
    } else if (type == 0x0800) ip_rx(f + 14, n - 14);
}

static volatile bool in_poll;
volatile bool net_exclusive;                 /* a worker thread owns the stack: the main loop must not poll */
void net_poll_bg(void) { if (!net_exclusive) net_poll(); }
void net_poll(void) {
    if (!net.present) return;
    if (__atomic_exchange_n(&in_poll, true, __ATOMIC_ACQUIRE)) return;
    for (int i = 0; i < NRX; i++) {
        rxd_t *d = &rxd[rx_cur];
        if (!(d->status & 1)) break;
        if (d->len) handle(rxbuf + (size_t)rx_cur * BUFSZ, d->len);
        d->status = 0;
        wr(R_RDT, (uint32_t)rx_cur);
        rx_cur = (rx_cur + 1) % NRX;
    }
    net.link = rd(R_STATUS) & 2;
    if (net.link && dh_state != D_BOUND && ticks >= dh_next) {
        dh_state = (dh_state == D_REQUESTING) ? D_SELECTING : D_SELECTING;
        dhcp_send(1);
        dh_next = ticks + 300;
    }
    in_poll = false;
}

/* -------------------------------------------------------------------- init */
bool net_init(void) {
    uint8_t b, d, f;
    if (!pci_find_class(0x02, 0x00, 0x00, &b, &d, &f)) { serial_puts("net: no ethernet controller\n"); return false; }
    uint32_t id = pci_read32(b, d, f, 0);
    if ((id & 0xFFFF) != 0x8086 || ((id >> 16) & 0xFFF0) != 0x1000) { serial_puts("net: unsupported NIC (need Intel e1000)\n"); return false; }
    pci_write32(b, d, f, 0x04, (pci_read32(b, d, f, 0x04) & 0xFFFF) | 0x06);
    uint64_t bar = pci_read32(b, d, f, 0x10) & ~0xFu;
    mmio = vmm_map_mmio(bar, 0x20000);
    if (!mmio) return false;

    wr(R_CTRL, rd(R_CTRL) | (1u << 26));                          /* reset */
    for (int i = 0; i < 20000; i++) io_wait();
    wr(R_IMC, 0xFFFFFFFF);
    wr(R_CTRL, (rd(R_CTRL) | (1u << 6) | (1u << 5)) & ~(1u << 3 | 1u << 31 | 1u << 7));   /* SLU, ASDE */

    uint32_t ral = rd(R_RAL), rah = rd(R_RAH);
    net.mac[0] = (uint8_t)ral; net.mac[1] = (uint8_t)(ral >> 8); net.mac[2] = (uint8_t)(ral >> 16); net.mac[3] = (uint8_t)(ral >> 24);
    net.mac[4] = (uint8_t)rah; net.mac[5] = (uint8_t)(rah >> 8);
    wr(R_RAH, rah | (1u << 31));
    for (int i = 0; i < 128; i++) wr(R_MTA + (uint32_t)i * 4, 0);

    rxd = pmm_alloc_contig(1); txd = pmm_alloc_contig(1);
    rxbuf = pmm_alloc_contig(NRX * BUFSZ / 4096); txbuf = pmm_alloc_contig(NTX * BUFSZ / 4096);
    if (!rxd || !txd || !rxbuf || !txbuf) return false;
    memset(rxd, 0, 4096); memset(txd, 0, 4096);
    for (int i = 0; i < NRX; i++) rxd[i].addr = phys(rxbuf + (size_t)i * BUFSZ);
    wr(R_RDBAL, (uint32_t)phys(rxd)); wr(R_RDBAH, (uint32_t)(phys(rxd) >> 32));
    wr(R_RDLEN, NRX * 16); wr(R_RDH, 0); wr(R_RDT, NRX - 1);
    wr(R_RCTL, (1u << 1) | (1u << 15) | (1u << 26));              /* EN, accept broadcast, strip CRC, 2 KB buffers */
    wr(R_TDBAL, (uint32_t)phys(txd)); wr(R_TDBAH, (uint32_t)(phys(txd) >> 32));
    wr(R_TDLEN, NTX * 16); wr(R_TDH, 0); wr(R_TDT, 0);
    wr(R_TIPG, 0x0060200A);
    wr(R_TCTL, (1u << 1) | (1u << 3) | (0x10u << 4) | (0x40u << 12));
    net.present = true;
    char m[96];
    ksnprintf(m, sizeof m, "net: e1000 mac %02x:%02x:%02x:%02x:%02x:%02x\n", net.mac[0], net.mac[1], net.mac[2], net.mac[3], net.mac[4], net.mac[5]);
    serial_puts(m);
    return true;
}
