#ifndef _ADAPTERS_USER_DRIVERS_INIT_TASK_H_
#define _ADAPTERS_USER_DRIVERS_INIT_TASK_H_

#include <stdbool.h>
#include <stdint.h>
#include "devices.h"

/* The first task: entry of the built-in user-mode program that is handed the machine and
 * sets it up (init_task.c). */
void init_task(void);

/* A built-in driver for one of the machine's devices, as init starts it. Every driver is
 * handed its device's interrupt line and one shared frame: the console input ring if it
 * types, the display's text cells if it draws. */
struct init_driver {
    void (*entry)(void);
    const char *name;
    bool draws;         /* the display's driver; otherwise the console input's */
    bool registers;     /* it is handed the page of its device's registers */
    bool queue;         /* it is handed its device's queue, which the kernel keeps, instead */
};

/* Fill `driver` in, a field at a time: a built-in driver has no memcpy() to copy a
 * structure with, and the compiler would call one. */
static inline void init_driver_set(struct init_driver *driver, void (*entry)(void), const char *name,
                                   bool draws, bool registers, bool queue) {
    driver->entry = entry;
    driver->name = name;
    driver->draws = draws;
    driver->registers = registers;
    driver->queue = queue;
}

/* The machine's part of init, one file a kind of machine (init_pc.c, init_virt.c): the
 * built-in driver for `device`, if this machine has one. The device list says what a
 * device is; init maps nothing to find out. */
bool init_machine_driver(const struct exo_device *device, struct init_driver *driver);

#endif /* !_ADAPTERS_USER_DRIVERS_INIT_TASK_H_ */
