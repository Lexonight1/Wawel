#ifndef _ARCH_RISCV64_MACHINE_H_
#define _ARCH_RISCV64_MACHINE_H_

#include <stdbool.h>
#include <stdint.h>
#include "devicetree/machine_tree.h"

/* What the firmware hands the kernel on RISC-V, as the entry stub (entry.S) stores it.
 * Everything else the boot needs is read from the device tree when it is asked for. To
 * the rest of the kernel struct boot_info is an incomplete type. */
struct boot_info {
    uint64_t    hart; /* the ID of the hart the kernel was entered on */
    const void *fdt;  /* the device tree */
};
extern struct boot_info riscv_boot_info;

/* What every CPU sets for itself before it runs anything: no supervisor access to user
 * pages outside the window, the time CSR readable by tasks, and the interrupt by which
 * another CPU asks for this one let through. */
void riscv_cpu_setup(void);

/* How fast the time CSR counts, once arch_clock_init() has read it from the tree. */
uint64_t riscv_ticks_per_second(void);

/* The machine's serial port, a 16550 UART, from the device tree: where its registers are
 * and which interrupt line it raises. False if the tree has none whose registers start a
 * page among the device addresses the kernel maps. */
bool riscv_serial_port(uint64_t *registers, uint64_t *line);

#endif /* !_ARCH_RISCV64_MACHINE_H_ */
