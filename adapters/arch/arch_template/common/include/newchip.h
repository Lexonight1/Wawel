#ifndef _ARCH_NEWCPU_COMMON_NEWCHIP_H_
#define _ARCH_NEWCPU_COMMON_NEWCHIP_H_

#include <stdbool.h>
#include <stdint.h>

/* The machine's interrupt controller for devices. A line that has interrupted is held back
 * until its driver, a task, says it has served the device. */

/* Find the controller and let it interrupt this CPU. False if the machine has none this
 * kernel can use; then no device interrupts. */
bool newchip_init(void);
/* The line that is interrupting, now held back; 0 if none is. */
uint32_t newchip_claim(void);
/* The other two are arch_irq_line_open() (ports/outbound/devices.h) and
 * machine_line_served() (machine_tree.h), the same on every such machine. */

#endif /* !_ARCH_NEWCPU_COMMON_NEWCHIP_H_ */
