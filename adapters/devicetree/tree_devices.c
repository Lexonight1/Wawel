#include "devices.h"
#include "memory_map.h"
#include "devicetree/machine_tree.h"
#include "virtio/virtio_mmio.h"

/* What a virtio device is, by the ID its transport gives: the kernel reads it, so that
 * nobody has to be given a device's registers to find out. */
static uint32_t device_kind(uint32_t id) {
    switch (id) {
    case VIRTIO_DEVICE_INPUT: return EXO_DEVICE_VIRTIO_INPUT;
    case VIRTIO_DEVICE_GPU:   return EXO_DEVICE_VIRTIO_GPU;
    default:                  return EXO_DEVICE_VIRTIO_MMIO;
    }
}

/* The virtio devices of a machine that describes itself with a device tree, for tasks:
 * every transport the tree lists with a device behind it that is not a disk. Disks are
 * the kernel's (tree_storage.c). A transport's registers need not start a page. */
bool machine_virtio_device_next(unsigned *looked_at, struct exo_device *out) {
    const struct fdt *fdt = machine_fdt();
    int parent = FDT_NONE;
    unsigned seen = 0;
    for (int node = FDT_NONE; fdt && (node = fdt_next_compatible(fdt, node, "virtio,mmio", &parent)) >= 0;) {
        if (seen++ < *looked_at) continue;
        *looked_at = seen;
        uint64_t registers;
        uint32_t line;
        if (!machine_virtio_transport(fdt, parent, node, &registers, &line) || !line) continue;
        volatile uint32_t *device = arch_phys_ptr(registers);
        uint32_t id = reg_read(device, REG_MAGIC) == VIRTIO_MAGIC ? reg_read(device, REG_DEVICE_ID) : 0;
        if (id == 0 || id == VIRTIO_DEVICE_BLOCK) continue;
        *out = (struct exo_device){device_kind(id), line, registers};
        return true;
    }
    return false;
}
