#ifndef _ARCH_AARCH64_MACHINE_H_
#define _ARCH_AARCH64_MACHINE_H_

#include <stdbool.h>
#include <stdint.h>
#include "devicetree/machine_tree.h"

/* What the kernel is handed on 64-bit ARM, as the entry stub (entry.S) stores it: one
 * word. Everything else the boot needs is read from the device tree when it is asked
 * for. To the rest of the kernel struct boot_info is an incomplete type. */
struct boot_info {
    uint64_t x0; /* the address of the device tree from a Linux-protocol boot loader; 0 from
                  * the emulator's loader of an ELF image, which leaves it at the start of RAM */
};
extern struct boot_info aarch64_boot_info;

/* Does this CPU forbid the kernel a task's pages outside the access window (PAN)? Set
 * by arch_cpu_init(); the window (user_access_arch.h) does nothing where it is false. */
extern bool aarch64_pan;

/* The machine's serial port, a PL011, from the device tree: where its registers are and
 * which interrupt line it raises (0 if the tree names none). False if the tree has no
 * such port whose registers start a page among the device addresses the kernel maps. */
bool aarch64_serial_port(uint64_t *registers, uint32_t *line);

/* What every CPU sets up for itself before it takes a trap from user mode. */
void aarch64_cpu_setup(void);

#endif /* !_ARCH_AARCH64_MACHINE_H_ */
