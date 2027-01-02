#ifndef _ARCH_RISCV_COMMON_MACHINE_H_
#define _ARCH_RISCV_COMMON_MACHINE_H_

#include <stdbool.h>
#include <stdint.h>
#include "machine_tree.h"

/* What the firmware hands the kernel on RISC-V, as the entry stub (boot_entry.S) stores it.
 * Everything else the boot needs is read from the device tree when it is asked for. To
 * the rest of the kernel struct boot_info is an incomplete type. */
struct boot_info {
    uintptr_t   hart; /* the ID of the hart the kernel was entered on */
    const void *fdt;  /* the device tree */
};
extern struct boot_info riscv_boot_info;

/* Has this machine the floating-point registers of the D extension? Read from the boot
 * hart's "riscv,isa" by arch_cpu_init() and taken to be every hart's. */
extern bool riscv_has_fpu;

/* What every CPU sets for itself before it runs anything: no supervisor access to user
 * pages outside the window, the floating-point registers off, the time CSR readable by
 * tasks, and the interrupt by which another CPU asks for this one let through. */
void riscv_cpu_setup(void);

#endif /* !_ARCH_RISCV_COMMON_MACHINE_H_ */
