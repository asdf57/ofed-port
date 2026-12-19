/*
 * mlx4emu: QEMU model of a Mellanox ConnectX-3 Pro.
 * PCI function, BARs, HCR, EQs, ICM and the NIC backends.
 */
#include "qemu/osdep.h"
#include "qemu/module.h"
#include "qemu/bswap.h"
#include "qapi/error.h"
#include "hw/pci/pci_device.h"
#include "hw/pci/pcie.h"
#include "hw/pci/msix.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/qdev-properties-system.h"
#include "migration/vmstate.h"
#include "net/net.h"
#include "net/eth.h"
#include "system/dma.h"
#include "mlx4emu.h"

/* ---- DMA ---- */
void mlx4_dma_read(Mlx4State *s, uint64_t addr, void *buf, uint64_t len)
{
    if (pci_dma_read(PCI_DEVICE(s), addr, buf, len) != MEMTX_OK) {
        MLX4_WARN("DMA read failed addr=0x%" PRIx64 " len=%" PRIu64, addr, len);
        memset(buf, 0, len);
    }
}

void mlx4_dma_write(Mlx4State *s, uint64_t addr, const void *buf, uint64_t len)
{
    if (pci_dma_write(PCI_DEVICE(s), addr, buf, len) != MEMTX_OK) {
        MLX4_WARN("DMA write failed addr=0x%" PRIx64 " len=%" PRIu64, addr,
                  len);
    }
}

/* ---- ICM ---- */
bool mlx4_icm_rw(Mlx4State *s, uint64_t virt, void *buf, uint64_t len,
                 bool write)
{
    uint8_t *p = buf;

    while (len) {
        uint64_t vpn = virt >> 12;
        uint64_t in = virt & 0xfff;
        uint64_t chunk = MIN(len, 0x1000 - in);
        gpointer v = g_hash_table_lookup(s->icm, GUINT_TO_POINTER(vpn));
        uint64_t pa;

        if (!v) {
            MLX4_WARN("access to unmapped ICM address 0x%" PRIx64, virt);
            if (!write) {
                memset(p, 0, chunk);
            }
            return false;
        }
        pa = ((GPOINTER_TO_UINT(v) - 1) << 12) + in;
        if (write) {
            mlx4_dma_write(s, pa, p, chunk);
        } else {
            mlx4_dma_read(s, pa, p, chunk);
        }
        virt += chunk;
        p += chunk;
        len -= chunk;
    }
    return true;
}

/*
 * Access a buffer described by MTT entries: mtt is the byte offset of the
 * first MTT entry
 * in the MTT table (as written into contexts), pg_shift the buffer page size.
 */
bool mlx4_mtt_rw(Mlx4State *s, uint64_t mtt, int pg_shift, uint64_t off,
                 void *buf, uint64_t len, bool write)
{
    uint8_t *p = buf;
    uint64_t pgsz = 1ull << pg_shift;

    while (len) {
        uint64_t idx = off >> pg_shift;
        uint64_t in = off & (pgsz - 1);
        uint64_t chunk = MIN(len, pgsz - in);
        uint8_t ent[8];
        uint64_t e, pa;

        if (!mlx4_icm_rw(s, s->mtt_base + mtt + idx * 8, ent, 8, false)) {
            return false;
        }
        e = ldq_be_p(ent);
        if (!(e & 1)) {
            MLX4_WARN("MTT entry not present: mtt=0x%" PRIx64 " idx=%" PRIu64,
                      mtt, idx);
            return false;
        }
        pa = (e & ~(pgsz - 1) & ~7ull) + in;
        if (write) {
            mlx4_dma_write(s, pa, p, chunk);
        } else {
            mlx4_dma_read(s, pa, p, chunk);
        }
        off += chunk;
        p += chunk;
        len -= chunk;
    }
    return true;
}

/* ---- interrupts / EQs ---- */
static void mlx4_eq_irq(Mlx4State *s, Mlx4Eq *eq)
{
    mlx4_func_irq(s, eq->func, eq->intr);
}

/*
 * SW2HW_EQ: the firmware hands every EQE to hardware by setting its
 * ownership bit, so a fresh (zeroed) EQ buffer reads as empty to the
 * driver (eq.c next_eqe_sw).
 */
