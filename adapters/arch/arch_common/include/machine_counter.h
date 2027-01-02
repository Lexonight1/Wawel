#ifndef _ARCH_COMMON_MACHINE_COUNTER_H_
#define _ARCH_COMMON_MACHINE_COUNTER_H_

#include <stdint.h>

/* A CPU with a counter that every CPU of the machine reads the same and that runs at a
 * rate the machine states, with interrupts on or off: the kernel clock is that counter
 * (clock.c) and nothing has to be measured. */

/* The counter now. Inline, from the family's counter_arch.h. */
static inline uint64_t machine_counter(void);

/* How many times a second it counts; 0 if the machine does not say. */
uint64_t machine_counter_rate(void);

#include "counter_arch.h"

#endif /* !_ARCH_COMMON_MACHINE_COUNTER_H_ */
