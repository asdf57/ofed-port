/*
 * mlx4emu: firmware command interface (HCR opcodes) of the ConnectX-3 Pro
 * model.
 */
#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "hw/pci/pci_device.h"
#include "net/net.h"
#include "mlx4emu.h"

#define MBOX 4096

/* opcodes */
enum {
    OP_QUERY_DEV_CAP = 0x3,
    OP_QUERY_FW = 0x4,
    OP_QUERY_ADAPTER = 0x6,
    OP_INIT_HCA = 0x7,
    OP_CLOSE_HCA = 0x8,
    OP_INIT_PORT = 0x9,
    OP_CLOSE_PORT = 0xa,
    OP_QUERY_HCA = 0xb,
    OP_SET_PORT = 0xc,
    OP_SW2HW_MPT = 0xd,
    OP_QUERY_MPT = 0xe,
    OP_HW2SW_MPT = 0xf,
    OP_READ_MTT = 0x10,
    OP_WRITE_MTT = 0x11,
    OP_MAP_EQ = 0x12,
    OP_SW2HW_EQ = 0x13,
    OP_HW2SW_EQ = 0x14,
    OP_QUERY_EQ = 0x15,
    OP_SW2HW_CQ = 0x16,
    OP_HW2SW_CQ = 0x17,
    OP_QUERY_CQ = 0x18,
    OP_RST2INIT_QP = 0x19,
    OP_INIT2RTR_QP = 0x1a,
    OP_RTR2RTS_QP = 0x1b,
    OP_RTS2RTS_QP = 0x1c,
    OP_SQERR2RTS_QP = 0x1d,
    OP_2ERR_QP = 0x1e,
    OP_RTS2SQD_QP = 0x1f,
    OP_SQD2RTS_QP = 0x20,
    OP_2RST_QP = 0x21,
    OP_QUERY_QP = 0x22,
    OP_CONF_SPECIAL_QP = 0x23,
    OP_MAD_IFC = 0x24,
    OP_SYNC_TPT = 0x2f,
    OP_MODIFY_CQ = 0x2c,
    OP_INIT2INIT_QP = 0x2d,
    OP_DIAG_RPRT = 0x30,
    OP_NOP = 0x31,
    OP_MOD_STAT_CFG = 0x34,
    OP_SW2HW_SRQ = 0x35,
    OP_HW2SW_SRQ = 0x36,
    OP_QUERY_SRQ = 0x37,
    OP_SQD2SQD_QP = 0x38,
    OP_CONFIG_DEV = 0x3a,
    OP_ACCESS_REG = 0x3b,
    OP_ARM_SRQ = 0x40,
    OP_QUERY_PORT = 0x43,
    OP_SET_VLAN_FLTR = 0x47,
    OP_SET_MCAST_FLTR = 0x48,
    OP_DUMP_ETH_STATS = 0x49,
    OP_QUERY_IF_STAT = 0x54,
    OP_SET_IF_STAT = 0x55,
    OP_QUERY_FUNC = 0x56,
    OP_READ_MCG = 0x25,
    OP_WRITE_MCG = 0x26,
    OP_MGID_HASH = 0x27,
    OP_SET_NODE = 0x5a,
    OP_VIRT_PORT_MAP = 0x5c,
    OP_CONGESTION_CTRL = 0x68,
    OP_ACCESS_MEM = 0x2e,
    OP_ARM_COMM_CHANNEL = 0x57,
    OP_GEN_EQE = 0x58,
    OP_INFORM_FLR_DONE = 0x5b,
    OP_UPDATE_QP = 0x61,
    OP_FS_ATTACH = 0x65,
    OP_FS_DETACH = 0x66,
    OP_RUN_FW = 0xff6,
    OP_UNMAP_ICM = 0xff9,
    OP_MAP_ICM = 0xffa,
    OP_UNMAP_ICM_AUX = 0xffb,
    OP_MAP_ICM_AUX = 0xffc,
    OP_SET_ICM_SIZE = 0xffd,
    OP_UNMAP_FA = 0xffe,
    OP_MAP_FA = 0xfff,
};

/* ---- object tables ---- */
static void tbl_free(gpointer p)
{
    g_free(p);
}

void mlx4_cmd_init_state(Mlx4State *s)
{
    s->cqs =
        g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, tbl_free);
    s->qps =
        g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, tbl_free);
    s->srqs =
        g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, tbl_free);
    s->mpts =
        g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, tbl_free);
    s->mcgs =
        g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, tbl_free);
    QTAILQ_INIT(&s->rules);
}

void mlx4_cmd_reset_state(Mlx4State *s)
{
    Mlx4Rule *r, *t;

    g_hash_table_remove_all(s->cqs);
    g_hash_table_remove_all(s->qps);
    g_hash_table_remove_all(s->srqs);
    g_hash_table_remove_all(s->mpts);
    QTAILQ_FOREACH_SAFE(r, &s->rules, next, t)
    {
        QTAILQ_REMOVE(&s->rules, r, next);
        g_free(r);
    }
    s->next_reg_id = 1;
    s->v2p[0] = 1;
    s->v2p[1] = 2;
    s->rx_port_check_disabled = false;
    g_hash_table_remove_all(s->mcgs);
    {
        int i;
        for (i = 0; i < MLX4EMU_NUM_PORTS; i++) {
            g_free(s->port[i].promisc[0]);
            g_free(s->port[i].promisc[1]);
            s->port[i].promisc[0] = s->port[i].promisc[1] = NULL;
            s->port[i].mcf_enabled = false;
            s->port[i].n_mcf = 0;
            memset(s->port[i].qcn, 0, sizeof(s->port[i].qcn));
        }
    }
    memset(s->counters, 0, sizeof(s->counters));
    memset(s->config_dev, 0, sizeof(s->config_dev));
    s->config_dev[0x83] = 0x22; /* rx csum mode: NON_TCP_UDP|L4 on both ports */
    s->vxlan_port = 0;
    s->if_cnt_mode = 0;
    s->dmfs = false;
}

Mlx4Cq *mlx4_find_cq(Mlx4State *s, uint32_t cqn)
{
    return g_hash_table_lookup(s->cqs, GUINT_TO_POINTER(cqn & 0xffffff));
}

Mlx4Qp *mlx4_find_qp(Mlx4State *s, uint32_t qpn)
{
    return g_hash_table_lookup(s->qps, GUINT_TO_POINTER(qpn & 0xffffff));
}

Mlx4Mpt *mlx4_find_mpt(Mlx4State *s, uint32_t key)
{
    uint32_t idx = ((key << 24) | (key >> 8)) & ((1u << s->log_mpt_sz) - 1);
    return g_hash_table_lookup(s->mpts, GUINT_TO_POINTER(idx));
}

/* ---- CQ engine ---- */
void mlx4_write_cqe(Mlx4State *s, Mlx4Cq *cq, Mlx4Cqe *cqe)
{
    uint32_t nent = 1u << cq->log_size;
    uint64_t off = cq->page_offset +
                   (uint64_t)(cq->prod & (nent - 1)) * s->cqe_size + s->cqe_off;
    uint32_t ci;
    uint8_t dbr[4];

    /* the driver reports consumption in the CQ doorbell record (set_ci_db) */
    mlx4_dma_read(s, cq->db_rec, dbr, 4);
    cq->ci = ldl_be_p(dbr) & 0xffffff;
    ci = cq->ci;
    if ((uint32_t)((cq->prod & 0xffffff) - ci) & 0x800000) {
        ci -= 0x1000000;
    }
    if (((cq->prod - ci) & 0xffffff) >= nent) {
        MLX4_WARN("CQ 0x%x overflow (prod %u ci %u), CQE dropped", cq->cqn,
                  cq->prod, cq->ci);
        return;
    }
    cqe->owner_sr_opcode =
        (cqe->owner_sr_opcode & 0x7f) | ((cq->prod & nent) ? 0x80 : 0);
    if (!mlx4_mtt_rw(s, cq->mtt, cq->pg_shift, off, cqe, 31, true)) {
        MLX4_WARN("CQ 0x%x: CQE not written", cq->cqn);
        return;
    }
    mlx4_mtt_rw(s, cq->mtt, cq->pg_shift, off + 31, &cqe->owner_sr_opcode, 1,
                true);
    cq->prod++;
    if (cq->armed) {
        Mlx4Eqe eqe = { 0 };
        cq->armed = false;
        eqe.type = EV_COMP;
        eqe.raw[0] = cpu_to_be32(cq->cqn);
        mlx4_post_eqe(s, cq->eqn, &eqe);
    }
}

void mlx4_cq_arm(Mlx4State *s, uint32_t cqn, uint32_t cmd, uint32_t ci)
{
    Mlx4Cq *cq = mlx4_find_cq(s, cqn);

    if (!cq) {
        MLX4_UNIMPL("CQ doorbell for unknown CQ 0x%x cmd 0x%x", cqn, cmd);
        return;
    }
    MLX4_TRACE(s, "CQ arm cqn 0x%x cmd 0x%x ci %u prod %u", cqn, cmd,
               ci & 0xffffff, cq->prod);
    cq->ci = ci & 0xffffff;
    if (cmd != (1u << 24) && cmd != (2u << 24)) {
        MLX4_UNIMPL("CQ doorbell command 0x%x on CQ 0x%x", cmd, cqn);
        return;
    }
    cq->armed = true;
    if ((cq->prod & 0xffffff) != cq->ci) {
        Mlx4Eqe eqe = { 0 };
        cq->armed = false;
        eqe.type = EV_COMP;
        eqe.raw[0] = cpu_to_be32(cq->cqn);
        mlx4_post_eqe(s, cq->eqn, &eqe);
    }
}

/* ---- helpers ---- */
static void mbox_in(Mlx4State *s, uint64_t addr, void *buf, size_t len)
{
    mlx4_dma_read(s, addr, buf, len);
}

static void mbox_out(Mlx4State *s, uint64_t addr, const void *buf, size_t len)
{
    mlx4_dma_write(s, addr, buf, len);
}

void mlx4_mbox_out(Mlx4State *s, uint64_t addr, const void *buf, size_t len)
{
    mbox_out(s, addr, buf, len);
}

