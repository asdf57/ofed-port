/*
 * mlx4emu: QEMU model of a Mellanox ConnectX-3 Pro (15b3:1007), 2 Ethernet
 * ports.
 * Firmware/command layouts are derived from the Linux mlx4 driver
 * (drivers/net/ethernet/mellanox/mlx4, include/linux/mlx4). All device
 * structures are big endian.
 */
#ifndef MLX4EMU_H
#define MLX4EMU_H

#include "qemu/osdep.h"
#include "hw/pci/pci_device.h"
#include "net/net.h"
#include "qemu/timer.h"

#define TYPE_MLX4EMU    "mlx4-cx3pro"
#define TYPE_MLX4EMU_VF "mlx4-cx3pro-vf"

#define MLX4EMU_BAR0_SIZE    (1 << 20)
#define MLX4EMU_BAR2_SIZE    (8 << 20)
#define MLX4EMU_HCR_BASE     0x80680
#define MLX4EMU_HCR_SIZE     0x1c
#define MLX4EMU_OWNER_REG    0x8069c
#define MLX4EMU_RESET_BASE   0xf0000
#define MLX4EMU_SEM_OFF      0x3fc
#define MLX4EMU_RESET_OFF    0x10
#define MLX4EMU_CLR_INT_BASE 0xf0058
#define MLX4EMU_CATAS_BASE   0x1f020
#define MLX4EMU_CATAS_SIZE   0x10 /* dwords */
#define MLX4EMU_CLOCK_BASE   0x1f100
#define MLX4EMU_MSIX_TABLE   0x7c000
#define MLX4EMU_MSIX_PBA     0x7e000
#define MLX4EMU_MSIX_VECS    128
#define MLX4EMU_COMM_BASE                                                      \
    0x60000 /* in BAR0: comm channel words of every function */
#define MLX4EMU_MAX_FUNCS     8   /* PF + up to 7 VFs (no ARI) */
#define MLX4EMU_COMM_SLOTS    128 /* comm channel slots the driver clears */
#define TYPE_MLX4EMU_VF       "mlx4-cx3pro-vf"
#define MLX4EMU_FW_PAGES      64
#define MLX4EMU_NUM_PORTS     2
#define MLX4EMU_MAX_EQS       512
#define MLX4EMU_NUM_SYS_EQS   66
#define MLX4EMU_MAX_COUNTERS  256
#define MLX4EMU_HCA_CLOCK_MHZ 427

/* HCR */
#define HCR_GO_BIT (1u << 23)
#define HCR_E_BIT  (1u << 22)
#define HCR_T_BIT  (1u << 21)

/* command status */
enum {
    CMD_STAT_OK = 0x00,
    CMD_STAT_INTERNAL_ERR = 0x01,
    CMD_STAT_BAD_OP = 0x02,
    CMD_STAT_BAD_PARAM = 0x03,
    CMD_STAT_BAD_SYS_STATE = 0x04,
    CMD_STAT_BAD_RESOURCE = 0x05,
    CMD_STAT_RESOURCE_BUSY = 0x06,
    CMD_STAT_EXCEED_LIM = 0x08,
    CMD_STAT_BAD_RES_STATE = 0x09,
    CMD_STAT_BAD_INDEX = 0x0a,
    CMD_STAT_BAD_QP_STATE = 0x10,
    CMD_STAT_BAD_SIZE = 0x40,
};

/* event types */
enum {
    EV_COMP = 0x00,
    EV_PATH_MIG = 0x01,
    EV_COMM_EST = 0x02,
    EV_SQ_DRAINED = 0x03,
    EV_CQ_ERROR = 0x04,
    EV_WQ_CATAS = 0x05,
    EV_LOCAL_CATAS = 0x08,
    EV_PORT_CHANGE = 0x09,
    EV_CMD = 0x0a,
    EV_EQ_OVERFLOW = 0x0f,
    EV_COMM_CHANNEL = 0x18,
    EV_OP_REQUIRED = 0x1a,
    EV_FLR = 0x1c,
    EV_PORT_MNG_CHG = 0x1d,
};
#define PORT_CHANGE_DOWN   1
#define PORT_CHANGE_ACTIVE 4

