#ifndef _ADAPTERS_USER_DRIVERS_PL011_DRIVER_H_
#define _ADAPTERS_USER_DRIVERS_PL011_DRIVER_H_

/* The console's input on a machine whose console is a PL011 serial port: entry of the
 * built-in user-mode driver for its receiver. */
void pl011_driver_task(void);

#endif /* !_ADAPTERS_USER_DRIVERS_PL011_DRIVER_H_ */
