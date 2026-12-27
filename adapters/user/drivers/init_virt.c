#include "init_task.h"
#include "uart_driver.h"
#include "virtio_gpu_driver.h"
#include "virtio_kbd_driver.h"
#include "virtio/virtio_mmio.h"

/* The part of init for a machine of virtio devices and a 16550 serial port (QEMU's virt):
 * a virtio input device types the console, a virtio GPU is the display, and the serial
 * port's receiver types the console where there is no keyboard. Whether an input device
 * is a keyboard its driver finds out, once it has begun to drive it. */
bool init_machine_driver(const struct exo_device *device, volatile uint32_t *registers,
                         struct init_driver *driver) {
    if (device->kind == EXO_DEVICE_SERIAL_16550) {
        init_driver_set(driver, uart_driver_task, "uart_driver", false, true, false);
        return true;
    }
    if (device->kind != EXO_DEVICE_VIRTIO_MMIO || !registers ||
        reg_read(registers, REG_MAGIC) != VIRTIO_MAGIC) return false;
    switch (reg_read(registers, REG_DEVICE_ID)) {
    case VIRTIO_DEVICE_INPUT:
        init_driver_set(driver, virtio_kbd_driver_task, "virtio_kbd", false, true, true);
        return true;
    case VIRTIO_DEVICE_GPU:
        init_driver_set(driver, virtio_gpu_driver_task, "virtio_gpu", true, true, true);
        return true;
    default:
        return false;
    }
}