/* ---- device structures (copied from the driver headers) ---- */
typedef struct QEMU_PACKED Mlx4Eqe {
    uint8_t reserved1;
    uint8_t type;
    uint8_t reserved2;
    uint8_t subtype;
    uint32_t raw[6];
    uint8_t slave_id;
    uint8_t reserved3[2];
    uint8_t owner;
} Mlx4Eqe;

typedef struct Mlx4EqContext {
    uint32_t flags;
    uint16_t reserved1[3];
    uint16_t page_offset;
    uint8_t log_eq_size;
    uint8_t reserved2[4];
    uint8_t eq_period;
    uint8_t reserved3;
    uint8_t eq_max_count;
    uint8_t reserved4[3];
    uint8_t intr;
    uint8_t log_page_size;
    uint8_t reserved5[2];
    uint8_t mtt_base_addr_h;
    uint32_t mtt_base_addr_l;
    uint32_t reserved6[2];
    uint32_t consumer_index;
    uint32_t producer_index;
    uint32_t reserved7[4];
} Mlx4EqContext;

typedef struct Mlx4CqContext {
    uint32_t flags;
    uint16_t reserved1[3];
    uint16_t page_offset;
    uint32_t logsize_usrpage;
    uint16_t cq_period;
    uint16_t cq_max_count;
    uint8_t reserved2[3];
    uint8_t comp_eqn;
    uint8_t log_page_size;
    uint8_t reserved3[2];
    uint8_t mtt_base_addr_h;
    uint32_t mtt_base_addr_l;
    uint32_t last_notified_index;
    uint32_t solicit_producer_index;
    uint32_t consumer_index;
    uint32_t producer_index;
    uint32_t reserved4[2];
    uint64_t db_rec_addr;
} Mlx4CqContext;

typedef struct Mlx4SrqContext {
    uint32_t state_logsize_srqn;
    uint8_t logstride;
    uint8_t reserved1;
    uint16_t xrcd;
    uint32_t pg_offset_cqn;
    uint32_t reserved2;
    uint8_t log_page_size;
    uint8_t reserved3[2];
    uint8_t mtt_base_addr_h;
    uint32_t mtt_base_addr_l;
    uint32_t pd;
    uint16_t limit_watermark;
    uint16_t wqe_cnt;
    uint16_t reserved4;
    uint16_t wqe_counter;
    uint32_t reserved5;
    uint64_t db_rec_addr;
} Mlx4SrqContext;

typedef struct Mlx4QpPath {
    uint8_t fl;
    uint8_t vlan_control;
    uint8_t disable_pkey_check;
    uint8_t pkey_index;
    uint8_t counter_index;
    uint8_t grh_mylmc;
    uint16_t rlid;
    uint8_t ackto;
    uint8_t mgid_index;
    uint8_t static_rate;
    uint8_t hop_limit;
    uint32_t tclass_flowlabel;
    uint8_t rgid[16];
    uint8_t sched_queue;
    uint8_t vlan_index;
    uint8_t feup;
    uint8_t fvl_rx;
    uint8_t reserved4[2];
    uint8_t dmac[6];
} Mlx4QpPath;

typedef struct Mlx4QpContext {
    uint32_t flags;
    uint32_t pd;
    uint8_t mtu_msgmax;
    uint8_t rq_size_stride;
    uint8_t sq_size_stride;
    uint8_t rlkey_roce_mode;
    uint32_t usr_page;
    uint32_t local_qpn;
    uint32_t remote_qpn;
    Mlx4QpPath pri_path;
    Mlx4QpPath alt_path;
    uint32_t params1;
    uint32_t reserved1;
    uint32_t next_send_psn;
    uint32_t cqn_send;
    uint16_t roce_entropy;
    uint16_t reserved2[3];
    uint32_t last_acked_psn;
    uint32_t ssn;
    uint32_t params2;
    uint32_t rnr_nextrecvpsn;
    uint32_t xrcd;
    uint32_t cqn_recv;
    uint64_t db_rec_addr;
    uint32_t qkey;
    uint32_t srqn;
    uint32_t msn;
    uint16_t rq_wqe_counter;
    uint16_t sq_wqe_counter;
    uint32_t reserved3;
    uint16_t rate_limit_params;
    uint8_t reserved4;
    uint8_t qos_vport;
    uint32_t param3;
    uint32_t nummmcpeers_basemkey;
    uint8_t log_page_size;
    uint8_t reserved5[2];
    uint8_t mtt_base_addr_h;
    uint32_t mtt_base_addr_l;
    uint32_t reserved6[10];
} Mlx4QpContext;