static uint64_t port_mac(Mlx4State *s, int port)
{
    const uint8_t *a = s->port[port - 1].conf.macaddr.a;
    return ((uint64_t)a[0] << 40) | ((uint64_t)a[1] << 32) |
           ((uint64_t)a[2] << 24) | ((uint64_t)a[3] << 16) |
           ((uint64_t)a[4] << 8) | a[5];
}

static uint64_t node_guid(Mlx4State *s)
{
    uint64_t m = port_mac(s, 1);
    /* EUI-64 from the port 1 MAC, the way Mellanox derives GUIDs */
    return ((m >> 24) << 40) | (0x0003ull << 24) | (m & 0xffffff);
}

/* ---- QUERY_FW / DEV_CAP ---- */
static uint8_t cmd_query_fw(Mlx4State *s, uint64_t out)
{
    uint8_t b[0x100] = { 0 };

    /* fw pages | major in the first dword, subminor | minor in the second */
    put16(b, 0x00, MLX4EMU_FW_PAGES);
    put16(b, 0x02, 2); /* 2.42.5000 */
    put16(b, 0x04, 5000);
    put16(b, 0x06, 42);
    put8(b, 0x09, 0);  /* PPF id */
    put16(b, 0x0a, 3); /* cmd interface rev */
    put8(b, 0x0f, 4);  /* log max outstanding commands */
    put64(b, 0x20, MLX4EMU_CLR_INT_BASE);
    put32(b, 0x28, 0 << 6); /* clr int bar 0 */
    put64(b, 0x30, MLX4EMU_CATAS_BASE);
    put32(b, 0x38, MLX4EMU_CATAS_SIZE);
    put32(b, 0x3c, 0 << 6);
    put64(b, 0x40, MLX4EMU_COMM_BASE);
    put32(b, 0x48, 0 << 6); /* comm channel in BAR0 */
    put64(b, 0x50, MLX4EMU_CLOCK_BASE);
    put32(b, 0x58, 0 << 6);
    mbox_out(s, out, b, sizeof(b));
    return CMD_STAT_OK;
}

static uint8_t cmd_query_dev_cap(Mlx4State *s, uint64_t out)
{
    uint8_t b[0x100] = { 0 };
    uint64_t flags = (1ull << 0) | (1ull << 1) | (1ull << 2) |
                     (1ull << 3) | /* RC UC UD XRC */
                     (1ull << 6) | (1ull << 7) | (1ull << 8) |
                     (1ull << 9) | /* SRQ IPOIB_CSUM PKEY QKEY */
                     (1ull << 12) | (1ull << 15) | (1ull << 16) |
                     (1ull << 17) | /* DPDP BLH MW APM */
                     (1ull << 18) | (1ull << 19) | (1ull << 20) |
                     (1ull << 21) | /* ATOMIC RAW_MC AV_PORT UD_MC */
                     (1ull << 30) | /* IBoE */
                     (1ull << 32) | (1ull << 34) |
                     (1ull << 40) | /* UC_LOOPBACK FCS_KEEP UDP_RSS */
                     (1ull << 41) | (1ull << 42) |
                     (1ull << 48) | (1ull << 49) |
                     /* VEP_UC VEP_MC COUNTERS IF_CNT_EXT */
                     (1ull << 52) | (1ull << 53) |
                     (1ull << 59) | /* RSS_IP_FRAG ETH_SCHED MNG_EV */
                     (1ull << 61) | (1ull << 62); /* 64B EQE/CQE */

    put8(b, 0x10, 15);     /* log max SRQ size */
    put8(b, 0x11, 14);     /* log max QP size (16K WQEs) */
    put8(b, 0x12, 6);      /* reserved QPs 64 */
    put8(b, 0x13, 23);     /* max QPs */
    put8(b, 0x14, 6 << 4); /* reserved SRQs */
    put8(b, 0x15, 23);
    put8(b, 0x19, 22); /* log max CQ size */
    put8(b, 0x1a, 7);  /* reserved CQs 128 */
    put8(b, 0x1b, 24);
    put8(b, 0x1d, 24);     /* max MPTs */
    put8(b, 0x1e, 2);      /* reserved EQs */
    put8(b, 0x1f, 9);      /* max EQs 512 */
    put8(b, 0x20, 4 << 4); /* reserved MTTs */
    put8(b, 0x21, 0x3f);
    put8(b, 0x22, 4); /* reserved MRWs */
    put8(b, 0x23, 0x3f);
    put16(
        b, 0x26,
        MLX4EMU_NUM_SYS_EQS); /* sys EQs, split by QUERY_FUNC */
    put8(b, 0x27, 0x1b);
    put8(b, 0x29, 4); /* max requester per QP */
    put8(b, 0x2b, 4);
    put8(b, 0x2d, 16);              /* max GSO 64K */
    put8(b, 0x2e, 0x20 | 0x10 | 8); /* RSS XOR + Toeplitz, table 256 */
    put8(b, 0x2f, 0x15);
    put8(b, 0x33, 1);    /* resize SRQ */
    put8(b, 0x34, 0x80); /* port beacon */
    put8(b, 0x35, 15);   /* local CA ACK delay */
    put8(b, 0x36, (5 << 4) | 3);
    put8(b, 0x37, (8 << 4) | MLX4EMU_NUM_PORTS);
    put8(b, 0x38, 31); /* log max msg */
    put8(b, 0x3b, 7);
    put8(b, 0x3e, 0x80); /* CQ timestamp support */
    put8(b, 0x3f, 7);
    put32(b, 0x40, flags >> 32);
    put32(b, 0x44, (uint32_t)flags);
    put8(b, 0x48, 8 << 4); /* reserved UARs */
    put8(b, 0x49, 3);      /* UAR area 8 MB */
    put8(b, 0x4b, 12);     /* min page size 4K */
    put8(b, 0x4c, 0);      /* no BlueFlame */
    put8(b, 0x51, 62);     /* max SQ S/G */
    put16(b, 0x52, 1008);  /* max SQ desc size */
    put8(b, 0x55, 32);
    put16(b, 0x56, 512);
    put8(b, 0x61, 3); /* log max QP per MCG */
    put8(b, 0x62, 0);
    put8(b, 0x63, 13);
    put8(b, 0x64, 4 << 4); /* reserved PDs */
    put8(b, 0x65, 23);
    put8(b, 0x66, 0);
    put8(b, 0x67, 16);
    put32(b, 0x68, MLX4EMU_MAX_COUNTERS);
    put32(b, 0x6c, MLX4EMU_MAX_COUNTERS); /* extended mode counters */
    put32(b, 0x70,
          (1u << 16) | (1u << 18) |
              (1u << 19));      /* UPDATE_QP, SRC_CHECK_LB, LB_SRC_CHK */
    put8(b, 0x74, 0x80);        /* DMFS IPoIB */
    put8(b, 0x76, 0x80 | 6);    /* DMFS enabled, log max ucast range */
    put8(b, 0x77, 24);          /* QPs per DMFS entry */
    put8(b, 0x7b, 1);           /* QCN (802.1Qau congestion control) */
    put8(b, 0x7a, 0x80 | 0x40); /* EQE / CQE stride */
    put16(b, 0x80, 32);         /* RDMARC entry */
    put16(b, 0x82, 256);        /* QPC entry */
    put16(b, 0x84, 64);         /* AUXC */
    put16(b, 0x86, 128);        /* ALTC */
    put16(b, 0x88, 64);         /* EQC */
    put16(b, 0x8a, 64);         /* CQC */
    put16(b, 0x8c, 32);         /* SRQC */
    put16(b, 0x8e, 8);          /* cMPT */
    put16(b, 0x90, 8);          /* MTT */
    put16(b, 0x92, 64);         /* dMPT */
    put32(b, 0x94,
          (1u << 29) | (1u << 24) /* PORT_REMAP */ | (1u << 1) | (1u << 6) |
              (1u << 7) | (1u << 9) | (1u << 10) |
              (1u << 11)); /* CONFIG_DEV + BMME flags */
    put32(b, 0x98, 0x100); /* reserved lkey */
    put32(b, 0x9c, 0);
    put8(b, 0x9e, (1 << 3) | (1 << 5)); /* VXLAN offloads, ETS config */
    put64(b, 0xa0, 1ull << 36);         /* max ICM */
    mbox_out(s, out, b, sizeof(b));
    return CMD_STAT_OK;
}

static uint8_t cmd_query_port(Mlx4State *s, uint32_t port, uint64_t out)
{
    uint8_t b[0x100] = { 0 };

    if (port < 1 || port > MLX4EMU_NUM_PORTS) {
        MLX4_UNIMPL("QUERY_PORT for port %u", port);
        return CMD_STAT_BAD_PARAM;
    }
    put8(b, 0x00,
         (mlx4_port_link_up(s, port) ? 0x80 : 0) | 0x08 | 0x02); /* ETH only */
    put8(b, 0x01, 5);            /* IB MTU 4096 (core); autoneg off (en) */
    put16(b, 0x02, 10240);       /* max ETH MTU */
    put8(b, 0x05, 0x01);         /* 10G XFI */
    put8(b, 0x06, 3);            /* width cap */
    put8(b, 0x07, (7 << 4) | 7); /* 128 GIDs, 128 pkeys */
    put8(b, 0x0a, (7 << 4) | 7); /* log max VLANs/MACs */
    put8(b, 0x0b, (8 << 4) | 8);
    put64(b, 0x10, port_mac(s, port));
    put32(b, 0x18, (0x7u << 24) | 0x0002c9); /* transceiver type / vendor OUI */
    put16(b, 0x1c, 850);
    put64(b, 0x20, 0x10); /* 10GBASE-SR */
    mbox_out(s, out, b, sizeof(b));
    return CMD_STAT_OK;
}

