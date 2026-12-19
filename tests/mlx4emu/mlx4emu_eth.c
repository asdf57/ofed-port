/*
 * mlx4emu: Ethernet datapath (send and receive queues, flow steering, RSS,
 * offloads).
 */
#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "hw/pci/pci_device.h"
#include "net/net.h"
#include "mlx4emu.h"

#define MAX_PKT             (128 * 1024)
#define CQ_UPDATE           (3u << 2)
#define WQE_IP_CSUM         (1u << 4)
#define WQE_L4_CSUM         (1u << 5)
#define WQE_IIP             (1u << 28)
#define WQE_ILP             (1u << 27)
#define MLX4_EN_MEMTYPE_PAD 0x100

/* ---- memory keys ---- */
bool mlx4_lkey_rw(Mlx4State *s, uint32_t lkey, uint64_t addr, void *buf,
                  uint32_t len, bool write)
{
    Mlx4Mpt *m = mlx4_find_mpt(s, lkey);
    uint32_t flags;
    uint64_t start;
    int pg_shift;

    if (!m) {
        MLX4_WARN("access with unknown lkey 0x%x", lkey);
        return false;
    }
    flags = be32_to_cpu(m->e.flags);
    if (flags & (1u << 9)) { /* physical: no translation */
        if (write) {
            mlx4_dma_write(s, addr, buf, len);
        } else {
            mlx4_dma_read(s, addr, buf, len);
        }
        return true;
    }
    start = be64_to_cpu(m->e.start);
    pg_shift = be32_to_cpu(m->e.entity_size) & 0x3f;
    if (addr < start || addr + len > start + be64_to_cpu(m->e.length)) {
        MLX4_WARN("lkey 0x%x access 0x%" PRIx64 "+%u outside region", lkey,
                  addr, len);
        return false;
    }
    if (!mlx4_mtt_rw(s, be64_to_cpu(m->e.mtt_addr) & ~7ull, pg_shift,
                     addr - (start & ~((1ull << pg_shift) - 1)), buf, len,
                     write)) {
        MLX4_WARN("lkey 0x%x: access 0x%" PRIx64 "+%u failed", lkey, addr,
                  len);
        return false;
    }
    return true;
}

/* ---- checksums ---- */
static uint32_t csum_add(uint32_t sum, const uint8_t *p, size_t len)
{
    size_t i;

    for (i = 0; i + 1 < len; i += 2) {
        sum += (p[i] << 8) | p[i + 1];
    }
    if (len & 1) {
        sum += p[len - 1] << 8;
    }
    return sum;
}

static uint16_t csum_fold(uint32_t sum)
{
    while (sum >> 16) {
        sum = (sum & 0xffff) + (sum >> 16);
    }
    return ~sum & 0xffff;
}

typedef struct PktInfo {
    int l2len; /* offset of L3 */
    uint16_t ethertype;
    bool vlan;
    uint16_t tci;
    int ipver; /* 4, 6 or 0 */
    int l3len;
    int l4off; /* offset of L4, -1 if none */
    uint8_t proto;
    bool frag;
    uint32_t sip[4], dip[4];
    uint16_t sport, dport;
} PktInfo;

static void parse_pkt(const uint8_t *p, size_t len, int off, PktInfo *pi)
{
    memset(pi, 0, sizeof(*pi));
    pi->l4off = -1;
    if (len < (size_t)off + 14) {
        return;
    }
    pi->ethertype = lduw_be_p(p + off + 12);
    pi->l2len = off + 14;
    if ((pi->ethertype == 0x8100 || pi->ethertype == 0x88a8) &&
        len >= (size_t)off + 18) {
        pi->vlan = true;
        pi->tci = lduw_be_p(p + off + 14);
        pi->ethertype = lduw_be_p(p + off + 16);
        pi->l2len = off + 18;
    }
    if (pi->ethertype == 0x0800 && len >= (size_t)pi->l2len + 20) {
        const uint8_t *ip = p + pi->l2len;
        int ihl = (ip[0] & 0xf) * 4;
        if ((ip[0] >> 4) != 4 || ihl < 20 || len < (size_t)pi->l2len + ihl) {
            return;
        }
        pi->ipver = 4;
        pi->l3len = ihl;
        pi->proto = ip[9];
        pi->frag = (lduw_be_p(ip + 6) & 0x3fff) != 0;
        pi->sip[0] = ldl_be_p(ip + 12);
        pi->dip[0] = ldl_be_p(ip + 16);
        if (!pi->frag || !(lduw_be_p(ip + 6) & 0x1fff)) {
            pi->l4off = pi->l2len + ihl;
        }
    } else if (pi->ethertype == 0x86dd && len >= (size_t)pi->l2len + 40) {
        const uint8_t *ip = p + pi->l2len;
        int i;
        pi->ipver = 6;
        pi->l3len = 40;
        pi->proto = ip[6];
        for (i = 0; i < 4; i++) {
            pi->sip[i] = ldl_be_p(ip + 8 + i * 4);
            pi->dip[i] = ldl_be_p(ip + 24 + i * 4);
        }
        pi->l4off = pi->l2len + 40;
        if (pi->proto == 44) {
            pi->frag = true;
            pi->l4off = -1;
        }
    }
    if (pi->l4off >= 0 && (pi->proto == 6 || pi->proto == 17) &&
        len >= (size_t)pi->l4off + 4) {
        pi->sport = lduw_be_p(p + pi->l4off);
        pi->dport = lduw_be_p(p + pi->l4off + 2);
    } else if (pi->proto != 6 && pi->proto != 17) {
        /* other protocols: no L4 handling */
    } else {
        pi->l4off = -1;
    }
}

