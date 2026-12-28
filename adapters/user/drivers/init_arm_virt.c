#include "init_virtio.h"
#include "pl011_driver.h"

/* The part of init for a machine of virtio devices and a PL011 serial port (QEMU's virt
 * for 64-bit ARM): a virtio keyboard types the console and a virtio GPU is the display
 * (init_virtio.h), and the serial port's receiver types the console where there is no
 * keyboard. */
bool init_machine_driver(const struct exo_device *device, volatile uint32_t *registers,
                         struct init_driver *driver) {
    if (device->kind == EXO_DEVICE_SERIAL_PL011) {
        init_driver_set(driver, pl011_driver_task, "pl011_driver", false, true, false);
        return true;
    }
    return init_virtio_driver(device, registers, driver);
}