static uint8_t cmd_query_adapter(Mlx4State *s, uint64_t out)
{
    uint8_t b[0x100] = { 0 };
    const char *bid = "MT_1090111023";
    uint8_t tmp[16] = { 0 };
    int i;

    put8(b, 0x10, 0); /* INTA pin */
    memcpy(tmp, bid, strlen(bid));
    /* firmware byte swaps each dword of the board id */
    for (i = 0; i < 4; i++) {
        b[0x20 + 0xd0 + i * 4 + 0] = tmp[i * 4 + 3];
        b[0x20 + 0xd0 + i * 4 + 1] = tmp[i * 4 + 2];
        b[0x20 + 0xd0 + i * 4 + 2] = tmp[i * 4 + 1];
        b[0x20 + 0xd0 + i * 4 + 3] = tmp[i * 4 + 0];
    }
    mbox_out(s, out, b, sizeof(b));
    return CMD_STAT_OK;
}

/* ---- ICM ---- */
static uint8_t cmd_map(Mlx4State *s, uint16_t op, uint64_t in, uint32_t n)
{
    uint8_t b[MBOX];
    uint32_t i;

    if (n > MBOX / 16) {
        MLX4_UNIMPL("MAP command 0x%x with %u entries", op, n);
        return CMD_STAT_BAD_PARAM;
    }
    mbox_in(s, in, b, n * 16);
    for (i = 0; i < n; i++) {
        uint64_t virt = get64(b, i * 16);
        uint64_t pa = get64(b, i * 16 + 8);
        int lg = pa & 0x3f;
        uint64_t pages = 1ull << lg, j;

        pa &= ~0xfffull;
        if (op != OP_MAP_ICM) {
            continue; /* firmware area / aux ICM: we keep nothing there */
        }
        for (j = 0; j < pages; j++) {
            g_hash_table_insert(s->icm, GUINT_TO_POINTER((virt >> 12) + j),
                                GUINT_TO_POINTER((pa >> 12) + j + 1));
        }
    }
    return CMD_STAT_OK;
}

static uint8_t cmd_init_hca(Mlx4State *s, uint64_t in)
{
    uint8_t *b = s->init_hca;
    uint32_t eqecqe;
    uint8_t stride;

    mbox_in(s, in, b, 0x200);
    if (get8(b, 0) != 2) {
        MLX4_UNIMPL("INIT_HCA version %u", get8(b, 0));
    }
    s->qpc_base = get64(b, 0x30) & ~0xffull;
    s->log_num_qps = get8(b, 0x37) & 0x1f;
    s->srqc_base = get64(b, 0x48) & ~0xffull;
    s->log_num_srqs = get8(b, 0x4f) & 0x1f;
    s->cqc_base = get64(b, 0x50) & ~0xffull;
    s->log_num_cqs = get8(b, 0x57) & 0x1f;
    eqecqe = get32(b, 0x58);
    stride = get8(b, 0x5b);
    s->altc_base = get64(b, 0x60);
    s->auxc_base = get64(b, 0x70);
    s->eqc_base = get64(b, 0x80) & ~0xffull;
    s->log_num_eqs = get8(b, 0x87) & 0x1f;
    s->rdmarc_base = get64(b, 0x90) & ~0xffull;
    s->dmfs = get32(b, 0x14) & (1u << 6);
    if (s->dmfs) {
        s->mc_base = get64(b, 0x1d0);
        s->log_mc_entry_sz = get8(b, 0x1e3);
        s->log_mc_table_sz = get8(b, 0x1eb);
    } else {
        s->mc_base = get64(b, 0xc0);
        s->log_mc_entry_sz = get8(b, 0xd3);
        s->log_mc_hash_sz = get8(b, 0xd7);
        s->log_mc_table_sz = get8(b, 0xdb);
        if (!(get8(b, 0xd8) & (1 << 3))) {
            MLX4_UNIMPL("INIT_HCA with A0 steering (no UC steering bit)");
        }
    }
    s->dmpt_base = get64(b, 0xf0);
    s->log_mpt_sz = get8(b, 0xfb) & 0x3f;
    s->mtt_base = get64(b, 0x100);
    s->cmpt_base = get64(b, 0x108);
    s->log_uar_sz = get8(b, 0x12a);
    s->uar_page_sz = get8(b, 0x12b);
    if (stride) {
        s->eqe_size = 32 << (stride & 0xf);
        s->cqe_size = 32 << ((stride >> 4) & 0xf);
        s->eqe_off = s->cqe_off = 0;
    } else {
        s->eqe_size = (eqecqe & (1u << 29)) ? 64 : 32;
        s->eqe_off = s->eqe_size - 32;
        s->cqe_size = (eqecqe & (1u << 30)) ? 64 : 32;
        s->cqe_off = s->cqe_size - 32;
    }
    if (s->uar_page_sz != 0) {
        MLX4_UNIMPL("INIT_HCA UAR page size %u (only 4K UAR pages modelled)",
                    s->uar_page_sz);
    }
    MLX4_TRACE(
        s,
        "INIT_HCA qpc=0x%" PRIx64 "/%u cqc=0x%" PRIx64 "/%u eqc=0x%" PRIx64
        "/%u "
        "mtt=0x%" PRIx64 " dmpt=0x%" PRIx64 "/%u eqe=%u+%u cqe=%u+%u dmfs=%d",
        s->qpc_base, s->log_num_qps, s->cqc_base, s->log_num_cqs, s->eqc_base,
        s->log_num_eqs, s->mtt_base, s->dmpt_base, s->log_mpt_sz, s->eqe_size,
        s->eqe_off, s->cqe_size, s->cqe_off, s->dmfs);
    s->hca_init = true;
    return CMD_STAT_OK;
}

static uint8_t cmd_query_hca(Mlx4State *s, uint64_t out)
{
    uint8_t b[0x200];

    memcpy(b, s->init_hca, sizeof(b));
    put32(b, 0x04, 0);
    put32(b, 0x08, 0);
    put16(b, 0x0c, MLX4EMU_HCA_CLOCK_MHZ);
    mbox_out(s, out, b, sizeof(b));
    return CMD_STAT_OK;
}

/* ---- EQ ---- */
static uint8_t cmd_sw2hw_eq(Mlx4State *s, uint64_t in, uint32_t eqn)
{
    Mlx4EqContext c;
    Mlx4Eq *eq;
    uint32_t st;

    if (eqn >= MLX4EMU_MAX_EQS) {
        return CMD_STAT_BAD_PARAM;
    }
    mbox_in(s, in, &c, sizeof(c));
    eq = &s->eq[eqn];
    memset(eq, 0, sizeof(*eq));
    eq->valid = true;
    eq->flags = be32_to_cpu(c.flags);
    eq->log_size = c.log_eq_size & 0x1f;
    eq->intr = c.intr;
    eq->pg_shift = (c.log_page_size & 0x3f) + 12;
    eq->mtt =
        ((uint64_t)c.mtt_base_addr_h << 32) | be32_to_cpu(c.mtt_base_addr_l);
    eq->page_offset = be16_to_cpu(c.page_offset);
    eq->prod = be32_to_cpu(c.producer_index);
    eq->ci = be32_to_cpu(c.consumer_index);
    st = (eq->flags >> 8) & 0xf;
    eq->armed = (st == 9 || st == 11);
    if (eq->page_offset) {
        MLX4_UNIMPL("SW2HW_EQ eqn %u page_offset 0x%x", eqn, eq->page_offset);
    }
    if (c.eq_period || c.eq_max_count) {
        MLX4_TRACE(s, "EQ %u moderation period %u count %u ignored", eqn,
                   c.eq_period, c.eq_max_count);
    }
    mlx4_eq_init_owner(s, eq);
    MLX4_TRACE(s, "SW2HW_EQ %u log_size %u intr %u mtt 0x%" PRIx64 " pg %u",
               eqn, eq->log_size, eq->intr, eq->mtt, eq->pg_shift);
    return CMD_STAT_OK;
}

static uint8_t cmd_hw2sw_eq(Mlx4State *s, uint64_t out, uint32_t eqn)
{
    Mlx4EqContext c = { 0 };
    Mlx4Eq *eq;

    if (eqn >= MLX4EMU_MAX_EQS || !s->eq[eqn].valid) {
        return CMD_STAT_BAD_RES_STATE;
    }
    eq = &s->eq[eqn];
    c.log_eq_size = eq->log_size;
    c.intr = eq->intr;
    c.producer_index = cpu_to_be32(eq->prod);
    c.consumer_index = cpu_to_be32(eq->ci);
    if (out) {
        mbox_out(s, out, &c, sizeof(c));
    }
    eq->valid = false;
    return CMD_STAT_OK;
}

static uint8_t cmd_map_eq(Mlx4State *s, uint64_t mask, uint32_t in_mod)
{
    uint32_t eqn = in_mod & 0x3ff;
    bool unmap = in_mod & 0x80000000u;
    int i;

    for (i = 0; i < 64; i++) {
        if (mask & (1ull << i)) {
            s->event_eq[i] = unmap ? -1 : (int)eqn;
        }
    }
    return CMD_STAT_OK;
}

/* ---- CQ ---- */
static void cq_from_ctx(Mlx4Cq *cq, const Mlx4CqContext *c)
{
    cq->ctx = *c;
    cq->log_size = (be32_to_cpu(c->logsize_usrpage) >> 24) & 0x1f;
    cq->eqn = c->comp_eqn;
    cq->pg_shift = (c->log_page_size & 0x3f) + 12;
    cq->mtt =
        ((uint64_t)c->mtt_base_addr_h << 32) | be32_to_cpu(c->mtt_base_addr_l);
    cq->page_offset = be16_to_cpu(c->page_offset);
    cq->db_rec = be64_to_cpu(c->db_rec_addr);
}

/*
 * Without SW_CQ_INIT (op_mod 0) the firmware hands every CQE to hardware:
 * it sets the ownership bit so the zeroed buffer reads as empty.
 */
static void cq_init_owner(Mlx4State *s, Mlx4Cq *cq)
{
    uint32_t nent = 1u << cq->log_size;
    uint8_t owner = 0x80;
    uint32_t i;

    for (i = 0; i < nent; i++) {
        uint64_t off =
            cq->page_offset + (uint64_t)i * s->cqe_size + s->cqe_off + 31;
        mlx4_mtt_rw(s, cq->mtt, cq->pg_shift, off, &owner, 1, true);
    }
}