static uint32_t pseudo_sum(const uint8_t *p, const PktInfo *pi, uint32_t l4len)
{
    const uint8_t *ip = p + pi->l2len;
    uint32_t sum = 0;

    if (pi->ipver == 4) {
        sum = csum_add(sum, ip + 12, 8);
    } else {
        sum = csum_add(sum, ip + 8, 32);
    }
    sum += pi->proto;
    sum += l4len & 0xffff;
    sum += l4len >> 16;
    return sum;
}

static uint32_t l4_len(const uint8_t *p, size_t len, const PktInfo *pi)
{
    const uint8_t *ip = p + pi->l2len;
    uint32_t tot;

    if (pi->ipver == 4) {
        tot = lduw_be_p(ip + 2);
        return tot > (uint32_t)pi->l3len ? MIN(tot - pi->l3len, len - pi->l4off)
                                         : 0;
    }
    tot = lduw_be_p(ip + 4);
    return MIN(tot, len - pi->l4off);
}

static void fill_ip_csum(uint8_t *p, const PktInfo *pi)
{
    uint8_t *ip = p + pi->l2len;

    if (pi->ipver != 4) {
        return;
    }
    stw_be_p(ip + 10, 0);
    stw_be_p(ip + 10, csum_fold(csum_add(0, ip, pi->l3len)));
}

static void fill_l4_csum(uint8_t *p, size_t len, const PktInfo *pi)
{
    uint32_t l4l;
    int coff;
    uint16_t c;

    if (pi->l4off < 0 || (pi->proto != 6 && pi->proto != 17)) {
        return;
    }
    l4l = l4_len(p, len, pi);
    coff = pi->proto == 6 ? 16 : 6;
    if (l4l < (uint32_t)coff + 2) {
        return;
    }
    stw_be_p(p + pi->l4off + coff, 0);
    c = csum_fold(csum_add(pseudo_sum(p, pi, l4l), p + pi->l4off, l4l));
    if (pi->proto == 17 && c == 0) {
        c = 0xffff;
    }
    stw_be_p(p + pi->l4off + coff, c);
}

/* offset of the inner Ethernet header of a VXLAN packet, or -1 */
static int vxlan_inner(Mlx4State *s, const uint8_t *p, size_t len,
                       const PktInfo *pi)
{
    uint16_t vp = s->vxlan_port ? s->vxlan_port : 4789;

    if (pi->l4off < 0 || pi->proto != 17 || pi->dport != vp) {
        return -1;
    }
    if (len < (size_t)pi->l4off + 8 + 8 + 14) {
        return -1;
    }
    return pi->l4off + 16;
}

/* true if the IPv4 header and TCP/UDP checksums of the packet are correct */
static bool pkt_csums_valid(const uint8_t *p, size_t len, const PktInfo *pi)
{
    uint32_t l4l;

    if (pi->ipver == 4 &&
        csum_fold(csum_add(0, p + pi->l2len, pi->l3len)) != 0) {
        return false;
    }
    if (pi->frag || pi->l4off < 0 || (pi->proto != 6 && pi->proto != 17)) {
        return true;
    }
    if (pi->proto == 17 && pi->ipver == 4 &&
        lduw_be_p(p + pi->l4off + 6) == 0) {
        return true;
    }
    l4l = l4_len(p, len, pi);
    return l4l >= 8 && csum_fold(csum_add(pseudo_sum(p, pi, l4l),
                                          p + pi->l4off, l4l)) == 0;
}

/*
 * The WQE asks for inner checksums (IIP/ILP), but the packet is not VXLAN on
 * the UDP port programmed with CONFIG_DEV. The ConnectX-3 finds the inner
 * headers only through that port, so it sends such a packet as it is: the
 * inner checksum bits have no effect. Both drivers set IIP/ILP for every
 * skb->encapsulation packet (en_tx.c), also when ndo_features_check removed
 * the checksum offload and the stack already computed the checksums in
 * software. That is harmless if the checksums are already correct; report
 * it if they are not, because then real hardware sends a bad packet.
 */
static void tx_inner_csum_untunneled(Mlx4State *s, const uint8_t *f,
                                     size_t len, const PktInfo *pi,
                                     uint32_t op_own)
{
    PktInfo ii;
    bool outer_ok = pkt_csums_valid(f, len, pi);
    bool inner_ok = true;

    if (pi->l4off >= 0 && pi->proto == 17 &&
        len >= (size_t)pi->l4off + 8 + 8 + 14) {
        parse_pkt(f, len, pi->l4off + 16, &ii);
        inner_ok = pkt_csums_valid(f, len, &ii);
    }
    if (pi->dport != s->last_untunneled_dport ||
        s->vxlan_port != s->last_untunneled_vxlan_port) {
        s->last_untunneled_dport = pi->dport;
        s->last_untunneled_vxlan_port = s->vxlan_port;
        MLX4_WARN("note: TX inner checksum bits on a packet that is not "
                  "VXLAN on the programmed port (proto %u dport %u "
                  "vxlan_port %u); sent unchanged, as the hardware does",
                  pi->proto, pi->dport, s->vxlan_port);
    }
    MLX4_TRACE(s,
               "TX inner checksum bits 0x%x on a packet that is not VXLAN "
               "on the programmed port: proto %u dport %u vxlan_port %u "
               "outer csum %s inner csum %s; sent unchanged",
               op_own & (WQE_IIP | WQE_ILP), pi->proto, pi->dport,
               s->vxlan_port, outer_ok ? "ok" : "bad",
               inner_ok ? "ok" : "bad");
    if (!outer_ok || !inner_ok) {
        MLX4_WARN("driver: inner checksum bits on a non-VXLAN packet whose "
                  "checksums are not complete (proto %u dport %u "
                  "vxlan_port %u outer %s inner %s); hardware sends it so",
                  pi->proto, pi->dport, s->vxlan_port,
                  outer_ok ? "ok" : "bad", inner_ok ? "ok" : "bad");
    }
}