typedef struct Mlx4RssContext {
    uint32_t base_qpn;
    uint32_t default_qpn;
    uint16_t reserved;
    uint8_t hash_fn;
    uint8_t flags;
    uint32_t rss_key[10];
    uint32_t base_qpn_udp;
} Mlx4RssContext;

typedef struct QEMU_PACKED Mlx4MptEntry {
    uint32_t flags;
    uint32_t qpn;
    uint32_t key;
    uint32_t pd_flags;
    uint64_t start;
    uint64_t length;
    uint32_t lkey;
    uint32_t win_cnt;
    uint8_t reserved1[3];
    uint8_t mtt_rep;
    uint64_t mtt_addr;
    uint32_t mtt_sz;
    uint32_t entity_size;
    uint32_t first_byte_offset;
} Mlx4MptEntry;

typedef struct Mlx4Cqe {
    uint32_t vlan_my_qpn;
    uint32_t immed_rss_invalid;
    uint32_t g_mlpath_rqpn;
    uint16_t sl_vid;
    uint16_t rlid;
    uint16_t status;
    uint8_t ipv6_ext_mask;
    uint8_t badfcs_enc;
    uint32_t byte_cnt;
    uint16_t wqe_index;
    uint16_t checksum;
    uint8_t reserved[3];
    uint8_t owner_sr_opcode;
} Mlx4Cqe;

typedef struct Mlx4WqeCtrl {
    uint32_t owner_opcode;
    uint16_t vlan_tag;
    uint8_t ins_vlan;
    uint8_t fence_size;
    uint32_t srcrb_flags;
    uint32_t imm;
} Mlx4WqeCtrl;

typedef struct Mlx4DataSeg {
    uint32_t byte_count;
    uint32_t lkey;
    uint64_t addr;
} Mlx4DataSeg;

typedef struct Mlx4RuleCtrl {
    uint16_t prio;
    uint8_t type;
    uint8_t flags;
    uint8_t rsvd1;
    uint8_t funcid;
    uint8_t vep;
    uint8_t port;
    uint32_t qpn;
    uint32_t rsvd2;
} Mlx4RuleCtrl;

typedef struct QEMU_PACKED Mlx4RuleEth {
    uint8_t size;
    uint8_t rsvd;
    uint16_t id;
    uint8_t rsvd1[6];
    uint8_t dst_mac[6];
    uint16_t rsvd2;
    uint8_t dst_mac_msk[6];
    uint16_t rsvd3;
    uint8_t src_mac[6];
    uint16_t rsvd4;
    uint8_t src_mac_msk[6];
    uint8_t rsvd5;
    uint8_t ether_type_enable;
    uint16_t ether_type;
    uint16_t vlan_tag_msk;
    uint16_t vlan_tag;
} Mlx4RuleEth;

typedef struct QEMU_PACKED Mlx4RuleTcpUdp {
    uint8_t size;
    uint8_t rsvd;
    uint16_t id;
    uint16_t rsvd1[3];
    uint16_t dst_port;
    uint16_t rsvd2;
    uint16_t dst_port_msk;
    uint16_t rsvd3;
    uint16_t src_port;
    uint16_t rsvd4;
    uint16_t src_port_msk;
} Mlx4RuleTcpUdp;

typedef struct QEMU_PACKED Mlx4RuleIpv4 {
    uint8_t size;
    uint8_t rsvd;
    uint16_t id;
    uint32_t rsvd1;
    uint32_t dst_ip;
    uint32_t dst_ip_msk;
    uint32_t src_ip;
    uint32_t src_ip_msk;
} Mlx4RuleIpv4;

typedef struct QEMU_PACKED Mlx4RuleVxlan {
    uint8_t size;
    uint8_t rsvd;
    uint16_t id;
    uint32_t rsvd1;
    uint32_t vni;
    uint32_t vni_mask;
} Mlx4RuleVxlan;

/* ---- emulator state ---- */
typedef struct Mlx4Eq {
    bool valid, armed;
    uint8_t func; /* owning function: 0 = PF, n = VF n-1 */
    uint32_t log_size;
    uint8_t intr;
    uint8_t pg_shift;
    uint64_t mtt; /* byte offset into MTT table */
    uint32_t page_offset;
    uint32_t prod;
    uint32_t ci;
    uint32_t flags;
} Mlx4Eq;