/* SW2HW_CQ: in_mod = cqn, op_mod 1 = the driver already initialized the CQEs */
static uint8_t cmd_sw2hw_cq(Mlx4State *s, uint64_t in, uint32_t cqn,
                            uint8_t op_mod)
{
    Mlx4CqContext c;
    Mlx4Cq *cq = g_new0(Mlx4Cq, 1);
    uint32_t flags;

    mbox_in(s, in, &c, sizeof(c));
    cq->cqn = cqn & 0xffffff;
    cq_from_ctx(cq, &c);
    cq->prod = be32_to_cpu(c.producer_index);
    cq->ci = be32_to_cpu(c.consumer_index);
    flags = be32_to_cpu(c.flags);
    if (flags & (1u << 18)) {
        MLX4_UNIMPL("SW2HW_CQ 0x%x flags 0x%x (collapsed CQ)", cqn, flags);
    }
    if (cq->page_offset) {
        MLX4_UNIMPL("SW2HW_CQ 0x%x page_offset 0x%x", cqn, cq->page_offset);
    }
    g_hash_table_replace(s->cqs, GUINT_TO_POINTER(cq->cqn), cq);
    if (op_mod == 0) {
        cq_init_owner(s, cq);
    } else if (op_mod != 1) {
        MLX4_UNIMPL("SW2HW_CQ 0x%x op_mod %u", cqn, op_mod);
    }
    MLX4_TRACE(s, "SW2HW_CQ 0x%x log_size %u eqn %u mtt 0x%" PRIx64 " pg %u",
               cq->cqn, cq->log_size, cq->eqn, cq->mtt, cq->pg_shift);
    return CMD_STAT_OK;
}

static uint8_t cmd_hw2sw_cq(Mlx4State *s, uint64_t out, uint32_t cqn)
{
    Mlx4Cq *cq = mlx4_find_cq(s, cqn);

    if (!cq) {
        return CMD_STAT_BAD_RES_STATE;
    }
    if (out) {
        Mlx4CqContext c = cq->ctx;
        c.producer_index = cpu_to_be32(cq->prod);
        mbox_out(s, out, &c, sizeof(c));
    }
    g_hash_table_remove(s->cqs, GUINT_TO_POINTER(cqn & 0xffffff));
    return CMD_STAT_OK;
}

static uint8_t cmd_modify_cq(Mlx4State *s, uint64_t in, uint32_t cqn,
                             uint8_t op_mod)
{
    Mlx4Cq *cq = mlx4_find_cq(s, cqn);
    uint8_t b[sizeof(Mlx4CqContext)];
    Mlx4CqContext *c = (Mlx4CqContext *)b;

    if (!cq) {
        return CMD_STAT_BAD_RES_STATE;
    }
    mbox_in(s, in, b, sizeof(b));
    if (op_mod == 1) { /* moderation */
        cq->ctx.cq_max_count = c->cq_max_count;
        cq->ctx.cq_period = c->cq_period;
        return CMD_STAT_OK;
    }
    if (op_mod == 0) { /* resize */
        uint32_t prod = cq->prod;
        cq_from_ctx(cq, c);
        cq->prod = prod;
        MLX4_UNIMPL(
            "MODIFY_CQ resize of CQ 0x%x (CQE copy to new buffer not modelled)",
            cqn);
        return CMD_STAT_OK;
    }
    MLX4_UNIMPL("MODIFY_CQ op_mod %u", op_mod);
    return CMD_STAT_BAD_OP;
}

/* ---- SRQ ---- */
static uint8_t cmd_sw2hw_srq(Mlx4State *s, uint64_t in, uint32_t srqn)
{
    Mlx4Srq *q = g_new0(Mlx4Srq, 1);

    mbox_in(s, in, &q->ctx, sizeof(q->ctx));
    q->srqn = srqn & 0xffffff;
    g_hash_table_replace(s->srqs, GUINT_TO_POINTER(q->srqn), q);
    return CMD_STAT_OK;
}

/* ---- MPT ---- */
static uint8_t cmd_sw2hw_mpt(Mlx4State *s, uint64_t in, uint32_t idx)
{
    Mlx4Mpt *m = g_new0(Mlx4Mpt, 1);

    mbox_in(s, in, &m->e, sizeof(m->e));
    m->index = idx;
    g_hash_table_replace(s->mpts, GUINT_TO_POINTER(idx), m);
    if (s->dmpt_base) {
        mlx4_icm_rw(s, s->dmpt_base + (uint64_t)idx * 64, &m->e, sizeof(m->e),
                    true);
    }
    MLX4_TRACE(s,
               "SW2HW_MPT idx 0x%x key 0x%x flags 0x%x start 0x%" PRIx64
               " len 0x%" PRIx64,
               idx, be32_to_cpu(m->e.key), be32_to_cpu(m->e.flags),
               be64_to_cpu(m->e.start), be64_to_cpu(m->e.length));
    return CMD_STAT_OK;
}

static uint8_t cmd_hw2sw_mpt(Mlx4State *s, uint64_t out, uint32_t idx)
{
    Mlx4Mpt *m = g_hash_table_lookup(s->mpts, GUINT_TO_POINTER(idx));

    if (!m) {
        return CMD_STAT_BAD_RES_STATE;
    }
    if (out) {
        mbox_out(s, out, &m->e, sizeof(m->e));
    }
    if (s->dmpt_base) {
        Mlx4MptEntry e = m->e;
        e.flags =
            cpu_to_be32((be32_to_cpu(e.flags) & ~(0xfu << 28)) | (0xfu << 28));
        mlx4_icm_rw(s, s->dmpt_base + (uint64_t)idx * 64, &e, sizeof(e), true);
    }
    g_hash_table_remove(s->mpts, GUINT_TO_POINTER(idx));
    return CMD_STAT_OK;
}

static uint8_t cmd_write_mtt(Mlx4State *s, uint64_t in, uint32_t n)
{
    uint8_t b[MBOX];
    uint64_t start;

    if (n > (MBOX - 16) / 8) {
        return CMD_STAT_BAD_PARAM;
    }
    mbox_in(s, in, b, 16 + n * 8);
    start = get64(b, 0);
    mlx4_icm_rw(s, s->mtt_base + start * 8, b + 16, n * 8, true);
    return CMD_STAT_OK;
}

/* ---- QP ---- */
static void qp_derive(Mlx4State *s, Mlx4Qp *qp)
{
    Mlx4QpContext *c = &qp->ctx;
    uint32_t flags = be32_to_cpu(c->flags);

    qp->st = (flags >> 16) & 0xff;
    qp->rss = flags & (1u << 13);
    qp->port = ((c->pri_path.sched_queue >> 6) & 1) + 1;
    qp->sq_size = 1u << ((c->sq_size_stride >> 3) & 0x1f);
    qp->sq_stride = 16u << (c->sq_size_stride & 7);
    qp->rq_size = 1u << ((c->rq_size_stride >> 3) & 0x1f);
    qp->rq_stride = 16u << (c->rq_size_stride & 7);
    qp->srqn = be32_to_cpu(c->srqn) & 0xffffff;
    qp->use_srq = be32_to_cpu(c->srqn) & (1u << 24);
    /* the work queue with the larger stride comes first in the buffer */
    if (qp->rq_stride > qp->sq_stride) {
        qp->rq_off = 0;
        qp->sq_off = qp->rq_size * qp->rq_stride;
    } else {
        qp->sq_off = 0;
        qp->rq_off = qp->sq_size * qp->sq_stride;
    }
    qp->pg_shift = (c->log_page_size & 0x3f) + 12;
    qp->mtt =
        ((uint64_t)c->mtt_base_addr_h << 32) | be32_to_cpu(c->mtt_base_addr_l);
    qp->cqn_send = be32_to_cpu(c->cqn_send) & 0xffffff;
    qp->cqn_recv = be32_to_cpu(c->cqn_recv) & 0xffffff;
    qp->db_rec = be64_to_cpu(c->db_rec_addr);
}