/* ---- TX ---- */

/* the interface counter of a QP (pri_path.counter_index), or NULL */
static Mlx4Counter *qp_counter(Mlx4State *s, Mlx4Qp *qp)
{
    unsigned int ci = qp->ctx.pri_path.counter_index;

    return ci < MLX4EMU_MAX_COUNTERS ? &s->counters[ci] : NULL;
}

/* count a frame in the unicast, multicast or broadcast counters */
static void counter_add(Mlx4CounterDir *d, const uint8_t *f, size_t len)
{
    if (!(f[0] & 1)) {
        d->uc_frames++;
        d->uc_octets += len;
    } else if (!memcmp(f, "\xff\xff\xff\xff\xff\xff", 6)) {
        d->bc_frames++;
        d->bc_octets += len;
    } else {
        d->mc_frames++;
        d->mc_octets += len;
    }
}

static void port_count_tx(Mlx4State *s, Mlx4Port *p, Mlx4Qp *qp,
                          const uint8_t *f, size_t len)
{
    Mlx4Counter *c = qp_counter(s, qp);

    p->st.tx_frames++;
    p->st.tx_bytes += len;
    if (f[0] & 1) {
        if (!memcmp(f, "\xff\xff\xff\xff\xff\xff", 6)) {
            p->st.tx_bcast++;
        } else {
            p->st.tx_mcast++;
        }
    }
    if (c) {
        counter_add(&c->tx, f, len);
    }
}

int mlx4_qp_tx_port(Mlx4State *s, Mlx4Qp *qp)
{
    if (be32_to_cpu(qp->ctx.params2) &
        (1u << 3)) { /* FPP: force physical port */
        return qp->port;
    }
    return s->v2p[qp->port - 1];
}

static void tx_emit(Mlx4State *s, Mlx4Qp *qp, uint8_t *f, size_t len,
                    uint32_t flags, uint32_t op_own, uint8_t ins_vlan,
                    uint16_t vlan_tag)
{
    static uint8_t out[MAX_PKT + 64];
    int port = mlx4_qp_tx_port(s, qp);
    Mlx4Port *p = &s->port[port - 1];
    PktInfo pi;
    size_t olen = len;

    parse_pkt(f, len, 0, &pi);
    if (flags & WQE_IP_CSUM) {
        fill_ip_csum(f, &pi);
    }
    if (op_own & (WQE_IIP | WQE_ILP)) {
        int in = vxlan_inner(s, f, len, &pi);
        if (in >= 0) {
            PktInfo ii;
            parse_pkt(f, len, in, &ii);
            if (op_own & WQE_IIP) {
                fill_ip_csum(f, &ii);
            }
            if (op_own & WQE_ILP) {
                fill_l4_csum(f, len, &ii);
            }
        } else {
            tx_inner_csum_untunneled(s, f, len, &pi, op_own);
        }
    } else if (flags & WQE_L4_CSUM) {
        fill_l4_csum(f, len, &pi);
    }
    if (ins_vlan & ((1 << 6) | (1 << 7))) {
        memcpy(out, f, 12);
        stw_be_p(out + 12, (ins_vlan & (1 << 7)) ? 0x88a8 : 0x8100);
        stw_be_p(out + 14, vlan_tag);
        memcpy(out + 16, f + 12, len - 12);
        f = out;
        olen = len + 4;
    }
    if (olen < 60) {
        if (f != out) {
            memcpy(out, f, olen);
            f = out;
        }
        memset(out + olen, 0, 60 - olen);
        olen = 60;
    }
    if (!mlx4_port_link_up(s, port)) {
        Mlx4Counter *c = qp_counter(s, qp);

        p->st.tx_dropped++;
        if (c) {
            c->tx_dropped_frames++;
            c->tx_dropped_octets += olen;
        }
        return;
    }
    MLX4_TRACE_PKT(
        s,
        "TX port %d QP 0x%x len %zu dst %02x:%02x:%02x:%02x:%02x:%02x src "
        "%02x:%02x:%02x:%02x:%02x:%02x type 0x%04x",
        port, qp->qpn, olen, f[0], f[1], f[2], f[3], f[4], f[5], f[6], f[7],
        f[8], f[9], f[10], f[11], lduw_be_p(f + 12));
    port_count_tx(s, p, qp, f, olen);
    qemu_send_packet(qemu_get_queue(p->nic), f, olen);
}

/*
 * Fix the outer headers of one VXLAN LSO segment: IPv4 total length, ID and
 * header checksum, UDP length, and the UDP checksum if the packet has one.
 */
static void lso_fix_outer(uint8_t *seg, size_t slen, const PktInfo *o,
                          uint16_t ipid)
{
    uint8_t *ip = seg + o->l2len;

    if (o->ipver == 4) {
        stw_be_p(ip + 2, slen - o->l2len);
        stw_be_p(ip + 4, ipid);
        fill_ip_csum(seg, o);
    } else {
        stw_be_p(ip + 4, slen - o->l2len - 40);
    }
    stw_be_p(seg + o->l4off + 4, slen - o->l4off);
    if (lduw_be_p(seg + o->l4off + 6)) {
        fill_l4_csum(seg, slen, o);
    }
}

