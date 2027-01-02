#ifndef _ARCH_ARM_COMMON_COUNTER_ARCH_H_
#define _ARCH_ARM_COMMON_COUNTER_ARCH_H_

#include "sysreg.h"

/* ARM's half of machine_counter.h: the virtual counter of the CPU's generic timer, which
 * every CPU reads the same. */
static inline uint64_t machine_counter(void) {
    return sysreg_read(CNTVCT_EL0);
}

#endif /* !_ARCH_ARM_COMMON_COUNTER_ARCH_H_ */