void mlx4_eq_init_owner(Mlx4State *s, Mlx4Eq *eq)
{
    uint32_t nent = 1u << eq->log_size;
    uint8_t owner = 0x80;
    uint32_t i;

    for (i = 0; i < nent; i++) {
        uint64_t off =
            eq->page_offset + (uint64_t)i * s->eqe_size + s->eqe_off + 31;
        mlx4_mtt_rw(s, eq->mtt, eq->pg_shift, off, &owner, 1, true);
    }
}

void mlx4_post_eqe(Mlx4State *s, int eqn, Mlx4Eqe *eqe)
{
    Mlx4Eq *eq;
    uint32_t nent;
    uint64_t off;

    if (eqn < 0 || eqn >= MLX4EMU_MAX_EQS || !s->eq[eqn].valid) {
        MLX4_WARN("event type 0x%x for invalid EQ %d dropped", eqe->type, eqn);
        return;
    }
    eq = &s->eq[eqn];
    nent = 1u << eq->log_size;
    if (eq->prod - eq->ci >= nent) {
        MLX4_WARN("EQ %d overflow (prod %u ci %u)", eqn, eq->prod, eq->ci);
        return;
    }
    off = eq->page_offset + (uint64_t)(eq->prod & (nent - 1)) * s->eqe_size +
          s->eqe_off;
    eqe->owner = (eq->prod & nent) ? 0x80 : 0;
    /* body first, then the byte that holds the ownership bit */
    if (!mlx4_mtt_rw(s, eq->mtt, eq->pg_shift, off, eqe, 31, true)) {
        MLX4_WARN("EQ %d: event type 0x%x not written", eqn, eqe->type);
        return;
    }
    mlx4_mtt_rw(s, eq->mtt, eq->pg_shift, off + 31, &eqe->owner, 1, true);
    eq->prod++;
    MLX4_TRACE(s, "EQE eq=%d type=0x%x sub=0x%x prod=%u armed=%d vec=%d", eqn,
               eqe->type, eqe->subtype, eq->prod, eq->armed, eq->intr);
    if (eq->armed) {
        eq->armed = false;
        mlx4_eq_irq(s, eq);
    }
}

void mlx4_post_event(Mlx4State *s, uint8_t type, uint8_t subtype, Mlx4Eqe *eqe)
{
    int eqn = type < 64 ? s->event_eq[type] : -1;

    eqe->type = type;
    eqe->subtype = subtype;
    if (eqn < 0) {
        MLX4_TRACE(s, "event 0x%x/0x%x not mapped to any EQ, dropped", type,
                   subtype);
        return;
    }
    mlx4_post_eqe(s, eqn, eqe);
}

static void mlx4_eq_doorbell(Mlx4State *s, int eqn, uint32_t val)
{
    Mlx4Eq *eq;

    if (eqn >= MLX4EMU_MAX_EQS || !s->eq[eqn].valid) {
        MLX4_WARN("EQ doorbell for inactive EQ %d val=0x%x ignored", eqn, val);
        return;
    }
    eq = &s->eq[eqn];
    /* the driver writes its 24-bit consumer index */
    eq->ci = (eq->prod & ~0xffffffu) | (val & 0xffffff);
    if ((int32_t)(eq->ci - eq->prod) > 0) {
        eq->ci -= 0x1000000;
    }
    if (val & 0x80000000u) {
        eq->armed = true;
        if (eq->ci != eq->prod) {
            eq->armed = false;
            mlx4_eq_irq(s, eq);
        }
    }
}

/* ---- clock ---- */
uint64_t mlx4_hca_clock(Mlx4State *s)
{
    uint64_t ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) - s->clock_base_ns;
    return ns * MLX4EMU_HCA_CLOCK_MHZ / 1000;
}

/* ---- link ---- */
bool mlx4_port_link_up(Mlx4State *s, int port)
{
    Mlx4Port *p = &s->port[port - 1];
    NetClientState *nc = qemu_get_queue(p->nic);

    return p->init && !nc->link_down && nc->peer;
}