typedef struct Mlx4Cq {
    uint32_t cqn;
    bool armed;
    uint32_t log_size;
    uint32_t eqn;
    uint8_t pg_shift;
    uint64_t mtt;
    uint32_t page_offset;
    uint32_t prod;
    uint32_t ci;
    uint64_t db_rec;
    Mlx4CqContext ctx;
} Mlx4Cq;

typedef struct Mlx4Srq {
    uint32_t srqn;
    Mlx4SrqContext ctx;
} Mlx4Srq;

typedef struct Mlx4Mpt {
    uint32_t index;
    Mlx4MptEntry e;
} Mlx4Mpt;

typedef struct Mlx4Qp {
    uint32_t qpn;
    int state;
    uint32_t optpar;
    Mlx4QpContext ctx;
    /* derived */
    uint8_t st;
    bool rss;
    int port; /* 1-based, from sched_queue */
    uint32_t sq_size, sq_stride, sq_off;
    uint32_t rq_size, rq_stride, rq_off;
    uint8_t pg_shift;
    uint64_t mtt;
    uint32_t sq_head; /* next WQE (in sq stride units) the HW will execute */
    uint32_t rq_head; /* next RQ WQE the HW will consume */
    uint32_t cqn_send, cqn_recv;
    uint32_t srqn;
    bool use_srq;
    uint64_t db_rec;
} Mlx4Qp;

typedef struct Mlx4Rule {
    uint64_t reg_id;
    uint16_t prio;
    uint8_t type;
    uint8_t port;
    uint32_t qpn;
    bool has_eth, has_ipv4, has_l4, has_vxlan;
    uint8_t l4_proto; /* 6 tcp, 17 udp */
    Mlx4RuleEth eth;
    Mlx4RuleIpv4 ip;
    Mlx4RuleTcpUdp l4;
    Mlx4RuleVxlan vx;
    QTAILQ_ENTRY(Mlx4Rule) next;
} Mlx4Rule;

/* frames and octets by destination address type, one direction */
typedef struct Mlx4CounterDir {
    uint64_t uc_frames, uc_octets;
    uint64_t mc_frames, mc_octets;
    uint64_t bc_frames, bc_octets;
} Mlx4CounterDir;

/* an interface counter (QUERY_IF_STAT), basic and extended mode */
typedef struct Mlx4Counter {
    Mlx4CounterDir rx, tx;
    uint64_t rx_nobuf_frames, rx_nobuf_octets;
    uint64_t tx_dropped_frames, tx_dropped_octets;
    uint64_t tx_tso_octets;
} Mlx4Counter;

typedef struct Mlx4PortStats {
    uint64_t rx_frames, rx_bytes, tx_frames, tx_bytes;
    uint64_t rx_bcast, rx_mcast, tx_bcast, tx_mcast;
    uint64_t rx_dropped, rx_nobuf, tx_dropped;
} Mlx4PortStats;

struct Mlx4State;

typedef struct Mlx4Port {
    struct Mlx4State *s;
    int num; /* 1 or 2 */
    NICState *nic;
    NICConf conf;
    bool init;        /* INIT_PORT done */
    bool reported_up; /* last link state reported with a PORT_CHANGE event */
    uint16_t mtu;
    uint64_t mac_table[128];
    uint32_t vlan_table[128];
    uint8_t general[0x40];
    Mlx4PortStats st;
    uint32_t base_qpn; /* from SET_PORT RQP_CALC */
    bool beacon;
    uint8_t *promisc[2]; /* B0 steering: promiscuous QP lists (MC, UC) */
    bool mcf_enabled;    /* multicast filter */
    int n_mcf;
    uint64_t mcf[128];
    uint8_t qcn[8][0x60]; /* CONGESTION_CTRL parameters per priority */
} Mlx4Port;

