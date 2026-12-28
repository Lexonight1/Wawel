#include "init_virtio.h"
#include "uart_driver.h"

/* The part of init for a machine of virtio devices and a 16550 serial port (QEMU's virt
 * for RISC-V): a virtio keyboard types the console and a virtio GPU is the display
 * (init_virtio.h), and the serial port's receiver types the console where there is no
 * keyboard. */
bool init_machine_driver(const struct exo_device *device, volatile uint32_t *registers,
                         struct init_driver *driver) {
    if (device->kind == EXO_DEVICE_SERIAL_16550) {
        init_driver_set(driver, uart_driver_task, "uart_driver", false, true, false);
        return true;
    }
    return init_virtio_driver(device, registers, driver);
}
