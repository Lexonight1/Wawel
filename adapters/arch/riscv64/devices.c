#include "devices.h"
#include "machine.h"
#include "memory_map.h"
#include "plic.h"
#include "virtio/virtio_mmio.h"

/* The machine's devices for tasks, from the device tree: the serial port, whose receiver
 * is a task's, and every virtio transport with a device behind it that is not a disk.
 * Disks are the kernel's. What a virtio device is, a keyboard or a GPU, it says itself to
 * whoever is given its registers.
 *
 * The cursor counts the serial port and then the transports looked at so far. */
bool arch_device_next(unsigned *cursor, struct exo_device *out) {
    uint64_t registers, line;
    if (*cursor == 0) {
        *cursor = 1;
        if (riscv_serial_port(&registers, &line) && line && line <= UINT32_MAX) {
            *out = (struct exo_device){EXO_DEVICE_SERIAL_16550, (uint32_t)line, registers};
            return true;
        }
    }
    const struct fdt *fdt = riscv_fdt();
    int parent = FDT_NONE;
    unsigned seen = 0;
    for (int node = FDT_NONE; fdt && (node = fdt_next_compatible(fdt, node, "virtio,mmio", &parent)) >= 0;) {
        if (++seen < *cursor) continue;
        *cursor = seen + 1;
        uint32_t interrupt;
        if (!riscv_virtio_transport(fdt, parent, node, &registers, &interrupt) || !interrupt) continue;
        volatile uint32_t *device = arch_phys_ptr(registers);
        uint32_t id = reg_read(device, REG_MAGIC) == VIRTIO_MAGIC ? reg_read(device, REG_DEVICE_ID) : 0;
        if (id == 0 || id == VIRTIO_DEVICE_BLOCK) continue;
        *out = (struct exo_device){EXO_DEVICE_VIRTIO_MMIO, interrupt, registers};
        return true;
    }
    return false;
}

bool arch_irq_line_open(uint32_t line) {
    return riscv_plic_enable(line);
}
