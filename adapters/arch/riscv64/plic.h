#ifndef _ARCH_RISCV64_PLIC_H_
#define _ARCH_RISCV64_PLIC_H_

#include <stdbool.h>
#include <stdint.h>

/* The machine's interrupt controller for devices (the RISC-V Platform-Level Interrupt
 * Controller). A device's interrupt line stays raised until its driver has served the
 * device. Most drivers are tasks: a line that has interrupted is then held back, which
 * the controller does for as long as the interrupt is claimed and not completed, until
 * the driver says it is done (SYS_IRQ_DONE). The boot disk's driver is in the kernel and
 * serves its device before the trap returns, so its line is completed there. */

/* Find the controller in the device tree and let it interrupt this CPU. False if the
 * tree has none this kernel can use; then no device interrupts. */
bool riscv_plic_init(void);
/* Let interrupt line `line` through. False if there is no controller or no such line. */
bool riscv_plic_enable(uint32_t line);
/* The line that is interrupting, now held back; 0 if none is. */
uint32_t riscv_plic_claim(void);
/* The line's device has been served: it may interrupt again. */
void riscv_plic_complete(uint32_t line);

#endif /* !_ARCH_RISCV64_PLIC_H_ */