void mlx4_port_check_link(Mlx4State *s, int port)
{
    Mlx4Port *p = &s->port[port - 1];
    bool up = mlx4_port_link_up(s, port);
    Mlx4Eqe eqe = { 0 };

    if (!p->init || up == p->reported_up) {
        return;
    }
    p->reported_up = up;
    eqe.raw[2] = cpu_to_be32(port << 28);
    MLX4_TRACE(s, "port %d link %s", port, up ? "up" : "down");
    mlx4_post_event(s, EV_PORT_CHANGE,
                    up ? PORT_CHANGE_ACTIVE : PORT_CHANGE_DOWN, &eqe);
}

static void mlx4_link_timer(void *opaque)
{
    Mlx4State *s = opaque;
    int i;

    for (i = 1; i <= MLX4EMU_NUM_PORTS; i++) {
        mlx4_port_check_link(s, i);
    }
}

/* ---- HCR ---- */
static void mlx4_hcr_go(Mlx4State *s, uint32_t word)
{
    uint16_t op = word & 0xfff;
    uint8_t op_mod = (word >> 12) & 0xf;
    bool event = word & HCR_E_BIT;
    uint32_t t = word & HCR_T_BIT;
    uint64_t in_param = ((uint64_t)s->hcr[0] << 32) | s->hcr[1];
    uint32_t in_mod = s->hcr[2];
    uint64_t out_param = ((uint64_t)s->hcr[3] << 32) | s->hcr[4];
    uint16_t token = s->hcr[5] >> 16;
    uint8_t status;

    status = mlx4_exec_cmd(s, op, op_mod, in_param, &out_param, in_mod);
    MLX4_TRACE(s,
               "CMD op=0x%03x opmod=%u in_param=0x%" PRIx64
               " in_mod=0x%x out=0x%" PRIx64
               " token=0x%x event=%d -> status 0x%x",
               op, op_mod, in_param, in_mod, out_param, token, event, status);
    s->hcr[3] = out_param >> 32;
    s->hcr[4] = out_param;
    s->hcr_status = ((uint32_t)status << 24) | t;
    if (event) {
        Mlx4Eqe eqe = { 0 };
        uint8_t *raw = (uint8_t *)eqe.raw;

        put16(raw, 2, token);
        put8(raw, 11, status);
        put64(raw, 12, out_param);
        mlx4_post_event(s, EV_CMD, 0, &eqe);
    }
}

/* ---- reset ---- */
static void mlx4_soft_reset(Mlx4State *s)
{
    int i;

    /* the driver starts with toggle 1; idle means T != driver toggle */
    s->hcr_status = 0;
    memset(s->hcr, 0, sizeof(s->hcr));
    s->running = false;
    s->hca_init = false;
    g_hash_table_remove_all(s->icm);
    memset(s->eq, 0, sizeof(s->eq));
    for (i = 0; i < 64; i++) {
        s->event_eq[i] = -1;
    }
    mlx4_cmd_reset_state(s);
    mlx4_comm_reset(s);
    for (i = 0; i < MLX4EMU_NUM_PORTS; i++) {
        s->port[i].init = false;
        s->port[i].reported_up = false;
    }
    timer_del(s->link_timer);
    pci_set_irq(PCI_DEVICE(s), 0);
}

/* ---- BAR0 ---- */
static uint64_t mlx4_bar0_read(void *opaque, hwaddr addr, unsigned size)
{
    Mlx4State *s = opaque;

    if (addr >= MLX4EMU_HCR_BASE &&
        addr < MLX4EMU_HCR_BASE + MLX4EMU_HCR_SIZE) {
        int w = (addr - MLX4EMU_HCR_BASE) / 4;
        if (w == 6) {
            return s->hcr_status;
        }
        return s->hcr[w];
    }
    if (addr == MLX4EMU_OWNER_REG) {
        uint32_t v = s->owner;
        s->owner = 1; /* read-to-acquire semaphore */
        return v;
    }
    if (addr >= MLX4EMU_RESET_BASE && addr < MLX4EMU_RESET_BASE + 0x400) {
        if (addr == MLX4EMU_RESET_BASE + MLX4EMU_SEM_OFF) {
            return 0; /* HW semaphore free */
        }
        MLX4_UNIMPL("BAR0 read in reset region off=0x%" HWADDR_PRIx, addr);
        return 0;
    }
    if (addr >= MLX4EMU_CATAS_BASE &&
        addr < MLX4EMU_CATAS_BASE + MLX4EMU_CATAS_SIZE * 4) {
        return s->catas[(addr - MLX4EMU_CATAS_BASE) / 4];
    }
    if (addr >= MLX4EMU_COMM_BASE && addr < MLX4EMU_COMM_BASE + 0x1000) {
        return mlx4_comm_pf_read(s, addr - MLX4EMU_COMM_BASE);
    }
    if (addr == MLX4EMU_CLOCK_BASE || addr == MLX4EMU_CLOCK_BASE + 4) {
        uint64_t c = mlx4_hca_clock(s);
        return addr == MLX4EMU_CLOCK_BASE ? (uint32_t)(c >> 32) : (uint32_t)c;
    }
    MLX4_UNIMPL("BAR0 read off=0x%" HWADDR_PRIx " size=%u", addr, size);
    return 0;
}

