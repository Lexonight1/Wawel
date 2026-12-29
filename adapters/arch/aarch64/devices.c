#include "devices.h"
#include "virtio/virtio_task_queue.h"
#include "gic.h"
#include "machine.h"

/* The machine's devices for tasks, from the device tree: the serial port, whose receiver
 * is a task's, and then its virtio devices that are not disks. The cursor is 0 before
 * the serial port and, after it, one more than the transports looked at so far.
 *
 * This machine has eight virtio transports to a page, and a task is handed a device's
 * registers as the page they are in: the driver of one device has its neighbours'
 * registers mapped, the disk's among them. That was accepted on 2026-12-27; a
 * built-in driver is trusted with all of memory as it is. */
bool arch_device_next(unsigned *cursor, struct exo_device *out) {
    uint64_t registers;
    uint32_t line;
    if (*cursor == 0) {
        *cursor = 1;
        if (aarch64_serial_port(&registers, &line) && line) {
            *out = (struct exo_device){EXO_DEVICE_SERIAL_PL011, line, registers};
            return true;
        }
    }
    unsigned looked_at = *cursor - 1;
    bool found = machine_virtio_device_next(&looked_at, out);
    *cursor = looked_at + 1;
    return found;
}

bool arch_irq_line_open(uint32_t line) {
    return aarch64_gic_enable(line);
}

/* A task that drove a virtio device is gone: the device is reset, and what it held is
 * let go once it has stopped. */
void arch_devices_task_exit(exo_task_t task) {
    virtio_task_queue_task_exit(task);
}
