#ifndef _ARCH_RISCV_COMMON_TIME_CSR_H_
#define _ARCH_RISCV_COMMON_TIME_CSR_H_

#include <stdint.h>

/* The CPU's free-running counter (the time CSR), in ticks of the device tree's
 * /cpus/timebase-frequency. The kernel reads it, and lets every task read it. */
static inline uint64_t riscv_time(void) {
#if __riscv_xlen == 64
    uint64_t now;
    __asm__ volatile ("rdtime %0" : "=r"(now));
    return now;
#else
    /* It has 64 bits here too, read in halves: the low one counts for nothing if the high
     * one moved meanwhile. */
    uint32_t high, low, again;
    do {
        __asm__ volatile ("rdtimeh %0\n rdtime %1\n rdtimeh %2" : "=&r"(high), "=&r"(low), "=r"(again));
    } while (high != again);
    return (uint64_t)high << 32 | low;
#endif
}

#endif /* !_ARCH_RISCV_COMMON_TIME_CSR_H_ */
