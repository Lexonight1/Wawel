#include "init_task.h"
#include "kbd_driver.h"

/* A PC's part of init: its keyboard is a PS/2 one. Its display needs no driver. */
bool init_machine_driver(const struct exo_device *device, volatile uint32_t *registers,
                         struct init_driver *driver) {
    (void)registers;
    if (device->kind != EXO_DEVICE_PS2_KEYBOARD) return false;
    init_driver_set(driver, kbd_driver_task, "kbd_driver", false, false, false);
    return true;
}