static uint8_t cmd_qp_modify(Mlx4State *s, uint16_t op, uint8_t op_mod,
                             uint64_t in, uint32_t in_mod)
{
    uint32_t qpn = in_mod & 0xffffff;
    Mlx4Qp *qp = mlx4_find_qp(s, qpn);
    uint8_t b[8 + sizeof(Mlx4QpContext)];
    int new_state;

    switch (op) {
    case OP_RST2INIT_QP:
    case OP_INIT2INIT_QP:
        new_state = 1;
        break;
    case OP_INIT2RTR_QP:
        new_state = 2;
        break;
    case OP_RTR2RTS_QP:
    case OP_RTS2RTS_QP:
    case OP_SQERR2RTS_QP:
    case OP_SQD2RTS_QP:
        new_state = 3;
        break;
    case OP_RTS2SQD_QP:
    case OP_SQD2SQD_QP:
        new_state = 5;
        break;
    case OP_2ERR_QP:
        new_state = 6;
        break;
    default:
        new_state = 0;
        break;
    }
    if (!qp) {
        if (op != OP_RST2INIT_QP && op != OP_2RST_QP && op != OP_2ERR_QP) {
            MLX4_WARN("QP 0x%x transition 0x%x from RESET", qpn, op);
            return CMD_STAT_BAD_QP_STATE;
        }
        qp = g_new0(Mlx4Qp, 1);
        qp->qpn = qpn;
        g_hash_table_replace(s->qps, GUINT_TO_POINTER(qpn), qp);
    }
    if (op == OP_2RST_QP || op == OP_2ERR_QP) {
        qp->state = new_state;
        if (op == OP_2RST_QP) {
            qp->sq_head = qp->rq_head = 0;
        }
        MLX4_TRACE(s, "QP 0x%x -> %s", qpn, op == OP_2RST_QP ? "RST" : "ERR");
        return CMD_STAT_OK;
    }
    mbox_in(s, in, b, sizeof(b));
    qp->optpar = get32(b, 0);
    if (op == OP_RST2INIT_QP || qp->state == 0) {
        memcpy(&qp->ctx, b + 8, sizeof(qp->ctx));
    } else if (op == OP_INIT2RTR_QP || op == OP_INIT2INIT_QP) {
        /*
         * The buffer (MTT, page size) and the doorbell record are taken at
         * RST2INIT only (mlx4_qp_modify fills them for RST2INIT; mlx4_ib
         * leaves them zero in later transitions).
         */
        Mlx4QpContext old = qp->ctx;

        memcpy(&qp->ctx, b + 8, sizeof(qp->ctx));
        qp->ctx.mtt_base_addr_h = old.mtt_base_addr_h;
        qp->ctx.mtt_base_addr_l = old.mtt_base_addr_l;
        qp->ctx.log_page_size = old.log_page_size;
        qp->ctx.db_rec_addr = old.db_rec_addr;
    } else {
        /* later transitions: take the paths/params the driver passed */
        Mlx4QpContext *c = (Mlx4QpContext *)(b + 8);
        if (qp->optpar & (1u << 7)) {
            qp->ctx.pri_path = c->pri_path;
        }
        if (qp->optpar & (1u << 16)) {
            qp->ctx.pri_path.sched_queue = c->pri_path.sched_queue;
        }
        if (qp->optpar & (1u << 20)) {
            qp->ctx.pri_path.counter_index = c->pri_path.counter_index;
        }
        if (qp->optpar & (1u << 21)) {
            qp->ctx.param3 = c->param3;
        }
        qp->ctx.next_send_psn = c->next_send_psn;
    }
    qp_derive(s, qp);
    if (op == OP_RST2INIT_QP) {
        qp->sq_head = be16_to_cpu(qp->ctx.sq_wqe_counter);
        qp->rq_head = be16_to_cpu(qp->ctx.rq_wqe_counter);
    }
    qp->state = new_state;
    MLX4_TRACE(s,
               "QP 0x%x op 0x%x -> state %d st %u rss %d port %d sq %ux%u@%u "
               "rq %ux%u@%u "
               "cq s/r 0x%x/0x%x mtt 0x%" PRIx64 " pg %u db 0x%" PRIx64
               " srq %d/0x%x",
               qpn, op, new_state, qp->st, qp->rss, qp->port, qp->sq_size,
               qp->sq_stride, qp->sq_off, qp->rq_size, qp->rq_stride,
               qp->rq_off, qp->cqn_send, qp->cqn_recv, qp->mtt, qp->pg_shift,
               qp->db_rec, qp->use_srq, qp->srqn);
    if (qp->st != 7 && qp->st != 3 && qp->st != 0 && qp->st != 1 &&
        qp->st != 6 && qp->st != 2 && qp->st != 0xb) {
        MLX4_UNIMPL("QP 0x%x service type 0x%x", qpn, qp->st);
    }
    return CMD_STAT_OK;
}

static uint8_t cmd_query_qp(Mlx4State *s, uint64_t out, uint32_t qpn)
{
    Mlx4Qp *qp = mlx4_find_qp(s, qpn);
    uint8_t b[8 + sizeof(Mlx4QpContext)] = { 0 };
    Mlx4QpContext *c = (Mlx4QpContext *)(b + 8);

    if (qp) {
        *c = qp->ctx;
        c->flags = cpu_to_be32((be32_to_cpu(c->flags) & 0x0fffffff) |
                               ((uint32_t)qp->state << 28));
        c->sq_wqe_counter = cpu_to_be16(qp->sq_head);
        c->rq_wqe_counter = cpu_to_be16(qp->rq_head);
    }
    mbox_out(s, out, b, sizeof(b));
    return CMD_STAT_OK;
}

static uint8_t cmd_update_qp(Mlx4State *s, uint64_t in, uint32_t qpn)
{
    Mlx4Qp *qp = mlx4_find_qp(s, qpn);
    uint8_t b[32 + sizeof(Mlx4QpContext)];
    Mlx4QpContext *c = (Mlx4QpContext *)(b + 32);
    uint64_t qp_mask, path_mask;

    if (!qp) {
        return CMD_STAT_BAD_RES_STATE;
    }
    mbox_in(s, in, b, sizeof(b));
    qp_mask = get64(b, 0);
    path_mask = get64(b, 8);
    if (path_mask) {
        qp->ctx.pri_path.fl = c->pri_path.fl;
        qp->ctx.pri_path.vlan_control = c->pri_path.vlan_control;
        qp->ctx.pri_path.fvl_rx = c->pri_path.fvl_rx;
        qp->ctx.pri_path.vlan_index = c->pri_path.vlan_index;
        qp->ctx.pri_path.feup = c->pri_path.feup;
        qp->ctx.pri_path.sched_queue = c->pri_path.sched_queue;
        qp->ctx.pri_path.counter_index = c->pri_path.counter_index;
        memcpy(qp->ctx.pri_path.dmac, c->pri_path.dmac, 6);
    }
    if (qp_mask) {
        qp->ctx.param3 = c->param3;
        qp->ctx.rate_limit_params = c->rate_limit_params;
        qp->ctx.qos_vport = c->qos_vport;
        qp->ctx.params2 = c->params2;
    }
    MLX4_TRACE(s, "UPDATE_QP 0x%x qp_mask 0x%" PRIx64 " path_mask 0x%" PRIx64,
               qpn, qp_mask, path_mask);
    return CMD_STAT_OK;
}

/* ---- flow steering ---- */
static uint8_t cmd_fs_attach(Mlx4State *s, uint64_t in, uint32_t ndw,
                             uint64_t *out)
{
    uint8_t b[MBOX] = { 0 };
    Mlx4Rule *r;
    uint32_t pos;
    uint32_t len = ndw * 4;

    if (len > MBOX || len < sizeof(Mlx4RuleCtrl)) {
        return CMD_STAT_BAD_PARAM;
    }
    mbox_in(s, in, b, len);
    r = g_new0(Mlx4Rule, 1);
    {
        Mlx4RuleCtrl *c = (Mlx4RuleCtrl *)b;
        r->prio = be16_to_cpu(c->prio);
        r->type = c->type;
        r->port = c->port;
        r->qpn = be32_to_cpu(c->qpn) & 0xffffff;
        if (c->type != 0 && c->type != 1 && c->type != 3) {
            MLX4_UNIMPL("flow steering rule type %u (sniffer/mirror)", c->type);
        }
    }
    pos = sizeof(Mlx4RuleCtrl);
    while (pos + 4 <= len) {
        uint8_t size = b[pos];
        uint16_t id = get16(b, pos + 2);

        if (!size) {
            break;
        }
        switch (id) {
        case 0xE001:
            memcpy(&r->eth, b + pos, sizeof(r->eth));
            r->has_eth = true;
            break;
        case 0xE002:
            memcpy(&r->ip, b + pos, sizeof(r->ip));
            r->has_ipv4 = true;
            break;
        case 0xE004:
        case 0xE006:
            memcpy(&r->l4, b + pos, sizeof(r->l4));
            r->has_l4 = true;
            r->l4_proto = id == 0xE004 ? 6 : 17;
            break;
        case 0xE008:
            memcpy(&r->vx, b + pos, sizeof(r->vx));
            r->has_vxlan = true;
            break;
        default:
            MLX4_UNIMPL("flow steering spec id 0x%x", id);
            g_free(r);
            return CMD_STAT_BAD_PARAM;
        }
        pos += size * 4;
    }
    r->reg_id = s->next_reg_id++;
    QTAILQ_INSERT_TAIL(&s->rules, r, next);
    *out = r->reg_id;
    MLX4_TRACE(s,
               "FS_ATTACH id %" PRIu64
               " port %u prio 0x%x type %u qpn 0x%x eth %d ip %d "
               "l4 %d vxlan %d",
               r->reg_id, r->port, r->prio, r->type, r->qpn, r->has_eth,
               r->has_ipv4, r->has_l4, r->has_vxlan);
    return CMD_STAT_OK;
}

static uint8_t cmd_fs_detach(Mlx4State *s, uint64_t reg_id)
{
    Mlx4Rule *r;

    QTAILQ_FOREACH(r, &s->rules, next)
    {
        if (r->reg_id == reg_id) {
            QTAILQ_REMOVE(&s->rules, r, next);
            g_free(r);
            return CMD_STAT_OK;
        }
    }
    return CMD_STAT_BAD_PARAM;
}

/* ---- SET_PORT ---- */
static uint8_t cmd_set_port(Mlx4State *s, uint64_t in, uint32_t in_mod,
                            uint8_t op_mod)
{
    uint8_t b[MBOX];
    uint32_t port = in_mod & 0xff;
    uint32_t sub = (in_mod >> 8) & 0xff;
    Mlx4Port *p;
    int i;

    if (port < 1 || port > MLX4EMU_NUM_PORTS) {
        return CMD_STAT_BAD_PARAM;
    }
    p = &s->port[port - 1];
    if (op_mod == 4) { /* beacon */
        p->beacon = true;
        MLX4_TRACE(s, "SET_PORT beacon port %u", port);
        return CMD_STAT_OK;
    }
    if (op_mod == 0) {
        MLX4_UNIMPL("SET_PORT IB opcode on ETH port %u", port);
        return CMD_STAT_BAD_OP;
    }
    if (op_mod != 1) {
        MLX4_UNIMPL("SET_PORT op_mod %u", op_mod);
        return CMD_STAT_BAD_OP;
    }
    mbox_in(s, in, b, MBOX);
    switch (sub) {
    case 0x0: /* general */
        memcpy(p->general, b, sizeof(p->general));
        if (b[3] & 1) {
            p->mtu = get16(b, 6);
        }
        MLX4_TRACE(s, "SET_PORT general port %u flags 0x%x mtu %u", port, b[3],
                   get16(b, 6));
        return CMD_STAT_OK;
    case 0x1: /* RQP calc */
        p->base_qpn = get32(b, 0) & 0xffffff;
        return CMD_STAT_OK;
    case 0x2: /* MAC table */
        for (i = 0; i < 128; i++) {
            p->mac_table[i] = get64(b, i * 8);
        }
        return CMD_STAT_OK;
    case 0x3: /* VLAN table */
        for (i = 0; i < 128; i++) {
            p->vlan_table[i] = get32(b, i * 4);
        }
        return CMD_STAT_OK;
    case 0x4: /* prio map */
    case 0x5: /* RoCE GID table */
    case 0x8: /* prio2tc */
    case 0x9: /* scheduler */
    case 0xb: /* VXLAN */
    case 0xd: /* RoCE address */
        MLX4_TRACE(s, "SET_PORT port %u sub 0x%x accepted", port, sub);
        return CMD_STAT_OK;
    default:
        MLX4_UNIMPL("SET_PORT ETH sub-opcode 0x%x port %u", sub, port);
        return CMD_STAT_BAD_OP;
    }
}