static void mlx4_bar0_write(void *opaque, hwaddr addr, uint64_t val,
                            unsigned size)
{
    Mlx4State *s = opaque;

    if (addr >= MLX4EMU_HCR_BASE &&
        addr < MLX4EMU_HCR_BASE + MLX4EMU_HCR_SIZE) {
        int w = (addr - MLX4EMU_HCR_BASE) / 4;
        if (w == 6) {
            if (val & HCR_GO_BIT) {
                s->hcr_status = (val & ~HCR_GO_BIT) | HCR_GO_BIT;
                mlx4_hcr_go(s, val);
            } else {
                MLX4_UNIMPL("HCR status write without GO: 0x%" PRIx64, val);
            }
            return;
        }
        s->hcr[w] = val;
        return;
    }
    if (addr == MLX4EMU_OWNER_REG) {
        s->owner = val;
        return;
    }
    if (addr == MLX4EMU_RESET_BASE + MLX4EMU_RESET_OFF) {
        if (val == 1) {
            MLX4_TRACE(s, "device reset");
            mlx4_soft_reset(s);
            return;
        }
        MLX4_UNIMPL("reset register write value 0x%" PRIx64, val);
        return;
    }
    if (addr == MLX4EMU_CLR_INT_BASE || addr == MLX4EMU_CLR_INT_BASE + 4) {
        pci_set_irq(PCI_DEVICE(s), 0);
        return;
    }
    if (addr >= MLX4EMU_COMM_BASE && addr < MLX4EMU_COMM_BASE + 0x1000) {
        mlx4_comm_pf_write(s, addr - MLX4EMU_COMM_BASE, val);
        return;
    }
    MLX4_UNIMPL("BAR0 write off=0x%" HWADDR_PRIx " val=0x%" PRIx64 " size=%u",
                addr, val, size);
}

static const MemoryRegionOps mlx4_bar0_ops = {
    .read = mlx4_bar0_read,
    .write = mlx4_bar0_write,
    .endianness = DEVICE_BIG_ENDIAN,
    .impl = { .min_access_size = 4, .max_access_size = 4 },
    .valid = { .min_access_size = 4, .max_access_size = 8 },
};

/* ---- BAR2 (UARs) ---- */
static uint32_t cq_db_hi[2048];

uint64_t mlx4_uar_read(Mlx4State *s, hwaddr addr, unsigned size)
{
    MLX4_UNIMPL("UAR read off=0x%" HWADDR_PRIx " size=%u", addr, size);
    return 0;
}

static uint64_t mlx4_bar2_read(void *opaque, hwaddr addr, unsigned size)
{
    return mlx4_uar_read(opaque, addr, size);
}

static void mlx4_bar2_write(void *opaque, hwaddr addr, uint64_t val,
                            unsigned size)
{
    mlx4_uar_write(opaque, addr, val, size);
}

/*
 * UAR page: send doorbell at 0x14, CQ doorbell at 0x20/0x24, EQ doorbells
 * for EQs page * 4 .. page * 4 + 3 at 0x800 + 8 * n.
 */
