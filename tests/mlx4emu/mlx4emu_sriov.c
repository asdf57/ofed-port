/*
 * mlx4emu SR-IOV: the virtual function (15b3:1004) and the PF/VF
 * communication channel of the ConnectX-3 Pro model.
 *
 * Every function shares one DMA address space (no vIOMMU in the test
 * guests), so the firmware side does all DMA through the PF.
 *
 * Comm channel: each function (slave 0 = PF, slave n = VF n-1) has a
 * {slave_write, slave_read} pair. The PF sees all of them in BAR0 at
 * MLX4EMU_COMM_BASE + 8 * slave; a VF sees its own pair at offset 0 of its
 * BAR2, followed by the CAPS and FLAGS words. A VF write raises a
 * COMM_CHANNEL event on the PF once the PF arms the channel.
 */
#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "qapi/error.h"
#include "hw/pci/pci_device.h"
#include "hw/pci/pcie.h"
#include "hw/pci/pcie_sriov.h"
#include "hw/pci/msix.h"
#include "net/net.h"
#include "mlx4emu.h"

#define VF_BAR0_SIZE      (1 << 20)
#define VF_BAR2_SIZE      (8 << 20)
#define VF_MSIX_VECS      64
#define VF_DEVICE_ID      0x1004
#define SRIOV_CAP_OFFSET  0x100 /* first extended capability */
#define COMM_CHAN_CAPS    0x8
#define COMM_CHAN_FLAGS   0xc
#define COMM_FLAG_OFFLINE (1u << 9)
#define EQS_PER_VF        16
#define UARS_RSVD         8

typedef struct Mlx4VfState {
    PCIDevice parent_obj;
    MemoryRegion bar0;
    MemoryRegion regs;
    MemoryRegion bar2;
} Mlx4VfState;

#define MLX4EMU_VF(obj) OBJECT_CHECK(Mlx4VfState, (obj), TYPE_MLX4EMU_VF)

static Mlx4State *vf_pf(PCIDevice *vf)
{
    return MLX4EMU(pcie_sriov_get_pf(vf));
}

static int vf_slave(PCIDevice *vf)
{
    return pcie_sriov_vf_number(vf) + 1;
}

/* ---- interrupts ---- */

/* Raise MSI-X vector @vector of function @func (0 = PF, n = VF n-1). */
void mlx4_func_irq(Mlx4State *s, int func, int vector)
{
    PCIDevice *d = PCI_DEVICE(s);

    if (func) {
        d = pcie_sriov_get_vf_at_index(d, func - 1);
        if (!d) {
            MLX4_WARN("interrupt for missing function %d dropped", func);
            return;
        }
    }
    if (msix_enabled(d)) {
        msix_notify(d, vector);
    } else if (!func) {
        pci_set_irq(d, 1);
    } else {
        MLX4_WARN("interrupt for function %d without MSI-X dropped", func);
    }
}

/* ---- comm channel ---- */

/* Post a COMM_CHANNEL event with the pending slaves if the PF armed it. */
static void comm_notify(Mlx4State *s)
{
    Mlx4Eqe eqe = { 0 };

    if (!s->comm_armed || !s->comm_pending) {
        return;
    }
    s->comm_armed = false;
    eqe.raw[1] = cpu_to_be32(s->comm_pending);
    MLX4_TRACE(s, "COMM_CHANNEL event slaves 0x%x", s->comm_pending);
    s->comm_pending = 0;
    mlx4_post_event(s, EV_COMM_CHANNEL, 0, &eqe);
}

/* ARM_COMM_CHANNEL: deliver one event for the next slave command. */
uint8_t mlx4_cmd_arm_comm_channel(Mlx4State *s)
{
    s->comm_armed = true;
    s->comm_online = true;
    comm_notify(s);
    return CMD_STAT_OK;
}

/* PF BAR0 read in the comm area: slave_write/slave_read of any slave. */
uint32_t mlx4_comm_pf_read(Mlx4State *s, hwaddr off)
{
    int slave = off / 8;

    if (slave >= MLX4EMU_COMM_SLOTS) {
        MLX4_UNIMPL("comm channel read off=0x%" HWADDR_PRIx, off);
        return 0;
    }
    return (off & 4) ? s->comm[slave].slave_read : s->comm[slave].slave_write;
}