/* ---- statistics ---- */
static uint8_t cmd_dump_eth_stats(Mlx4State *s, uint64_t out, uint32_t in_mod)
{
    static uint8_t b[0xbac];
    uint32_t port = in_mod & 0xff;
    bool reset = in_mod & 0x100;
    Mlx4PortStats *st;

    if (port < 1 || port > MLX4EMU_NUM_PORTS) {
        return CMD_STAT_BAD_PARAM;
    }
    memset(b, 0, sizeof(b));
    if (in_mod & (1u << 12)) { /* per-priority flow control counters: none */
        mbox_out(s, out, b, 0x400);
        return CMD_STAT_OK;
    }
    if (in_mod & ~0x11ffu) {
        MLX4_UNIMPL("DUMP_ETH_STATS in_mod 0x%x", in_mod);
    }
    st = &s->port[port - 1].st;
    put64(b, 0x540, st->rx_frames);  /* RTOT_novlan */
    put64(b, 0x478, st->rx_bytes);   /* ROCT_novlan */
    put64(b, 0x310, st->rx_bcast);   /* RBCAST_novlan */
    put64(b, 0x358, st->rx_mcast);   /* MCAST_novlan */
    put64(b, 0xb58, st->tx_frames);  /* TTOT_novlan */
    put64(b, 0xa78, st->tx_bytes);   /* TOCT_novlan */
    put64(b, 0x8f8, st->tx_bcast);   /* TBCAST_novlan */
    put64(b, 0x948, st->tx_mcast);   /* TMCAST_novlan */
    put32(b, 0xb98, st->rx_dropped); /* RDROP */
    put32(b, 0xba4, st->rx_frames);  /* RTOTFRMS */
    put32(b, 0xba8, st->tx_dropped); /* TDROP */
    mbox_out(s, out, b, sizeof(b));
    if (reset) {
        memset(st, 0, sizeof(*st));
    }
    return CMD_STAT_OK;
}

/* frames, octets of the basic counter mode (sums of the extended ones) */
static uint64_t dir_frames(const Mlx4CounterDir *d)
{
    return d->uc_frames + d->mc_frames + d->bc_frames;
}

static uint64_t dir_octets(const Mlx4CounterDir *d)
{
    return d->uc_octets + d->mc_octets + d->bc_octets;
}

/* struct mlx4_if_stat_ext, at offset 0x10 of the QUERY_IF_STAT mailbox */
static void if_stat_ext(uint8_t *b, const Mlx4Counter *c)
{
    const uint32_t tx = 0x10 + 80 + 39 * 4; /* after rx and reserved[39] */

    put64(b, 0x10, c->rx.uc_frames);
    put64(b, 0x18, c->rx.uc_octets);
    put64(b, 0x20, c->rx.mc_frames);
    put64(b, 0x28, c->rx.mc_octets);
    put64(b, 0x30, c->rx.bc_frames);
    put64(b, 0x38, c->rx.bc_octets);
    put64(b, 0x40, c->rx_nobuf_frames);
    put64(b, 0x48, c->rx_nobuf_octets);
    /* 0x50, 0x58: rx error frames/octets (the model has no bad frames) */
    put64(b, tx + 0x00, c->tx.uc_frames);
    put64(b, tx + 0x08, c->tx.uc_octets);
    put64(b, tx + 0x10, c->tx.mc_frames);
    put64(b, tx + 0x18, c->tx.mc_octets);
    put64(b, tx + 0x20, c->tx.bc_frames);
    put64(b, tx + 0x28, c->tx.bc_octets);
    put64(b, tx + 0x30, c->tx_dropped_frames);
    put64(b, tx + 0x38, c->tx_dropped_octets);
    put64(b, tx + 0x40, dir_frames(&c->tx)); /* requested frames sent */
    /* tx + 0x48: generated frames sent (none) */
    put64(b, tx + 0x50, c->tx_tso_octets);
}

/*
 * QUERY_IF_STAT: in_mod = counter index | bit 31 (reset after read). The
 * layout follows the mode set with SET_IF_STAT (struct mlx4_counter).
 */
static uint8_t cmd_query_if_stat(Mlx4State *s, uint64_t out, uint32_t in_mod)
{
    uint8_t b[0x10 + 324] = { 0 };
    uint32_t idx = in_mod & 0xffffff;
    Mlx4Counter *c;

    if (idx >= MLX4EMU_MAX_COUNTERS) {
        return CMD_STAT_BAD_INDEX;
    }
    c = &s->counters[idx];
    put8(b, 3, s->if_cnt_mode);
    put32(b, 4, 1); /* num_ifc */
    if (s->if_cnt_mode == 1) {
        if_stat_ext(b, c);
    } else {
        put64(b, 0x10, dir_frames(&c->rx));
        put64(b, 0x18, dir_octets(&c->rx));
        put64(b, 0x20, dir_frames(&c->tx));
        put64(b, 0x28, dir_octets(&c->tx));
    }
    if (out) {
        mbox_out(s, out, b, s->if_cnt_mode == 1 ? sizeof(b) : 0x30);
    }
    if (in_mod & 0x80000000u) {
        memset(c, 0, sizeof(*c));
    }
    return CMD_STAT_OK;
}

/* SET_IF_STAT: in_param selects the counter mode of all counters */
static uint8_t cmd_set_if_stat(Mlx4State *s, uint64_t in_param)
{
    if (in_param > 1) {
        MLX4_UNIMPL("SET_IF_STAT counter mode %" PRIu64, in_param);
        return CMD_STAT_BAD_PARAM;
    }
    s->if_cnt_mode = in_param;
    return CMD_STAT_OK;
}

/* ---- MAD ---- */
static uint8_t cmd_mad_ifc(Mlx4State *s, uint64_t in, uint64_t out,
                           uint32_t in_mod, uint8_t op_mod)
{
    uint8_t mad[256], r[256];
    uint8_t mclass, method;
    uint16_t attr;
    uint32_t attr_mod;
    uint32_t port = in_mod & 0xffff;
    uint8_t *d;

    mbox_in(s, in, mad, sizeof(mad));
    mclass = mad[1];
    method = mad[3];
    attr = get16(mad, 16);
    attr_mod = get32(mad, 20);
    memcpy(r, mad, sizeof(r));
    memset(r + 24, 0, sizeof(r) - 24);
    if (mclass == 0x81) { /* directed route SMP: keep the DR header */
        memcpy(r + 24, mad + 24, 40);
    }
    d = r + 64;
    r[3] = 0x81; /* GetResp */
    put16(r, 4, mclass == 0x81 ? 0x8000 : 0);

    if ((mclass != 0x01 && mclass != 0x81) || method != 0x01) {
        MLX4_UNIMPL("MAD_IFC class 0x%x method 0x%x attr 0x%x", mclass, method,
                    attr);
        return CMD_STAT_BAD_PARAM;
    }
    switch (attr) {
    case 0x0010: /* NodeDescription */
        snprintf((char *)d, 64, "mlx4emu ConnectX-3 Pro");
        break;
    case 0x0011: /* NodeInfo */
        d[0] = 1;
        d[1] = 1;
        d[2] = 1;
        d[3] = MLX4EMU_NUM_PORTS;
        put64(d, 4, node_guid(s));  /* system image GUID */
        put64(d, 12, node_guid(s)); /* node GUID */
        put64(d, 20, node_guid(s) + (port ? port - 1 : 0)); /* port GUID */
        put16(d, 28, 128);                                  /* partition cap */
        put16(d, 30, 0x1007);                               /* device id */
        put32(d, 32, 0x000000b0);                           /* revision */
        put32(d, 36,
              (port ? port : 1) << 24 | 0x0002c9); /* local port, vendor */
        break;
    case 0x0015: { /* PortInfo */
        uint32_t p = attr_mod ? attr_mod : port;
        bool up = p >= 1 && p <= MLX4EMU_NUM_PORTS && mlx4_port_link_up(s, p);
        put64(d, 0, 0xfe80000000000000ull);
        put32(d, 20, 0x02514868);        /* capability mask */
        d[15] = p;                       /* local port num */
        d[16] = 3;                       /* link width enabled */
        d[17] = 3;                       /* link width supported */
        d[18] = 2;                       /* link width active 4x */
        d[19] = 0x10 | (up ? 0x4 : 0x1); /* speed supported | port state */
        d[20 - 20 + 33] = 0;
        d[32] = (5 << 4) | 5; /* neighbour/MTU cap */
        d[33] = 0x5 << 4;
        put16(d, 54, 0);
        break;
    }
    case 0x0016: /* PKeyTable */
        put16(d, 0, 0xffff);
        break;
    case 0x0014: /* GUIDInfo */
        put64(d, 0, node_guid(s) + (port ? port - 1 : 0));
        break;
    case 0x0017: /* SL to VL table */
        break;
    case 0x0018: /* VL arbitration */
        break;
    default:
        MLX4_UNIMPL("MAD_IFC attribute 0x%x (class 0x%x)", attr, mclass);
        return CMD_STAT_BAD_PARAM;
    }
    mbox_out(s, out, r, sizeof(r));
    return CMD_STAT_OK;
}

/* ---- B0 steering (MCG table) ---- */
static uint8_t cmd_read_mcg(Mlx4State *s, uint64_t out, uint32_t idx)
{
    uint32_t sz = 1u << s->log_mc_entry_sz;
    uint8_t *e = g_hash_table_lookup(s->mcgs, GUINT_TO_POINTER(idx));
    uint8_t z[MBOX] = { 0 };

    if (sz > MBOX) {
        return CMD_STAT_BAD_PARAM;
    }
    mbox_out(s, out, e ? e : z, sz);
    return CMD_STAT_OK;
}