/*
 * Software TSO. The headers (hdr bytes) end at the TCP header; for a VXLAN
 * packet (IIP/ILP set and the programmed VXLAN port) the TCP header is the
 * inner one, and the hardware also updates the outer headers per segment.
 */
static void tx_lso(Mlx4State *s, Mlx4Qp *qp, uint8_t *pkt, size_t len,
                   uint32_t hdr, uint32_t mss, uint32_t flags, uint32_t op_own,
                   uint8_t ins_vlan, uint16_t vlan_tag)
{
    static uint8_t seg[MAX_PKT];
    PktInfo outer, inner;
    const PktInfo *t = &outer;
    bool tunnel = false;
    size_t off = hdr;
    uint32_t seq;
    uint16_t ipid, oipid = 0;
    uint8_t tflags;
    bool first = true;

    parse_pkt(pkt, len, 0, &outer);
    if (op_own & (WQE_IIP | WQE_ILP)) {
        int in = vxlan_inner(s, pkt, len, &outer);

        if (in < 0) {
            MLX4_UNIMPL("LSO with inner checksum bits on a packet that is not "
                        "VXLAN (proto %u dport %u vxlan_port %u)",
                        outer.proto, outer.dport, s->vxlan_port);
            return;
        }
        parse_pkt(pkt, len, in, &inner);
        t = &inner;
        tunnel = true;
        oipid = outer.ipver == 4 ? lduw_be_p(pkt + outer.l2len + 4) : 0;
    }
    if (t->l4off < 0 || t->proto != 6 || hdr > len || !mss) {
        MLX4_UNIMPL("LSO on non-TCP packet (proto %u l4off %d hdr %u mss %u "
                    "tunnel %d)",
                    t->proto, t->l4off, hdr, mss, tunnel);
        return;
    }
    seq = ldl_be_p(pkt + t->l4off + 4);
    tflags = pkt[t->l4off + 13];
    ipid = t->ipver == 4 ? lduw_be_p(pkt + t->l2len + 4) : 0;
    while (off < len) {
        size_t n = MIN((size_t)mss, len - off);
        bool last = off + n >= len;
        uint8_t *ip = seg + t->l2len;

        memcpy(seg, pkt, hdr);
        memcpy(seg + hdr, pkt + off, n);
        if (t->ipver == 4) {
            stw_be_p(ip + 2, hdr - t->l2len + n);
            stw_be_p(ip + 4, ipid++);
        } else {
            stw_be_p(ip + 4, hdr - t->l2len - 40 + n);
        }
        stl_be_p(seg + t->l4off + 4, seq);
        seg[t->l4off + 13] = tflags & ~(last ? 0 : 0x09) & ~(first ? 0 : 0x80);
        seq += n;
        if (tunnel) {
            fill_ip_csum(seg, t);
            fill_l4_csum(seg, hdr + n, t);
            lso_fix_outer(seg, hdr + n, &outer, oipid++);
            tx_emit(s, qp, seg, hdr + n, 0, 0, ins_vlan, vlan_tag);
        } else {
            tx_emit(s, qp, seg, hdr + n, flags | WQE_IP_CSUM | WQE_L4_CSUM, 0,
                    ins_vlan, vlan_tag);
        }
        if (qp_counter(s, qp)) {
            qp_counter(s, qp)->tx_tso_octets += hdr + n;
        }
        off += n;
        first = false;
    }
}

static bool sq_read(Mlx4State *s, Mlx4Qp *qp, uint32_t idx, uint32_t pos,
                    void *buf, uint32_t len)
{
    uint32_t ring = qp->sq_size * qp->sq_stride;
    uint32_t off = (idx * qp->sq_stride + pos) % ring;
    uint8_t *b = buf;

    while (len) {
        uint32_t n = MIN(len, ring - off);
        if (!mlx4_mtt_rw(s, qp->mtt, qp->pg_shift, qp->sq_off + off, b, n,
                         false)) {
            MLX4_WARN("QP 0x%x (state %u): send WQE %u not readable",
                      qp->qpn, qp->state, idx);
            return false;
        }
        b += n;
        len -= n;
        off = 0;
    }
    return true;
}

static void rq_deliver(Mlx4State *s, Mlx4Qp *qp, int port, const uint8_t *in,
                       size_t len, const PktInfo *pi0, uint32_t hash);

/*
 * RC SEND between two QPs of this device (RoCE loopback, as when both ends
 * of a connection use local GIDs): the data goes straight into the receive
 * queue of the remote QP. RoCE packets on the wire are not modelled.
 */
static void rc_send_local(Mlx4State *s, Mlx4Qp *qp, const uint8_t *data,
                          uint32_t len)
{
    uint32_t rqpn = be32_to_cpu(qp->ctx.remote_qpn) & 0xffffff;
    Mlx4Qp *dst = mlx4_find_qp(s, rqpn);
    PktInfo none = { .l4off = -1 };

    if (!dst || dst->st != 0 ||
        (be32_to_cpu(dst->ctx.remote_qpn) & 0xffffff) != qp->qpn) {
        MLX4_UNIMPL("RC send from QP 0x%x to QP 0x%x that is not a connected "
                    "QP of this device (RoCE on the wire)",
                    qp->qpn, rqpn);
        return;
    }
    rq_deliver(s, dst, qp->port, data, len, &none, 0);
}

