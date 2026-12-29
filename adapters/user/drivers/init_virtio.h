#ifndef _ADAPTERS_USER_DRIVERS_INIT_VIRTIO_H_
#define _ADAPTERS_USER_DRIVERS_INIT_VIRTIO_H_

#include "init_task.h"
#include "virtio_gpu_driver.h"
#include "virtio_kbd_driver.h"

/* The built-in driver for a virtio device, for the part of init of a machine that has
 * such devices: a virtio input device types the console and a virtio GPU is the
 * display. The machine's device list says which a device is. Whether an input device
 * is a keyboard its driver finds out, once it has begun to drive it. */
static inline bool init_virtio_driver(const struct exo_device *device, struct init_driver *driver) {
    switch (device->kind) {
    case EXO_DEVICE_VIRTIO_INPUT:
        init_driver_set(driver, virtio_kbd_driver_task, "virtio_kbd", false, false, true);
        return true;
    case EXO_DEVICE_VIRTIO_GPU:
        init_driver_set(driver, virtio_gpu_driver_task, "virtio_gpu", true, false, true);
        return true;
    default:
        return false;
    }
}

#endif /* !_ADAPTERS_USER_DRIVERS_INIT_VIRTIO_H_ */