static uint8_t cmd_write_mcg(Mlx4State *s, uint64_t in, uint32_t in_mod,
                             uint8_t op_mod)
{
    uint32_t sz = 1u << s->log_mc_entry_sz;
    uint8_t *e;

    if (sz > MBOX) {
        return CMD_STAT_BAD_PARAM;
    }
    e = g_malloc0(MBOX);
    mbox_in(s, in, e, sz);
    if (op_mod ==
        1) { /* promiscuous QP list: in_mod = port << 16 | steer << 1 */
        uint32_t port = (in_mod >> 16) & 0xff, steer = (in_mod >> 1) & 1;
        if (port < 1 || port > MLX4EMU_NUM_PORTS) {
            g_free(e);
            return CMD_STAT_BAD_PARAM;
        }
        g_free(s->port[port - 1].promisc[steer]);
        s->port[port - 1].promisc[steer] = e;
        MLX4_TRACE(s, "WRITE_PROMISC port %u steer %u members %u", port, steer,
                   get32(e, 4) & 0xffffff);
        return CMD_STAT_OK;
    }
    if (op_mod != 0) {
        g_free(e);
        MLX4_UNIMPL("WRITE_MCG op_mod %u", op_mod);
        return CMD_STAT_BAD_OP;
    }
    g_hash_table_replace(s->mcgs, GUINT_TO_POINTER(in_mod), e);
    MLX4_TRACE(s,
               "WRITE_MCG idx 0x%x members %u gid "
               "%02x%02x..%02x:%02x:%02x:%02x:%02x:%02x",
               in_mod, get32(e, 4) & 0xffffff, e[16 + 5], e[16 + 7], e[26],
               e[27], e[28], e[29], e[30], e[31]);
    return CMD_STAT_OK;
}

static uint8_t cmd_mgid_hash(Mlx4State *s, uint64_t in, uint64_t *out)
{
    uint8_t gid[16];
    uint32_t h = 0;
    int i;

    mbox_in(s, in, gid, 16);
    for (i = 0; i < 16; i++) {
        h = h * 31 + gid[i];
    }
    *out = h & ((1u << s->log_mc_hash_sz) - 1);
    return CMD_STAT_OK;
}

/* ---- CONFIG_DEV / port remap ---- */
#define CFG_VXLAN_UDP_DPORT   (1u << 0)
#define CFG_ROCE_V2_UDP_DPORT (1u << 3)
#define CFG_DISABLE_RX_PORT   (1u << 18)

/* CONFIG_DEV set (op_mod 0): update_flags selects the fields that change */
static uint8_t cmd_config_dev_set(Mlx4State *s, const uint8_t *b)
{
    uint32_t upd = get32(b, 0);

    MLX4_TRACE(s, "CONFIG_DEV set update flags 0x%x", upd);
    if (upd & CFG_VXLAN_UDP_DPORT) {
        s->vxlan_port = get16(b, 0x10);
        put16(s->config_dev, 0x10, s->vxlan_port);
    }
    if (upd & CFG_ROCE_V2_UDP_DPORT) {
        put16(s->config_dev, 0x16, get16(b, 0x16));
    }
    if (upd & CFG_DISABLE_RX_PORT) {
        /* roce_flags bit 15: QPs accept packets from either physical port */
        s->rx_port_check_disabled = get32(b, 0x18) & (1u << 15);
        put32(s->config_dev, 0x18, get32(b, 0x18));
    }
    if (upd &
        ~(CFG_VXLAN_UDP_DPORT | CFG_ROCE_V2_UDP_DPORT | CFG_DISABLE_RX_PORT)) {
        MLX4_UNIMPL("CONFIG_DEV set update flags 0x%x", upd);
        return CMD_STAT_BAD_PARAM;
    }
    return CMD_STAT_OK;
}

/* VIRT_PORT_MAP op_mod 1 (VIRT2PHY): map virtual ports 1/2 to physical ports */
static uint8_t cmd_virt_port_map(Mlx4State *s, uint64_t in, uint8_t op_mod)
{
    uint8_t b[8];
    uint32_t p1, p2;

    if (op_mod != 1) {
        MLX4_UNIMPL("VIRT_PORT_MAP op_mod %u", op_mod);
        return CMD_STAT_BAD_OP;
    }
    mbox_in(s, in, b, sizeof(b));
    p1 = get32(b, 0);
    p2 = get32(b, 4);
    if (p1 < 1 || p1 > 2 || p2 < 1 || p2 > 2) {
        return CMD_STAT_BAD_PARAM;
    }
    s->v2p[0] = p1;
    s->v2p[1] = p2;
    MLX4_TRACE(s, "VIRT_PORT_MAP v1->%u v2->%u", p1, p2);
    return CMD_STAT_OK;
}

/* ---- QCN (802.1Qau) ---- */
#define QCN_GET_PARAMS 0
#define QCN_GET_STATS  1
#define QCN_SET_PARAMS 4
#define QCN_ALGO_RP    0 /* 802.1Qau reaction point */
#define QCN_PARAMS_SZ  0x60

/*
 * CONGESTION_CTRL: in_mod = port | prio mask << 8 | algorithm << 16.
 * SET_PARAMS: each bit of modify_enable_high allows the same bit of
 * extended_enable to change; modify_enable_low bits 31..22 select the
 * words rppp_max_rps .. rpg_min_rate (mailbox words 4..13).
 */
static uint8_t cmd_congestion_ctrl(Mlx4State *s, uint64_t in, uint64_t out,
                                   uint32_t in_mod, uint8_t op_mod)
{
    uint32_t port = in_mod & 0xff, prios = (in_mod >> 8) & 0xff,
             algo = in_mod >> 16;
    uint8_t b[QCN_PARAMS_SZ] = { 0 };
    int prio, w;

    if (port < 1 || port > MLX4EMU_NUM_PORTS || !prios || algo != QCN_ALGO_RP) {
        MLX4_UNIMPL("CONGESTION_CTRL op_mod %u in_mod 0x%x", op_mod, in_mod);
        return CMD_STAT_BAD_PARAM;
    }
    switch (op_mod) {
    case QCN_GET_PARAMS:
        prio = ctz32(prios);
        mbox_out(s, out, s->port[port - 1].qcn[prio], QCN_PARAMS_SZ);
        return CMD_STAT_OK;
    case QCN_GET_STATS:
        mbox_out(s, out, b, sizeof(b)); /* no congestion notifications seen */
        return CMD_STAT_OK;
    case QCN_SET_PARAMS:
        mbox_in(s, in, b, sizeof(b));
        if (get32(b, 0) & ~0xc0400000u || get32(b, 4) & ~0xffc00000u) {
            MLX4_UNIMPL("CONGESTION_CTRL set modify_enable 0x%x/0x%x",
                        get32(b, 0), get32(b, 4));
        }
        for (prio = 0; prio < 8; prio++) {
            uint8_t *p = s->port[port - 1].qcn[prio];
            uint32_t hi = get32(b, 0), ext;
            if (!(prios & (1u << prio))) {
                continue;
            }
            ext = (get32(p, 12) & ~hi) | (get32(b, 12) & hi);
            put32(p, 12, ext);
            for (w = 0; w < 10; w++) {
                if (get32(b, 4) & (1u << (31 - w))) {
                    put32(p, 16 + 4 * w, get32(b, 16 + 4 * w));
                }
            }
        }
        MLX4_TRACE(s, "CONGESTION_CTRL set port %u prios 0x%x", port, prios);
        return CMD_STAT_OK;
    }
    MLX4_UNIMPL("CONGESTION_CTRL op_mod %u", op_mod);
    return CMD_STAT_BAD_OP;
}