void mlx4_uar_write(Mlx4State *s, hwaddr addr, uint64_t val, unsigned size)
{
    uint32_t page = addr >> 12;
    uint32_t off = addr & 0xfff;

    if (off == 0x14) {
        mlx4_send_doorbell(s, (uint32_t)val >> 8);
        return;
    }
    if (off == 0x20) {
        cq_db_hi[page % 2048] = val;
        return;
    }
    if (off == 0x24) {
        uint32_t w0 = cq_db_hi[page % 2048];
        mlx4_cq_arm(s, w0 & 0xffffff, w0 & (3u << 24), val & 0xffffff);
        return;
    }
    if (off >= 0x800 && off < 0x820 && !(off & 7)) {
        mlx4_eq_doorbell(s, page * 4 + (off - 0x800) / 8, val);
        return;
    }
    MLX4_UNIMPL("UAR write page=%u off=0x%x val=0x%" PRIx64 " size=%u", page,
                off, val, size);
}

static const MemoryRegionOps mlx4_bar2_ops = {
    .read = mlx4_bar2_read,
    .write = mlx4_bar2_write,
    .endianness = DEVICE_BIG_ENDIAN,
    .impl = { .min_access_size = 4, .max_access_size = 4 },
    .valid = { .min_access_size = 4, .max_access_size = 8 },
};

/* ---- net ---- */
static bool mlx4_nc_can_receive(NetClientState *nc)
{
    return true;
}

static ssize_t mlx4_nc_receive(NetClientState *nc, const uint8_t *buf,
                               size_t size)
{
    Mlx4Port *p = qemu_get_nic_opaque(nc);

    return mlx4_eth_receive(p->s, p->num, buf, size);
}

static void mlx4_nc_link_status_changed(NetClientState *nc)
{
    Mlx4Port *p = qemu_get_nic_opaque(nc);

    mlx4_port_check_link(p->s, p->num);
}

static NetClientInfo mlx4_net_info = {
    .type = NET_CLIENT_DRIVER_NIC,
    .size = sizeof(NICState),
    .can_receive = mlx4_nc_can_receive,
    .receive = mlx4_nc_receive,
    .link_status_changed = mlx4_nc_link_status_changed,
};

/* ---- PCI ---- */
/*
 * Without a "mac" property, take QEMU's unique default address and give it
 * the Mellanox OUI 00:02:c9: a real card has a globally administered
 * permanent address, and tests check for one.
 */
static void mlx4_default_mac(MACAddr *mac)
{
    static const MACAddr zero = { .a = { 0 } };
    bool unset = !memcmp(mac, &zero, sizeof(zero));

    qemu_macaddr_default_if_unset(mac);
    if (unset) {
        mac->a[0] = 0x00;
        mac->a[1] = 0x02;
        mac->a[2] = 0xc9;
    }
}

