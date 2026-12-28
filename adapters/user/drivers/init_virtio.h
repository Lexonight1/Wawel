#ifndef _ADAPTERS_USER_DRIVERS_INIT_VIRTIO_H_
#define _ADAPTERS_USER_DRIVERS_INIT_VIRTIO_H_

#include "init_task.h"
#include "virtio_gpu_driver.h"
#include "virtio_kbd_driver.h"
#include "virtio/virtio_mmio.h"

/* The built-in driver for a virtio device, for the part of init of a machine that has
 * such devices: a virtio input device types the console and a virtio GPU is the
 * display. Whether an input device is a keyboard its driver finds out, once it has
 * begun to drive it. */
static inline bool init_virtio_driver(const struct exo_device *device, volatile uint32_t *registers,
                                      struct init_driver *driver) {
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

#endif /* !_ADAPTERS_USER_DRIVERS_INIT_VIRTIO_H_ */