static void process_sq(Mlx4State *s, Mlx4Qp *qp)
{
    static uint8_t pkt[MAX_PKT];
    uint8_t w[1024];
    int budget = 4096;

    while (budget--) {
        uint32_t idx = qp->sq_head & (qp->sq_size - 1);
        Mlx4WqeCtrl *ctrl = (Mlx4WqeCtrl *)w;
        uint32_t op_own, flags, wlen, pos, plen = 0;
        uint32_t lso_hdr = 0, lso_mss = 0;
        uint8_t opcode, ds;
        bool owner, ok = true;

        if (!sq_read(s, qp, idx, 0, w, 16)) {
            return;
        }
        op_own = be32_to_cpu(ctrl->owner_opcode);
        owner = op_own >> 31;
        ds = ctrl->fence_size & 0x3f;
        if (owner != !!(qp->sq_head & qp->sq_size) || ds == 0) {
            return;
        }
        wlen = ds * 16;
        if (!sq_read(s, qp, idx, 0, w, wlen)) {
            return;
        }
        opcode = op_own & 0x1f;
        flags = be32_to_cpu(ctrl->srcrb_flags);
        pos = 16;
        if (opcode == 0x0e) { /* LSO */
            uint32_t mh = ldl_be_p(w + pos);
            lso_mss = mh >> 16;
            lso_hdr = mh & 0xffff;
            if (lso_hdr > sizeof(pkt) || pos + 4 + lso_hdr > wlen) {
                ok = false;
            } else {
                memcpy(pkt, w + pos + 4, lso_hdr);
                plen = lso_hdr;
                pos = QEMU_ALIGN_UP(pos + 4 + lso_hdr, 16);
            }
        } else if (opcode != 0x0a && opcode != 0x00) {
            MLX4_UNIMPL("send opcode 0x%x on QP 0x%x (st %u)", opcode, qp->qpn,
                        qp->st);
            ok = false;
        }
        while (ok && pos < wlen) {
            uint32_t bc = ldl_be_p(w + pos);
            if (bc & 0x80000000u) { /* inline */
                uint32_t n = bc & 0x3ff;
                if (pos + 4 + n > wlen || plen + n > sizeof(pkt)) {
                    ok = false;
                    break;
                }
                memcpy(pkt + plen, w + pos + 4, n);
                plen += n;
                pos = QEMU_ALIGN_UP(pos + 4 + n, 16);
            } else {
                Mlx4DataSeg *d = (Mlx4DataSeg *)(w + pos);
                uint32_t lkey = be32_to_cpu(d->lkey);
                uint32_t n = be32_to_cpu(d->byte_count);
                if (n && lkey != MLX4_EN_MEMTYPE_PAD) {
                    if (plen + n > sizeof(pkt) ||
                        !mlx4_lkey_rw(s, lkey, be64_to_cpu(d->addr), pkt + plen,
                                      n, false)) {
                        ok = false;
                        break;
                    }
                    plen += n;
                }
                pos += 16;
            }
        }
        if (ok && opcode == 0x0a && qp->st == 0) {
            rc_send_local(s, qp, pkt, plen);
        } else if (ok && opcode != 0x00 && plen >= 14) {
            if (qp->st != 7 && qp->st != 3) {
                MLX4_UNIMPL("send on QP 0x%x with service type %u", qp->qpn,
                            qp->st);
            } else if (opcode == 0x0e) {
                tx_lso(s, qp, pkt, plen, lso_hdr, lso_mss, flags, op_own,
                       ctrl->ins_vlan, be16_to_cpu(ctrl->vlan_tag));
            } else {
                tx_emit(s, qp, pkt, plen, flags, op_own, ctrl->ins_vlan,
                        be16_to_cpu(ctrl->vlan_tag));
            }
        } else if (!ok) {
            MLX4_WARN("malformed send WQE on QP 0x%x index %u", qp->qpn,
                      qp->sq_head);
        }
        if (flags & CQ_UPDATE) {
            Mlx4Cq *cq = mlx4_find_cq(s, qp->cqn_send);
            if (cq) {
                Mlx4Cqe cqe = { 0 };
                cqe.vlan_my_qpn = cpu_to_be32(qp->qpn);
                cqe.wqe_index = cpu_to_be16(qp->sq_head & 0xffff);
                cqe.byte_cnt = cpu_to_be32(plen);
                cqe.owner_sr_opcode = 0x40 | opcode;
                if (cq->ctx.flags & cpu_to_be32(1u << 19)) {
                    uint64_t ts = mlx4_hca_clock(s);
                    uint8_t *c8 = (uint8_t *)&cqe;
                    stl_be_p(c8 + 12, ts >> 16);
                    stw_be_p(c8 + 29, ts & 0xffff);
                }
                mlx4_write_cqe(s, cq, &cqe);
            } else {
                MLX4_WARN("send completion for QP 0x%x to unknown CQ 0x%x",
                          qp->qpn, qp->cqn_send);
            }
        }
        qp->sq_head += DIV_ROUND_UP(wlen, qp->sq_stride);
    }
}

void mlx4_send_doorbell(Mlx4State *s, uint32_t qpn)
{
    Mlx4Qp *qp = mlx4_find_qp(s, qpn);

    if (!qp) {
        MLX4_UNIMPL("send doorbell for unknown QP 0x%x", qpn);
        return;
    }
    if (qp->state != 3 && qp->state != 5) {
        MLX4_WARN("send doorbell for QP 0x%x in state %d", qpn, qp->state);
        return;
    }
    process_sq(s, qp);
}

/* ---- RX ---- */
static uint32_t toeplitz(const uint8_t *key, const uint8_t *in, int n)
{
    uint32_t h = 0, v = ldl_be_p(key);
    int i, b;

    for (i = 0; i < n; i++) {
        for (b = 7; b >= 0; b--) {
            if (in[i] & (1 << b)) {
                h ^= v;
            }
            v <<= 1;
            if ((i + 4) < 40 && (key[i + 4] & (1 << b))) {
                v |= 1;
            }
        }
    }
    return h;
}

