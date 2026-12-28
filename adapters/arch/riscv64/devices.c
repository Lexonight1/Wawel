#include "devices.h"
#include "machine.h"
#include "plic.h"

/* The machine's devices for tasks, from the device tree: the serial port, whose receiver
 * is a task's, and then its virtio devices that are not disks. The cursor is 0 before
 * the serial port and, after it, one more than the transports looked at so far. */
bool arch_device_next(unsigned *cursor, struct exo_device *out) {
    uint64_t registers, line;
    if (*cursor == 0) {
        *cursor = 1;
        if (riscv_serial_port(&registers, &line) && line && line <= UINT32_MAX) {
            *out = (struct exo_device){EXO_DEVICE_SERIAL_16550, (uint32_t)line, registers};
            return true;
        }
    }
    unsigned looked_at = *cursor - 1;
    bool found = machine_virtio_device_next(&looked_at, out);
    *cursor = looked_at + 1;
    return found;
}

bool arch_irq_line_open(uint32_t line) {
    return riscv_plic_enable(line);
}
