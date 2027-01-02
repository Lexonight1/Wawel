#include "devices.h"
#include "memory_map.h"
#include "machine_tree.h"
#include "virtio/virtio_mmio.h"
#include "virtio/virtio_task_queue.h"

/* What a virtio device is, by the ID its transport gives: the kernel reads it, so that
 * nobody has to be given a device's registers to find out. */
static uint32_t device_kind(uint32_t id) {
    switch (id) {
    case VIRTIO_DEVICE_INPUT: return EXO_DEVICE_VIRTIO_INPUT;
    case VIRTIO_DEVICE_GPU:   return EXO_DEVICE_VIRTIO_GPU;
    default:                  return EXO_DEVICE_VIRTIO_MMIO;
    }
}

/* The machine's virtio devices for tasks, from the one after the first *looked_at on:
 * every transport the tree lists with a device behind it that is not a disk. Disks are
 * the kernel's (tree_storage.c). A transport's registers need not start a page. */
static bool virtio_device_next(unsigned *looked_at, struct exo_device *out) {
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

bool machine_serial_port(uint64_t *registers, uint32_t *line) {
    const struct fdt *fdt = machine_fdt();
    int parent = FDT_NONE;
    int node = fdt ? fdt_next_compatible(fdt, FDT_NONE, machine_serial.compatible, &parent) : FDT_NONE;
    uint32_t address_cells = fdt_cells(fdt, parent, "#address-cells", 2), len = 0;
    const uint8_t *reg = fdt_property(fdt, node, "reg", &len);
    if (node < 0 || !reg || address_cells < 1 || address_cells > 2 || len < 4 * address_cells) return false;
    *registers = fdt_number(reg, address_cells);
    *line = machine_interrupt_line(fdt, node);
    return *registers && *registers < USER_CODE_BASE && *registers % ARCH_PAGE_SIZE == 0;
}

/* The machine's devices for tasks: the serial port, whose receiver is a task's, and then
 * the virtio devices. The cursor is 0 before the serial port and, after it, one more than
 * the transports looked at so far. */
bool arch_device_next(unsigned *cursor, struct exo_device *out) {
    uint64_t registers;
    uint32_t line;
    if (*cursor == 0) {
        *cursor = 1;
        if (machine_serial_port(&registers, &line) && line) {
            *out = (struct exo_device){machine_serial.kind, line, registers};
            return true;
        }
    }
    unsigned looked_at = *cursor - 1;
    bool found = virtio_device_next(&looked_at, out);
    *cursor = looked_at + 1;
    return found;
}

/* A task that drove a virtio device is gone: the device is reset, and what it held is
 * let go once it has stopped. */
void arch_devices_task_exit(exo_task_t task) {
    virtio_task_queue_task_exit(task);
}