static uint32_t rss_select(Mlx4State *s, Mlx4Qp *rq, const PktInfo *pi,
                           uint32_t *hash)
{
    const uint8_t *rc =
        (const uint8_t *)&rq->ctx + offsetof(Mlx4QpContext, pri_path) + 0x24;
    uint32_t base = get32(rc, 0);
    uint32_t dflt = get32(rc, 4) & 0xffffff;
    uint8_t fn = get8(rc, 10), fl = get8(rc, 11);
    uint32_t n = 1u << ((base >> 24) & 0x1f);
    uint8_t in[36];
    int len = 0;
    bool l4 = false;

    base &= 0xffffff;
    *hash = 0;
    if (pi->ipver == 4 && (fl & ((1 << 5) | (1 << 4) | (1 << 1)))) {
        stl_be_p(in, pi->sip[0]);
        stl_be_p(in + 4, pi->dip[0]);
        len = 8;
        l4 = (pi->proto == 6 && (fl & (1 << 4))) ||
             (pi->proto == 17 && (fl & (1 << 1)));
    } else if (pi->ipver == 6 && (fl & ((1 << 3) | (1 << 2) | (1 << 0)))) {
        int i;
        for (i = 0; i < 4; i++) {
            stl_be_p(in + i * 4, pi->sip[i]);
            stl_be_p(in + 16 + i * 4, pi->dip[i]);
        }
        len = 32;
        l4 = (pi->proto == 6 && (fl & (1 << 2))) ||
             (pi->proto == 17 && (fl & (1 << 0)));
    } else {
        return dflt;
    }
    if (l4 && pi->l4off >= 0 && !pi->frag) {
        stw_be_p(in + len, pi->sport);
        stw_be_p(in + len + 2, pi->dport);
        len += 4;
    }
    if (fn == 1) {
        *hash = toeplitz(rc + 12, in, len);
    } else {
        int i;
        for (i = 0; i + 3 < len; i += 4) {
            *hash ^= ldl_be_p(in + i);
        }
    }
    return base + (*hash & (n - 1));
}

static bool rule_match(const Mlx4Rule *r, int port, const uint8_t *p,
                       size_t len, const PktInfo *pi)
{
    int i;

    if (r->port != port) {
        return false;
    }
    if (r->type == 1) { /* all default (promiscuous) */
        return true;
    }
    if (r->type == 3) { /* multicast default */
        return p[0] & 1;
    }
    if (r->has_eth) {
        const Mlx4RuleEth *e = &r->eth;
        for (i = 0; i < 6; i++) {
            if ((p[i] & e->dst_mac_msk[i]) !=
                (e->dst_mac[i] & e->dst_mac_msk[i])) {
                return false;
            }
            if ((p[6 + i] & e->src_mac_msk[i]) !=
                (e->src_mac[i] & e->src_mac_msk[i])) {
                return false;
            }
        }
        if (e->ether_type_enable &&
            pi->ethertype != be16_to_cpu(e->ether_type)) {
            return false;
        }
        if (e->vlan_tag_msk) {
            uint16_t m = be16_to_cpu(e->vlan_tag_msk);
            if (!pi->vlan || (pi->tci & m) != (be16_to_cpu(e->vlan_tag) & m)) {
                return false;
            }
        }
    }
    if (r->has_ipv4) {
        uint32_t dm = be32_to_cpu(r->ip.dst_ip_msk),
                 sm = be32_to_cpu(r->ip.src_ip_msk);
        if (pi->ipver != 4 ||
            (pi->dip[0] & dm) != (be32_to_cpu(r->ip.dst_ip) & dm) ||
            (pi->sip[0] & sm) != (be32_to_cpu(r->ip.src_ip) & sm)) {
            return false;
        }
    }
    if (r->has_l4) {
        uint16_t dm = be16_to_cpu(r->l4.dst_port_msk),
                 sm = be16_to_cpu(r->l4.src_port_msk);
        if (pi->proto != r->l4_proto || pi->l4off < 0 ||
            (pi->dport & dm) != (be16_to_cpu(r->l4.dst_port) & dm) ||
            (pi->sport & sm) != (be16_to_cpu(r->l4.src_port) & sm)) {
            return false;
        }
    }
    if (r->has_vxlan) {
        uint16_t vp = 4789;
        if (pi->proto != 17 || pi->l4off < 0 || pi->dport != vp) {
            return false;
        }
        if (r->vx.vni_mask) {
            uint32_t vni = ldl_be_p(p + pi->l4off + 12) >> 8;
            uint32_t m = be32_to_cpu(r->vx.vni_mask) & 0xffffff;
            if ((vni & m) != ((be32_to_cpu(r->vx.vni) >> 8) & m)) {
                return false;
            }
        }
    }
    return true;
}

