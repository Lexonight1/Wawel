#ifndef _ARCH_NEWCPU_COMMON_MACHINE_H_
#define _ARCH_NEWCPU_COMMON_MACHINE_H_

#include <stdbool.h>
#include <stdint.h>
#include "machine_tree.h"

/* What the kernel is handed, as the entry stub (boot_entry.S) stores it. To the rest of the
 * kernel struct boot_info is an incomplete type. */
struct boot_info {
#error "blank: what the firmware gives"
    const void *fdt; /* the device tree */
};
extern struct boot_info newcpu_boot_info;

/* Has this machine the floating-point registers fpu.c keeps? Set by arch_cpu_init() and
 * taken to be every CPU's. */
extern bool newcpu_has_fpu;

/* What every CPU sets for itself before it runs anything. */
void newcpu_cpu_setup(void);

#endif /* !_ARCH_NEWCPU_COMMON_MACHINE_H_ */
