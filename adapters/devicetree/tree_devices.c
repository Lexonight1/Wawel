#include "devices.h"
#include "memory_map.h"
#include "devicetree/machine_tree.h"
#include "virtio/virtio_mmio.h"

/* The virtio devices of a machine that describes itself with a device tree, for tasks:
 * every transport the tree lists with a device behind it that is not a disk. Disks are
 * the kernel's (tree_storage.c). What a device is, a keyboard or a GPU, it says itself
 * to whoever is given its registers. A transport's registers need not start a page. */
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
        *out = (struct exo_device){EXO_DEVICE_VIRTIO_MMIO, line, registers};
        return true;
    }
    return false;
}
