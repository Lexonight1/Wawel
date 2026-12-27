#ifndef _ADAPTERS_USER_DRIVERS_UART_DRIVER_H_
#define _ADAPTERS_USER_DRIVERS_UART_DRIVER_H_

/* The console's input on a machine whose console is a serial port: entry of the built-in
 * user-mode driver for the receiver of a 16550 UART. */
void uart_driver_task(void);

#endif /* !_ADAPTERS_USER_DRIVERS_UART_DRIVER_H_ */