/* ---- dispatcher ---- */
uint8_t mlx4_exec_cmd(Mlx4State *s, uint16_t op, uint8_t op_mod,
                      uint64_t in_param, uint64_t *out_param, uint32_t in_mod)
{
    uint64_t out = *out_param;

    uint8_t slave = 0;

    if (!s->running && op != OP_QUERY_FW && op != OP_MAP_FA &&
        op != OP_RUN_FW && op != OP_UNMAP_FA) {
        MLX4_WARN("command 0x%x before RUN_FW", op);
    }
    /*
     * Commands the PF issues for a VF carry the VF's function in the low
     * in_param byte.
     */
    if (op == OP_SW2HW_EQ || op == OP_HW2SW_EQ || op == OP_QUERY_EQ ||
        op == OP_SW2HW_MPT || op == OP_SW2HW_CQ || op == OP_SW2HW_SRQ ||
        op == OP_RST2INIT_QP) {
        slave = in_param & 0xff;
        in_param &= ~0xffull;
    }
    switch (op) {
    case OP_QUERY_FW:
        return cmd_query_fw(s, out);
    case OP_MAP_FA:
        return cmd_map(s, op, in_param, in_mod);
    case OP_UNMAP_FA:
        s->running = false;
        return CMD_STAT_OK;
    case OP_RUN_FW:
        s->running = true;
        return CMD_STAT_OK;
    case OP_MOD_STAT_CFG:
        if (op_mod == 0) {
            return CMD_STAT_OK;
        }
        if (op_mod == 2) {
            uint8_t b[0x100] = { 0 };
            uint32_t port = (in_mod >> 8) & 0xff;
            uint64_t guid = node_guid(s) + port - 1;
            put32(b, 0x14, guid >> 32);
            put32(b, 0x1c, (uint32_t)guid);
            mbox_out(s, out, b, sizeof(b));
            return CMD_STAT_OK;
        }
        MLX4_UNIMPL("MOD_STAT_CFG op_mod %u in_mod 0x%x", op_mod, in_mod);
        return CMD_STAT_BAD_OP;
    case OP_QUERY_DEV_CAP:
        return cmd_query_dev_cap(s, out);
    case OP_QUERY_PORT:
        return cmd_query_port(s, in_mod & 0xff, out);
    case OP_SET_ICM_SIZE:
        s->icm_size = in_param;
        s->aux_pages = (in_param / 4096 + 4095) / 4096 + 1;
        *out_param = s->aux_pages;
        return CMD_STAT_OK;
    case OP_MAP_ICM_AUX:
        return cmd_map(s, op, in_param, in_mod);
    case OP_UNMAP_ICM_AUX:
        return CMD_STAT_OK;
    case OP_MAP_ICM:
        return cmd_map(s, op, in_param, in_mod);
    case OP_UNMAP_ICM: {
        uint64_t i;
        for (i = 0; i < in_mod; i++) {
            g_hash_table_remove(s->icm, GUINT_TO_POINTER((in_param >> 12) + i));
        }
        return CMD_STAT_OK;
    }
    case OP_INIT_HCA:
        return cmd_init_hca(s, in_param);
    case OP_CLOSE_HCA:
        s->hca_init = false;
        return CMD_STAT_OK;
    case OP_QUERY_HCA:
        return cmd_query_hca(s, out);
    case OP_QUERY_ADAPTER:
        return cmd_query_adapter(s, out);
    case OP_CONFIG_DEV:
        if (op_mod == 1) {
            mbox_out(s, out, s->config_dev, 0x100);
            return CMD_STAT_OK;
        }
        if (op_mod == 0) {
            uint8_t b[0x100];
            mbox_in(s, in_param, b, sizeof(b));
            return cmd_config_dev_set(s, b);
        }
        MLX4_UNIMPL("CONFIG_DEV op_mod %u", op_mod);
        return CMD_STAT_BAD_OP;
    case OP_NOP:
        return CMD_STAT_OK;
    case OP_SW2HW_EQ: {
        uint8_t st = cmd_sw2hw_eq(s, in_param, in_mod);
        if (st == CMD_STAT_OK) {
            s->eq[in_mod].func = slave;
        }
        return st;
    }
    case OP_HW2SW_EQ:
        return cmd_hw2sw_eq(s, out, in_mod);
    case OP_MAP_EQ:
        return cmd_map_eq(s, in_param, in_mod);
    case OP_SW2HW_CQ:
        return cmd_sw2hw_cq(s, in_param, in_mod, op_mod);
    case OP_HW2SW_CQ:
        return cmd_hw2sw_cq(s, out, in_mod);
    case OP_MODIFY_CQ:
        return cmd_modify_cq(s, in_param, in_mod, op_mod);
    case OP_QUERY_CQ: {
        Mlx4Cq *cq = mlx4_find_cq(s, in_mod);
        Mlx4CqContext c;
        if (!cq) {
            return CMD_STAT_BAD_RES_STATE;
        }
        c = cq->ctx;
        c.producer_index = cpu_to_be32(cq->prod);
        c.consumer_index = cpu_to_be32(cq->ci);
        mbox_out(s, out, &c, sizeof(c));
        return CMD_STAT_OK;
    }
    case OP_SW2HW_SRQ:
        return cmd_sw2hw_srq(s, in_param, in_mod);
    case OP_HW2SW_SRQ: {
        Mlx4Srq *q =
            g_hash_table_lookup(s->srqs, GUINT_TO_POINTER(in_mod & 0xffffff));
        if (!q) {
            return CMD_STAT_BAD_RES_STATE;
        }
        if (out) {
            mbox_out(s, out, &q->ctx, sizeof(q->ctx));
        }
        g_hash_table_remove(s->srqs, GUINT_TO_POINTER(in_mod & 0xffffff));
        return CMD_STAT_OK;
    }
    case OP_QUERY_SRQ: {
        Mlx4Srq *q =
            g_hash_table_lookup(s->srqs, GUINT_TO_POINTER(in_mod & 0xffffff));
        if (!q) {
            return CMD_STAT_BAD_RES_STATE;
        }
        mbox_out(s, out, &q->ctx, sizeof(q->ctx));
        return CMD_STAT_OK;
    }
    case OP_ARM_SRQ: {
        Mlx4Srq *q =
            g_hash_table_lookup(s->srqs, GUINT_TO_POINTER(in_mod & 0xffffff));
        if (!q) {
            return CMD_STAT_BAD_RES_STATE;
        }
        q->ctx.limit_watermark = cpu_to_be16(in_param);
        return CMD_STAT_OK;
    }
    case OP_SW2HW_MPT:
        return cmd_sw2hw_mpt(s, in_param, in_mod);
    case OP_HW2SW_MPT:
        return cmd_hw2sw_mpt(s, op_mod ? 0 : out, in_mod);
    case OP_QUERY_MPT: {
        Mlx4Mpt *m = g_hash_table_lookup(s->mpts, GUINT_TO_POINTER(in_mod));
        if (!m) {
            return CMD_STAT_BAD_RES_STATE;
        }
        mbox_out(s, out, &m->e, sizeof(m->e));
        return CMD_STAT_OK;
    }
    case OP_WRITE_MTT:
        return cmd_write_mtt(s, in_param, in_mod);
    case OP_SYNC_TPT:
        return CMD_STAT_OK;
    case OP_RST2INIT_QP:
    case OP_INIT2RTR_QP:
    case OP_RTR2RTS_QP:
    case OP_RTS2RTS_QP:
    case OP_SQERR2RTS_QP:
    case OP_2ERR_QP:
    case OP_RTS2SQD_QP:
    case OP_SQD2RTS_QP:
    case OP_2RST_QP:
    case OP_INIT2INIT_QP:
    case OP_SQD2SQD_QP:
        return cmd_qp_modify(s, op, op_mod, in_param, in_mod);
    case OP_QUERY_QP:
        return cmd_query_qp(s, out, in_mod);
    case OP_UPDATE_QP:
        return cmd_update_qp(s, in_param, in_mod);
    case OP_CONF_SPECIAL_QP:
        return CMD_STAT_OK;
    case OP_MAD_IFC:
        return cmd_mad_ifc(s, in_param, out, in_mod, op_mod);
    case OP_INIT_PORT: {
        uint32_t port = in_mod & 0xff;
        if (port < 1 || port > MLX4EMU_NUM_PORTS) {
            return CMD_STAT_BAD_PARAM;
        }
        s->port[port - 1].init = true;
        s->port[port - 1].reported_up = false;
        /* the link comes up asynchronously, like after link training */
        timer_mod(s->link_timer, qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL) + 50);
        return CMD_STAT_OK;
    }
    case OP_CLOSE_PORT: {
        uint32_t port = in_mod & 0xff;
        if (port < 1 || port > MLX4EMU_NUM_PORTS) {
            return CMD_STAT_BAD_PARAM;
        }
        s->port[port - 1].init = false;
        s->port[port - 1].reported_up = false;
        return CMD_STAT_OK;
    }
    case OP_SET_PORT:
        return cmd_set_port(s, in_param, in_mod, op_mod);
    case OP_FS_ATTACH:
        return cmd_fs_attach(s, in_param, in_mod, out_param);
    case OP_FS_DETACH:
        return cmd_fs_detach(s, in_param);
    case OP_DUMP_ETH_STATS:
        return cmd_dump_eth_stats(s, out, in_mod);
    case OP_QUERY_IF_STAT:
        return cmd_query_if_stat(s, out, in_mod);
    case OP_SET_IF_STAT:
        return cmd_set_if_stat(s, in_param);
    case OP_SET_VLAN_FLTR:
        return CMD_STAT_OK;
    case OP_SET_MCAST_FLTR: {
        uint32_t port = in_mod & 0xff;
        Mlx4Port *p;
        if (port < 1 || port > MLX4EMU_NUM_PORTS) {
            return CMD_STAT_BAD_PARAM;
        }
        p = &s->port[port - 1];
        MLX4_TRACE(s, "SET_MCAST_FLTR port %u op_mod %u param 0x%" PRIx64, port,
                   op_mod, in_param);
        switch (op_mod) {
        case 0: /* config: add mac, bit 63 clears the list first */
            if (in_param >> 63) {
                p->n_mcf = 0;
            }
            if (p->n_mcf < 128) {
                p->mcf[p->n_mcf++] = in_param & 0xffffffffffffull;
            }
            return CMD_STAT_OK;
        case 1:
            p->mcf_enabled = false;
            return CMD_STAT_OK;
        case 2:
            p->mcf_enabled = true;
            return CMD_STAT_OK;
        }
        MLX4_UNIMPL("SET_MCAST_FLTR op_mod %u", op_mod);
        return CMD_STAT_BAD_OP;
    }
    case OP_CONGESTION_CTRL:
        return cmd_congestion_ctrl(s, in_param, out, in_mod, op_mod);
    case OP_VIRT_PORT_MAP:
        return cmd_virt_port_map(s, in_param, op_mod);
    case OP_SET_NODE: {
        /* SET_NODE: 64-byte node description for IB traps; not used */
        uint8_t nd[64];
        mbox_in(s, in_param, nd, sizeof(nd));
        MLX4_TRACE(s, "SET_NODE in_mod %u desc '%.64s'", in_mod, (char *)nd);
        return CMD_STAT_OK;
    }
    case OP_READ_MCG:
        return cmd_read_mcg(s, out, in_mod);
    case OP_WRITE_MCG:
        return cmd_write_mcg(s, in_param, in_mod, op_mod);
    case OP_MGID_HASH:
        return cmd_mgid_hash(s, in_param, out_param);
    case OP_QUERY_FUNC:
        return mlx4_cmd_query_func(s, out, in_mod);
    case OP_ARM_COMM_CHANNEL:
        return mlx4_cmd_arm_comm_channel(s);
    case OP_ACCESS_MEM:
        return mlx4_cmd_access_mem(s, in_param, *out_param, in_mod);
    case OP_GEN_EQE:
        return mlx4_cmd_gen_eqe(s, in_param, in_mod);
    case OP_INFORM_FLR_DONE:
        return mlx4_cmd_inform_flr_done(s, in_mod);
    case OP_DIAG_RPRT: {
        uint8_t b[MBOX] = { 0 };
        mbox_out(s, out, b, sizeof(b));
        return CMD_STAT_OK;
    }
    default:
        MLX4_UNIMPL(
            "command opcode 0x%x op_mod %u in_mod 0x%x in_param 0x%" PRIx64, op,
            op_mod, in_mod, in_param);
        return CMD_STAT_BAD_OP;
    }
}