static void mlx4_realize(PCIDevice *pdev, Error **errp)
{
    Mlx4State *s = MLX4EMU(pdev);
    DeviceState *dev = DEVICE(pdev);
    int i;
    const char *tr = getenv("MLX4EMU_TRACE");

    s->trace = tr && *tr && strcmp(tr, "0");
    s->trace_pkt = tr && !strcmp(tr, "2");
    pdev->config[PCI_INTERRUPT_PIN] = 1;
    pci_set_word(pdev->config + PCI_SUBSYSTEM_VENDOR_ID, 0x15b3);
    pci_set_word(pdev->config + PCI_SUBSYSTEM_ID, 0x0006);

    memory_region_init(&s->bar0, OBJECT(s), "mlx4-bar0", MLX4EMU_BAR0_SIZE);
    memory_region_init_io(&s->regs, OBJECT(s), &mlx4_bar0_ops, s, "mlx4-regs",
                          MLX4EMU_BAR0_SIZE);
    memory_region_add_subregion_overlap(&s->bar0, 0, &s->regs, -1);
    pci_register_bar(
        pdev, 0, PCI_BASE_ADDRESS_SPACE_MEMORY | PCI_BASE_ADDRESS_MEM_TYPE_64,
        &s->bar0);
    memory_region_init_io(&s->bar2, OBJECT(s), &mlx4_bar2_ops, s, "mlx4-uar",
                          MLX4EMU_BAR2_SIZE);
    pci_register_bar(pdev, 2,
                     PCI_BASE_ADDRESS_SPACE_MEMORY |
                         PCI_BASE_ADDRESS_MEM_TYPE_64 |
                         PCI_BASE_ADDRESS_MEM_PREFETCH,
                     &s->bar2);

    if (pcie_endpoint_cap_init(pdev, 0x60) < 0) {
        error_setg(errp, "mlx4emu: pcie cap init failed");
        return;
    }
    if (msix_init(pdev, MLX4EMU_MSIX_VECS, &s->bar0, 0, MLX4EMU_MSIX_TABLE,
                  &s->bar0, 0, MLX4EMU_MSIX_PBA, 0x9c, errp) < 0) {
        return;
    }
    for (i = 0; i < MLX4EMU_MSIX_VECS; i++) {
        msix_vector_use(pdev, i);
    }
    if (!mlx4_sriov_pf_init(s, errp)) {
        return;
    }

    s->icm = g_hash_table_new(g_direct_hash, g_direct_equal);
    s->link_timer = timer_new_ms(QEMU_CLOCK_VIRTUAL, mlx4_link_timer, s);
    s->clock_base_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    mlx4_cmd_init_state(s);

    mlx4_default_mac(&s->port[0].conf.macaddr);
    s->port[1].conf.macaddr = s->port[0].conf.macaddr;
    s->port[1].conf.macaddr.a[5] += 1;
    s->port[1].conf.peers = s->conf1.peers;
    for (i = 0; i < MLX4EMU_NUM_PORTS; i++) {
        Mlx4Port *p = &s->port[i];
        p->s = s;
        p->num = i + 1;
        p->mtu = 1500;
        p->nic = qemu_new_nic(&mlx4_net_info, &p->conf,
                              object_get_typename(OBJECT(s)), dev->id,
                              &dev->mem_reentrancy_guard, p);
        qemu_format_nic_info_str(qemu_get_queue(p->nic), p->conf.macaddr.a);
    }
    mlx4_soft_reset(s);
}

static void mlx4_exit(PCIDevice *pdev)
{
    Mlx4State *s = MLX4EMU(pdev);
    int i;

    for (i = 0; i < MLX4EMU_NUM_PORTS; i++) {
        qemu_del_nic(s->port[i].nic);
    }
    timer_free(s->link_timer);
    mlx4_sriov_pf_exit(s);
    msix_uninit(pdev, &s->bar0, &s->bar0);
}

static void mlx4_qdev_reset(DeviceState *dev)
{
    mlx4_soft_reset(MLX4EMU(dev));
}

static const Property mlx4_properties[] = {
    DEFINE_PROP_MACADDR("mac", Mlx4State, port[0].conf.macaddr),
    DEFINE_PROP_NETDEV("netdev", Mlx4State, port[0].conf.peers),
    DEFINE_PROP_NETDEV("netdev1", Mlx4State, conf1.peers),
    /* number of SR-IOV VFs the card offers (TotalVFs); 0 disables SR-IOV */
    DEFINE_PROP_UINT32("sriov-vfs", Mlx4State, num_vfs_prop, 7),
};

static const VMStateDescription mlx4_vmstate = {
    .name = "mlx4-cx3pro",
    .unmigratable = 1,
};

static void mlx4_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    PCIDeviceClass *k = PCI_DEVICE_CLASS(klass);

    k->realize = mlx4_realize;
    k->exit = mlx4_exit;
    k->vendor_id = 0x15b3;
    k->device_id = 0x1007;
    k->revision = 0;
    k->class_id = PCI_CLASS_NETWORK_ETHERNET;
    dc->desc = "Mellanox ConnectX-3 Pro (mlx4) emulation";
    dc->vmsd = &mlx4_vmstate;
    device_class_set_legacy_reset(dc, mlx4_qdev_reset);
    device_class_set_props(dc, mlx4_properties);
    set_bit(DEVICE_CATEGORY_NETWORK, dc->categories);
}

static const TypeInfo mlx4_info = {
    .name = TYPE_MLX4EMU,
    .parent = TYPE_PCI_DEVICE,
    .instance_size = sizeof(Mlx4State),
    .class_init = mlx4_class_init,
    .interfaces = (const InterfaceInfo[]){ { INTERFACE_PCIE_DEVICE }, {} },
};

static void mlx4_register_types(void)
{
    type_register_static(&mlx4_info);
}

type_init(mlx4_register_types)