/* PF BAR0 write in the comm area: the PF answers a slave in slave_read. */
void mlx4_comm_pf_write(Mlx4State *s, hwaddr off, uint32_t val)
{
    int slave = off / 8;

    if (slave >= MLX4EMU_COMM_SLOTS) {
        MLX4_UNIMPL("comm channel write off=0x%" HWADDR_PRIx, off);
        return;
    }
    if (off & 4) {
        s->comm[slave].slave_read = val;
    } else {
        s->comm[slave].slave_write = val;
    }
}

/* Reset the comm channel of every function (device reset). */
void mlx4_comm_reset(Mlx4State *s)
{
    memset(s->comm, 0, sizeof(s->comm));
    s->comm_pending = 0;
    s->comm_armed = false;
    s->comm_online = false;
}

/* ---- PF commands ---- */

/*
 * ACCESS_MEM: copy in_mod bytes between functions. The low byte of each
 * address carries the function number.
 */
uint8_t mlx4_cmd_access_mem(Mlx4State *s, uint64_t src, uint64_t dst,
                            uint32_t size)
{
    g_autofree uint8_t *buf = NULL;

    if ((src & 0xf00) || (dst & 0xf00) || !size || size > 0x10000) {
        MLX4_UNIMPL("ACCESS_MEM src 0x%" PRIx64 " dst 0x%" PRIx64 " size %u",
                    src, dst, size);
        return CMD_STAT_BAD_PARAM;
    }
    buf = g_malloc(size);
    mlx4_dma_read(s, src & ~0xffull, buf, size);
    mlx4_dma_write(s, dst & ~0xffull, buf, size);
    return CMD_STAT_OK;
}

/* GEN_EQE: in_mod = slave | eqn << 16, mailbox = first 28 bytes of the EQE. */
uint8_t mlx4_cmd_gen_eqe(Mlx4State *s, uint64_t in, uint32_t in_mod)
{
    int slave = in_mod & 0xff;
    int eqn = (in_mod >> 16) & 0x3ff;
    Mlx4Eqe eqe = { 0 };

    if (eqn >= MLX4EMU_MAX_EQS || !s->eq[eqn].valid ||
        s->eq[eqn].func != slave) {
        MLX4_WARN("GEN_EQE for slave %d on EQ %d it does not own", slave, eqn);
        return CMD_STAT_BAD_RES_STATE;
    }
    mlx4_dma_read(s, in, &eqe, 28);
    mlx4_post_eqe(s, eqn, &eqe);
    return CMD_STAT_OK;
}

/* QUERY_FUNC: the EQ and UAR split of one function. */
uint8_t mlx4_cmd_query_func(Mlx4State *s, uint64_t out, uint32_t slave)
{
    PCIDevice *pf = PCI_DEVICE(s);
    uint8_t b[0x100] = { 0 };
    uint16_t base, num;

    if (slave >= MLX4EMU_MAX_FUNCS ||
        (slave && slave > pcie_sriov_num_vfs(pf))) {
        return CMD_STAT_BAD_PARAM;
    }
    if (slave == 0) {
        base = 0;
        num = MLX4EMU_NUM_SYS_EQS;
    } else {
        base = MLX4EMU_NUM_SYS_EQS + (slave - 1) * EQS_PER_VF;
        num = base + EQS_PER_VF;
    }
    put8(b, 0x00, pci_dev_bus_num(pf));
    put8(b, 0x01, pf->devfn + slave);
    put8(b, 0x03, 0);     /* physical function 0 */
    put16(b, 0x04, base); /* reserved EQs: below this function's range */
    put16(b, 0x06, num);  /* max EQ: end of the range */
    put8(b, 0x0b, UARS_RSVD);
    mlx4_mbox_out(s, out, b, sizeof(b));
    return CMD_STAT_OK;
}

/* INFORM_FLR_DONE: the PF finished cleaning up after a VF FLR. */
uint8_t mlx4_cmd_inform_flr_done(Mlx4State *s, uint32_t slave)
{
    if (slave == 0 || slave >= MLX4EMU_MAX_FUNCS) {
        return CMD_STAT_BAD_PARAM;
    }
    MLX4_TRACE(s, "INFORM_FLR_DONE slave %u", slave);
    return CMD_STAT_OK;
}