static void rx_csum(Mlx4State *s, const uint8_t *p, size_t len,
                    const PktInfo *pi, Mlx4Cqe *cqe)
{
    uint16_t st = 0;
    bool ipok = false;

    if (pi->ipver == 4) {
        st |= 1 << 6;
        if (pi->frag) {
            st |= 1 << 7;
        }
        if (pi->l3len > 20) {
            st |= 1 << 9;
        }
        ipok = csum_fold(csum_add(0, p + pi->l2len, pi->l3len)) == 0;
    } else if (pi->ipver == 6) {
        st |= 1 << 8;
        ipok = true;
    }
    if (ipok && !pi->frag && pi->l4off >= 0 &&
        (pi->proto == 6 || pi->proto == 17)) {
        uint32_t l4l = l4_len(p, len, pi);
        bool ok;
        if (pi->proto == 17 && pi->ipver == 4 &&
            lduw_be_p(p + pi->l4off + 6) == 0) {
            ok = true;
        } else {
            ok = l4l >= 8 && csum_fold(csum_add(pseudo_sum(p, pi, l4l),
                                                p + pi->l4off, l4l)) == 0;
        }
        if (ok) {
            st |= (pi->proto == 6 ? (1 << 10) : (1 << 11)) | (1 << 12);
            cqe->badfcs_enc |= 1 << 2;
            cqe->checksum = cpu_to_be16(0xffff);
        }
    }
    cqe->status = cpu_to_be16(st);
}

static void rq_deliver(Mlx4State *s, Mlx4Qp *qp, int port, const uint8_t *in,
                       size_t len, const PktInfo *pi0, uint32_t hash)
{
    static uint8_t buf[MAX_PKT + 8];
    Mlx4Port *p = &s->port[port - 1];
    const uint8_t *pkt = in;
    PktInfo pi = *pi0;
    Mlx4Cqe cqe = { 0 };
    Mlx4Cq *cq;
    uint8_t dbr[4];
    uint32_t prod, idx, pos, done = 0;
    uint8_t w[512];
    uint32_t vflags = 0;
    uint16_t tci = 0;

    if (qp->state < 2 || qp->state > 5) {
        MLX4_TRACE_PKT(s, "RX QP 0x%x: not ready (state %u)", qp->qpn,
                       qp->state);
        p->st.rx_dropped++;
        return;
    }
    if (qp->use_srq) {
        MLX4_UNIMPL("receive into SRQ 0x%x (QP 0x%x)", qp->srqn, qp->qpn);
        return;
    }
    mlx4_dma_read(s, qp->db_rec, dbr, 4);
    prod = ldl_be_p(dbr) & 0xffff;
    if (((prod - qp->rq_head) & 0xffff) == 0) {
        MLX4_TRACE_PKT(s, "RX QP 0x%x: no posted WQE (prod %u head %u)",
                       qp->qpn, prod, qp->rq_head);
        Mlx4Counter *c = qp_counter(s, qp);

        p->st.rx_dropped++;
        p->st.rx_nobuf++;
        if (c) {
            c->rx_nobuf_frames++;
            c->rx_nobuf_octets += len;
        }
        return;
    }
    cq = mlx4_find_cq(s, qp->cqn_recv);
    if (!cq) {
        MLX4_WARN("receive on QP 0x%x with unknown CQ 0x%x", qp->qpn,
                  qp->cqn_recv);
        return;
    }
    /* VLAN stripping unless disabled in the QP (param3 bit 30) */
    if (pi.vlan && !(be32_to_cpu(qp->ctx.param3) & (1u << 30)) && len >= 18) {
        tci = pi.tci;
        vflags = lduw_be_p(in + 12) == 0x88a8 ? (1u << 30) : (1u << 29);
        memcpy(buf, in, 12);
        memcpy(buf + 12, in + 16, len - 16);
        len -= 4;
        pkt = buf;
        parse_pkt(pkt, len, 0, &pi);
    }
    /* a frame from the wire is at least 60 bytes before the FCS */
    if (len < 60) {
        if (pkt != buf) {
            memcpy(buf, pkt, len);
            pkt = buf;
        }
        memset(buf + len, 0, 60 - len);
        len = 60;
    }
    /* keep the FCS when the QP asks for it (param3 bit 29, FCS_KEEP cap) */
    if (be32_to_cpu(qp->ctx.param3) & (1u << 29)) {
        if (pkt != buf) {
            memcpy(buf, pkt, len);
            pkt = buf;
        }
        stl_le_p(buf + len, net_crc32_le(buf, len) ^ 0xffffffff);
        len += 4;
    }
    idx = qp->rq_head & (qp->rq_size - 1);
    if (qp->rq_stride > sizeof(w) ||
        !mlx4_mtt_rw(s, qp->mtt, qp->pg_shift, qp->rq_off + idx * qp->rq_stride,
                     w, qp->rq_stride, false)) {
        MLX4_WARN("QP 0x%x (state %u): RX WQE %u not readable", qp->qpn,
                  qp->state, idx);
        return;
    }
    for (pos = 0; pos + 16 <= qp->rq_stride && done < len; pos += 16) {
        Mlx4DataSeg *d = (Mlx4DataSeg *)(w + pos);
        uint32_t n = be32_to_cpu(d->byte_count) & 0x7fffffff;
        uint32_t lkey = be32_to_cpu(d->lkey);
        if (lkey == MLX4_EN_MEMTYPE_PAD || n == 0) {
            break;
        }
        n = MIN(n, len - done);
        if (!mlx4_lkey_rw(s, lkey, be64_to_cpu(d->addr), (void *)(pkt + done),
                          n, true)) {
            break;
        }
        done += n;
    }
    if (done < len) {
        MLX4_WARN("RX packet of %zu bytes truncated to %u (QP 0x%x)", len, done,
                  qp->qpn);
    }
    cqe.vlan_my_qpn = cpu_to_be32(qp->qpn | vflags);
    cqe.immed_rss_invalid = cpu_to_be32(hash);
    cqe.sl_vid = cpu_to_be16(tci);
    rx_csum(s, pkt, len, &pi, &cqe);
    cqe.byte_cnt = cpu_to_be32(done);
    cqe.wqe_index = cpu_to_be16(qp->rq_head & 0xffff);
    cqe.owner_sr_opcode = 0x01; /* receive: send */
    if (cq->ctx.flags & cpu_to_be32(1u << 19)) {
        uint64_t ts = mlx4_hca_clock(s);
        uint8_t *c8 = (uint8_t *)&cqe;
        stl_be_p(c8 + 12, ts >> 16);
        stw_be_p(c8 + 29, ts & 0xffff);
    }
    qp->rq_head++;
    mlx4_write_cqe(s, cq, &cqe);
    if (qp_counter(s, qp)) {
        counter_add(&qp_counter(s, qp)->rx, in, len);
    }
}