typedef struct Mlx4State {
    PCIDevice parent_obj;
    MemoryRegion bar0, regs, bar2;
    Mlx4Port port[MLX4EMU_NUM_PORTS];
    NICConf conf1; /* holds the netdev1 property */

    /* HCR */
    uint32_t hcr[7];
    uint32_t hcr_status; /* value read back at +0x18 */
    bool running;        /* RUN_FW done */
    bool hca_init;       /* INIT_HCA done */

    /* ICM: virt page (4K) -> phys page */
    GHashTable *icm;
    uint64_t icm_size, aux_pages;

    /* INIT_HCA */
    uint8_t init_hca[0x200];
    uint64_t qpc_base, srqc_base, cqc_base, altc_base, auxc_base, eqc_base,
        rdmarc_base;
    uint64_t dmpt_base, mtt_base, cmpt_base, mc_base;
    uint8_t log_num_qps, log_num_srqs, log_num_cqs, log_num_eqs, log_mpt_sz,
        log_uar_sz, uar_page_sz;
    uint8_t log_mc_entry_sz, log_mc_table_sz, log_mc_hash_sz;
    uint32_t eqe_size, eqe_off, cqe_size, cqe_off;
    bool dmfs;

    Mlx4Eq eq[MLX4EMU_MAX_EQS];
    int event_eq[64]; /* event type -> eqn (-1 unmapped) */
    GHashTable *cqs, *qps, *srqs, *mpts, *mcgs;
    QTAILQ_HEAD(, Mlx4Rule) rules;
    uint64_t next_reg_id;
    Mlx4Counter counters[MLX4EMU_MAX_COUNTERS];
    uint8_t config_dev[0x100];
    uint16_t vxlan_port;
    uint8_t if_cnt_mode; /* SET_IF_STAT: 0 basic, 1 extended counters */
    /* last port pair reported by tx_inner_csum_untunneled() */
    uint16_t last_untunneled_dport, last_untunneled_vxlan_port;
    uint8_t mod_stat_cfg[0x100];
    bool trace;
    bool trace_pkt; /* MLX4EMU_TRACE=2: also trace every packet */
    uint64_t clock_base_ns;
    uint32_t catas[MLX4EMU_CATAS_SIZE];
    QEMUTimer *link_timer;
    uint8_t mac_base[6];
    uint32_t num_vfs_prop;
    uint32_t owner;
    struct {
        uint32_t slave_write;
        uint32_t slave_read;
    } comm[MLX4EMU_COMM_SLOTS]; /* PF/VF communication channel */
    uint32_t comm_pending;      /* slaves that wrote since the last event */
    bool comm_armed;            /* ARM_COMM_CHANNEL received */
    bool comm_online;           /* the PF runs the comm channel */
    uint8_t v2p[2]; /* VIRT_PORT_MAP: physical port of virtual port 1/2 */
    bool rx_port_check_disabled; /* CONFIG_DEV DISABLE_RX_PORT */
} Mlx4State;

#define MLX4EMU(obj) OBJECT_CHECK(Mlx4State, (obj), TYPE_MLX4EMU)

