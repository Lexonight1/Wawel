#ifndef _PORTS_OUTBOUND_ENTROPY_H_
#define _PORTS_OUTBOUND_ENTROPY_H_

#include <stdbool.h>
#include <stdint.h>

/* 64 random bits from the kernel's entropy pool (kernel/stack_chk.c), for a task that
 * asks (SYS_ENTROPY). No two calls return related values, and none says anything about
 * the pool. Call with the kernel lock held. */
uint64_t exo_get_random64(void);

/* What the architecture contributes to that pool. */

/* The CPU's cycle counter, uncalibrated: a different value on every call, and weak on
 * its own. Usable before arch_clock_init(). */
uint64_t arch_entropy_counter(void);
/* 64 bits from the CPU's hardware random generator (RDRAND on x86_64). False if the CPU
 * has none or it did not deliver. */
bool arch_entropy_hardware(uint64_t *out);

#endif /* !_PORTS_OUTBOUND_ENTROPY_H_ */