/*
 * B0 steering: look the destination MAC up in the MCG table, else use the
 * promiscuous lists.
 */
static int b0_members(const uint8_t *e, uint32_t *qpns, int nq)
{
    uint32_t n = get32(e, 4) & 0xffffff;
    uint32_t i;
    int j;

    for (i = 0; i < n && nq < 16; i++) {
        uint32_t q = get32(e, 32 + i * 4) & 0xffffff;
        for (j = 0; j < nq && qpns[j] != q; j++) {
        }
        if (j == nq) {
            qpns[nq++] = q;
        }
    }
    return nq;
}

static int b0_lookup(Mlx4State *s, int port, const uint8_t *buf, uint32_t *qpns)
{
    Mlx4Port *p = &s->port[port - 1];
    int steer = (buf[0] & 1) ? 0 : 1;
    GHashTableIter it;
    gpointer k, v;
    int nq = 0;

    g_hash_table_iter_init(&it, s->mcgs);
    while (g_hash_table_iter_next(&it, &k, &v)) {
        const uint8_t *e = v;
        const uint8_t *gid = e + 16;
        if ((get32(e, 4) >> 30) != 1 /* MLX4_PROT_ETH */ || gid[5] != port ||
            ((gid[7] >> 1) & 1) != steer || memcmp(gid + 10, buf, 6)) {
            continue;
        }
        nq = b0_members(e, qpns, nq);
    }
    if (!nq && p->promisc[steer]) {
        nq = b0_members(p->promisc[steer], qpns, nq);
    }
    return nq;
}

ssize_t mlx4_eth_receive(Mlx4State *s, int port, const uint8_t *buf,
                         size_t size)
{
    Mlx4Port *p = &s->port[port - 1];
    Mlx4Rule *r;
    PktInfo pi;
    int best = 0x10000;
    uint32_t qpns[16];
    int nq = 0, i;

    if (!p->init || !s->hca_init) {
        return size;
    }
    if (size < 14) {
        return size;
    }
    p->st.rx_frames++;
    p->st.rx_bytes += size;
    if (buf[0] & 1) {
        if (!memcmp(buf, "\xff\xff\xff\xff\xff\xff", 6)) {
            p->st.rx_bcast++;
        } else {
            p->st.rx_mcast++;
        }
    }
    parse_pkt(buf, size, 0, &pi);
    if ((buf[0] & 1) && memcmp(buf, "\xff\xff\xff\xff\xff\xff", 6) &&
        p->mcf_enabled) {
        uint64_t d = ((uint64_t)buf[0] << 40) | ((uint64_t)buf[1] << 32) |
                     ((uint64_t)buf[2] << 24) | ((uint64_t)buf[3] << 16) |
                     ((uint64_t)buf[4] << 8) | buf[5];
        for (i = 0; i < p->n_mcf && p->mcf[i] != d; i++) {
        }
        if (i == p->n_mcf) {
            p->st.rx_dropped++;
            return size;
        }
    }
    if (!s->dmfs) {
        nq = b0_lookup(s, port, buf, qpns);
    }
    QTAILQ_FOREACH(r, &s->rules, next)
    {
        if (!rule_match(r, port, buf, size, &pi)) {
            continue;
        }
        if (r->prio < best) {
            best = r->prio;
            nq = 0;
        }
        if (r->prio == best && nq < 16) {
            for (i = 0; i < nq && qpns[i] != r->qpn; i++) {
            }
            if (i == nq) {
                qpns[nq++] = r->qpn;
            }
        }
    }
    MLX4_TRACE_PKT(s,
                   "RX port %d len %zu dst %02x:%02x:%02x:%02x:%02x:%02x type "
                   "0x%04x -> %d QPs (first 0x%x)",
                   port, size, buf[0], buf[1], buf[2], buf[3], buf[4], buf[5],
                   lduw_be_p(buf + 12), nq, nq ? qpns[0] : 0);
    if (!nq) {
        p->st.rx_dropped++;
        return size;
    }
    for (i = 0; i < nq; i++) {
        Mlx4Qp *qp = mlx4_find_qp(s, qpns[i]);
        uint32_t hash = 0;
        if (!qp) {
            MLX4_WARN("steering rule points at unknown QP 0x%x", qpns[i]);
            continue;
        }
        if (qp->rss) {
            uint32_t t = rss_select(s, qp, &pi, &hash);
            Mlx4Qp *rq = mlx4_find_qp(s, t);
            if (!rq) {
                MLX4_WARN("RSS QP 0x%x selected unknown QP 0x%x", qp->qpn, t);
                continue;
            }
            qp = rq;
        }
        if (qp->st != 7 && qp->st != 3) {
            MLX4_UNIMPL("Ethernet receive into QP 0x%x of service type %u",
                        qp->qpn, qp->st);
            continue;
        }
        rq_deliver(s, qp, port, buf, size, &pi, hash);
    }
    return size;
}