/* logging */
#define MLX4_UNIMPL(fmt, ...)                                                  \
    fprintf(stderr, "MLX4EMU-UNIMPL: " fmt "\n", ##__VA_ARGS__)
#define MLX4_TRACE(s, fmt, ...)                                                \
    do {                                                                       \
        if ((s)->trace)                                                        \
            fprintf(stderr, "MLX4EMU-TRACE: " fmt "\n", ##__VA_ARGS__);        \
    } while (0)
#define MLX4_TRACE_PKT(s, fmt, ...)                                            \
    do {                                                                       \
        if ((s)->trace_pkt)                                                    \
            fprintf(stderr, "MLX4EMU-TRACE: " fmt "\n", ##__VA_ARGS__);        \
    } while (0)
#define MLX4_WARN(fmt, ...)                                                    \
    fprintf(stderr, "MLX4EMU-WARN: " fmt "\n", ##__VA_ARGS__)

/* big endian field helpers on raw buffers */
static inline uint8_t get8(const void *b, int off)
{
    return ((const uint8_t *)b)[off];
}
static inline uint16_t get16(const void *b, int off)
{
    return lduw_be_p((const uint8_t *)b + off);
}
static inline uint32_t get32(const void *b, int off)
{
    return ldl_be_p((const uint8_t *)b + off);
}
static inline uint64_t get64(const void *b, int off)
{
    return ldq_be_p((const uint8_t *)b + off);
}
static inline void put8(void *b, int off, uint8_t v)
{
    ((uint8_t *)b)[off] = v;
}
static inline void put16(void *b, int off, uint16_t v)
{
    stw_be_p((uint8_t *)b + off, v);
}
static inline void put32(void *b, int off, uint32_t v)
{
    stl_be_p((uint8_t *)b + off, v);
}
static inline void put64(void *b, int off, uint64_t v)
{
    stq_be_p((uint8_t *)b + off, v);
}

/* mlx4emu.c */
/* SR-IOV (mlx4emu_sriov.c) */
void mlx4_func_irq(Mlx4State *s, int func, int vector);
uint8_t mlx4_cmd_arm_comm_channel(Mlx4State *s);
uint8_t mlx4_cmd_access_mem(Mlx4State *s, uint64_t src, uint64_t dst,
                            uint32_t size);
uint8_t mlx4_cmd_gen_eqe(Mlx4State *s, uint64_t in, uint32_t in_mod);
uint8_t mlx4_cmd_query_func(Mlx4State *s, uint64_t out, uint32_t slave);
uint8_t mlx4_cmd_inform_flr_done(Mlx4State *s, uint32_t slave);
uint32_t mlx4_comm_pf_read(Mlx4State *s, hwaddr off);
void mlx4_comm_pf_write(Mlx4State *s, hwaddr off, uint32_t val);
void mlx4_comm_reset(Mlx4State *s);
bool mlx4_sriov_pf_init(Mlx4State *s, Error **errp);
void mlx4_sriov_pf_exit(Mlx4State *s);
/* UAR page accesses shared by the PF and VF BAR2 */
uint64_t mlx4_uar_read(Mlx4State *s, hwaddr addr, unsigned size);
void mlx4_uar_write(Mlx4State *s, hwaddr addr, uint64_t val, unsigned size);
void mlx4_mbox_out(Mlx4State *s, uint64_t addr, const void *buf, size_t len);

/* physical port of a send QP (port remap unless the QP forces its port) */
int mlx4_qp_tx_port(Mlx4State *s, Mlx4Qp *qp);
void mlx4_eq_init_owner(Mlx4State *s, Mlx4Eq *eq);
void mlx4_post_eqe(Mlx4State *s, int eqn, Mlx4Eqe *eqe);
void mlx4_post_event(Mlx4State *s, uint8_t type, uint8_t subtype, Mlx4Eqe *eqe);
bool mlx4_icm_rw(Mlx4State *s, uint64_t virt, void *buf, uint64_t len,
                 bool write);
bool mlx4_mtt_rw(Mlx4State *s, uint64_t mtt, int pg_shift, uint64_t off,
                 void *buf, uint64_t len, bool write);
bool mlx4_port_link_up(Mlx4State *s, int port);
void mlx4_port_check_link(Mlx4State *s, int port);
uint64_t mlx4_hca_clock(Mlx4State *s);
void mlx4_dma_read(Mlx4State *s, uint64_t addr, void *buf, uint64_t len);
void mlx4_dma_write(Mlx4State *s, uint64_t addr, const void *buf, uint64_t len);

/* mlx4emu_cmd.c */
void mlx4_cmd_init_state(Mlx4State *s);
void mlx4_cmd_reset_state(Mlx4State *s);
uint8_t mlx4_exec_cmd(Mlx4State *s, uint16_t op, uint8_t op_mod,
                      uint64_t in_param, uint64_t *out_param, uint32_t in_mod);
Mlx4Cq *mlx4_find_cq(Mlx4State *s, uint32_t cqn);
Mlx4Qp *mlx4_find_qp(Mlx4State *s, uint32_t qpn);
Mlx4Mpt *mlx4_find_mpt(Mlx4State *s, uint32_t key);
void mlx4_cq_arm(Mlx4State *s, uint32_t cqn, uint32_t cmd, uint32_t ci);
void mlx4_write_cqe(Mlx4State *s, Mlx4Cq *cq, Mlx4Cqe *cqe);

/* mlx4emu_eth.c */
void mlx4_send_doorbell(Mlx4State *s, uint32_t qpn);
ssize_t mlx4_eth_receive(Mlx4State *s, int port, const uint8_t *buf,
                         size_t size);
bool mlx4_lkey_rw(Mlx4State *s, uint32_t lkey, uint64_t addr, void *buf,
                  uint32_t len, bool write);

#endif