/* ---- VF BARs ---- */

/* VF BAR0 holds only the MSI-X table; everything else is unimplemented. */
static uint64_t vf_bar0_read(void *opaque, hwaddr addr, unsigned size)
{
    MLX4_UNIMPL("VF BAR0 read off=0x%" HWADDR_PRIx " size=%u", addr, size);
    return 0;
}

static void vf_bar0_write(void *opaque, hwaddr addr, uint64_t val,
                          unsigned size)
{
    MLX4_UNIMPL("VF BAR0 write off=0x%" HWADDR_PRIx " val=0x%" PRIx64, addr,
                val);
}

static const MemoryRegionOps vf_bar0_ops = {
    .read = vf_bar0_read,
    .write = vf_bar0_write,
    .endianness = DEVICE_BIG_ENDIAN,
    .impl = { .min_access_size = 4, .max_access_size = 4 },
    .valid = { .min_access_size = 4, .max_access_size = 8 },
};

/* VF BAR2 page 0 offsets 0..0xf: the VF's comm channel words. */
static uint64_t vf_bar2_read(void *opaque, hwaddr addr, unsigned size)
{
    PCIDevice *vf = opaque;
    Mlx4State *s = vf_pf(vf);
    int slave = vf_slave(vf);

    switch (addr) {
    case 0x0:
        return s->comm[slave].slave_write;
    case 0x4:
        return s->comm[slave].slave_read;
    case COMM_CHAN_CAPS:
        return 0; /* no VF reset protocol */
    case COMM_CHAN_FLAGS:
        return s->comm_online ? 0 : COMM_FLAG_OFFLINE;
    }
    return mlx4_uar_read(s, addr, size);
}

static void vf_bar2_write(void *opaque, hwaddr addr, uint64_t val,
                          unsigned size)
{
    PCIDevice *vf = opaque;
    Mlx4State *s = vf_pf(vf);
    int slave = vf_slave(vf);

    if (addr == 0x0) {
        s->comm[slave].slave_write = val;
        s->comm_pending |= 1u << slave;
        comm_notify(s);
        return;
    }
    if (addr < 0x10) {
        MLX4_UNIMPL("VF %d comm channel write off=0x%" HWADDR_PRIx
                    " val=0x%" PRIx64,
                    slave, addr, val);
        return;
    }
    mlx4_uar_write(s, addr, val, size);
}

static const MemoryRegionOps vf_bar2_ops = {
    .read = vf_bar2_read,
    .write = vf_bar2_write,
    .endianness = DEVICE_BIG_ENDIAN,
    .impl = { .min_access_size = 4, .max_access_size = 4 },
    .valid = { .min_access_size = 4, .max_access_size = 8 },
};

/* ---- VF device ---- */
static void vf_realize(PCIDevice *dev, Error **errp)
{
    Mlx4VfState *v = MLX4EMU_VF(dev);
    int i;

    pci_set_word(dev->config + PCI_SUBSYSTEM_VENDOR_ID, 0x15b3);
    pci_set_word(dev->config + PCI_SUBSYSTEM_ID, 0x61b0);

    memory_region_init(&v->bar0, OBJECT(dev), "mlx4-vf-bar0", VF_BAR0_SIZE);
    memory_region_init_io(&v->regs, OBJECT(dev), &vf_bar0_ops, dev,
                          "mlx4-vf-regs", VF_BAR0_SIZE);
    memory_region_add_subregion_overlap(&v->bar0, 0, &v->regs, -1);
    pci_register_bar(
        dev, 0, PCI_BASE_ADDRESS_MEM_TYPE_64 | PCI_BASE_ADDRESS_MEM_PREFETCH,
        &v->bar0);
    memory_region_init_io(&v->bar2, OBJECT(dev), &vf_bar2_ops, dev,
                          "mlx4-vf-uar", VF_BAR2_SIZE);
    pci_register_bar(
        dev, 2, PCI_BASE_ADDRESS_MEM_TYPE_64 | PCI_BASE_ADDRESS_MEM_PREFETCH,
        &v->bar2);

    if (pcie_endpoint_cap_init(dev, 0x60) < 0) {
        error_setg(errp, "mlx4emu VF: pcie cap init failed");
        return;
    }
    if (msix_init(dev, VF_MSIX_VECS, &v->bar0, 0, MLX4EMU_MSIX_TABLE, &v->bar0,
                  0, MLX4EMU_MSIX_PBA, 0x9c, errp) < 0) {
        return;
    }
    for (i = 0; i < VF_MSIX_VECS; i++) {
        msix_vector_use(dev, i);
    }
}

static void vf_exit(PCIDevice *dev)
{
    Mlx4VfState *v = MLX4EMU_VF(dev);

    msix_unuse_all_vectors(dev);
    msix_uninit(dev, &v->bar0, &v->bar0);
    pcie_cap_exit(dev);
}

/*
 * VF reset (FLR or system reset): forget the VF's comm channel and tell
 * the PF with an FLR event if the VF was talking to it.
 */
static void vf_reset_hold(Object *obj, ResetType type)
{
    PCIDevice *vf = PCI_DEVICE(obj);
    Mlx4State *s = vf_pf(vf);
    int slave = vf_slave(vf);
    Mlx4Eqe eqe = { 0 };
    bool active = s->comm[slave].slave_write || s->comm[slave].slave_read;

    s->comm[slave].slave_write = 0;
    s->comm[slave].slave_read = 0;
    s->comm_pending &= ~(1u << slave);
    if (!active) {
        return;
    }
    eqe.raw[0] = cpu_to_be32(slave);
    MLX4_TRACE(s, "FLR of slave %d", slave);
    mlx4_post_event(s, EV_FLR, 0, &eqe);
}

static void vf_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    PCIDeviceClass *k = PCI_DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    k->realize = vf_realize;
    k->exit = vf_exit;
    k->vendor_id = 0x15b3;
    k->device_id = VF_DEVICE_ID;
    k->class_id = PCI_CLASS_NETWORK_ETHERNET;
    rc->phases.hold = vf_reset_hold;
    dc->desc = "Mellanox ConnectX-3 Pro virtual function (mlx4) emulation";
    dc->user_creatable = false;
    set_bit(DEVICE_CATEGORY_NETWORK, dc->categories);
}

static const TypeInfo vf_info = {
    .name = TYPE_MLX4EMU_VF,
    .parent = TYPE_PCI_DEVICE,
    .instance_size = sizeof(Mlx4VfState),
    .class_init = vf_class_init,
    .interfaces = (const InterfaceInfo[]){ { INTERFACE_PCIE_DEVICE }, {} },
};

/* ---- PF setup ---- */

/* Add the SR-IOV capability (VFs at devfn + 1 .. devfn + total) to the PF. */
bool mlx4_sriov_pf_init(Mlx4State *s, Error **errp)
{
    PCIDevice *pf = PCI_DEVICE(s);

    if (!s->num_vfs_prop) {
        return true;
    }
    if (s->num_vfs_prop >= MLX4EMU_MAX_FUNCS || PCI_FUNC(pf->devfn) != 0) {
        error_setg(errp,
                   "mlx4emu: sriov-vfs must be < %d and the PF function 0",
                   MLX4EMU_MAX_FUNCS);
        return false;
    }
    if (!pcie_sriov_pf_init(pf, SRIOV_CAP_OFFSET, TYPE_MLX4EMU_VF, VF_DEVICE_ID,
                            s->num_vfs_prop, s->num_vfs_prop, 1, 1, errp)) {
        return false;
    }
    pcie_sriov_pf_init_vf_bar(
        pf, 0, PCI_BASE_ADDRESS_MEM_TYPE_64 | PCI_BASE_ADDRESS_MEM_PREFETCH,
        VF_BAR0_SIZE);
    pcie_sriov_pf_init_vf_bar(
        pf, 2, PCI_BASE_ADDRESS_MEM_TYPE_64 | PCI_BASE_ADDRESS_MEM_PREFETCH,
        VF_BAR2_SIZE);
    return true;
}

void mlx4_sriov_pf_exit(Mlx4State *s)
{
    if (s->num_vfs_prop) {
        pcie_sriov_pf_exit(PCI_DEVICE(s));
    }
}

static void mlx4_sriov_register_types(void)
{
    type_register_static(&vf_info);
}

type_init(mlx4_sriov_register_types)
