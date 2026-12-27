#ifndef BENCH_COMMON_H
#define BENCH_COMMON_H

#include <stdint.h>
#include "exo_user.h"

#define BENCH_PHASES 4
#define BENCH_SETTLE_MS 50U
#define BENCH_HOST_READS 16U

struct bench_ctl {
    volatile uint32_t ready;
    volatile uint32_t phase; /* 0 = not measuring */
    volatile uint32_t stop;
    volatile uint32_t started_phase;
    volatile uint32_t completed_phase;
    volatile uint64_t max_cycles[BENCH_PHASES];
    volatile uint64_t samples[BENCH_PHASES];
    volatile uint64_t probe_tsc_cycles[BENCH_PHASES];
};

/* Shell sort, ascending. */
static inline void bench_sort(uint64_t *values, uint32_t count) {
    for (uint32_t gap = count / 2; gap; gap /= 2)
        for (uint32_t i = gap; i < count; i++) {
            uint64_t value = values[i];
            uint32_t j = i;
            for (; j >= gap && values[j - gap] > value; j -= gap) values[j] = values[j - gap];
            values[j] = value;
        }
}

/* How fast the host CPU under this virtual CPU is running: the median, over `count`
 * samples kept in `scratch`, of what BENCH_HOST_READS readings of the cycle counter cost
 * in cycles. No syscall and no kernel code is in it, so from one boot to the next it
 * differs only with the host; tests/bench_host.py leaves out a boot where it is high.
 *
 * The CPU is kept busy first. Under a hypervisor an idle virtual CPU's host core is
 * asleep, and for the first millisecond or two after it wakes it runs below its speed. */
static inline uint64_t bench_host_cycles(uint64_t *scratch, uint32_t count) {
    for (uint64_t settled = exo_deadline_ms(BENCH_SETTLE_MS); !exo_deadline_passed(settled);) {}
    for (uint32_t i = 0; i < count; i++) {
        uint64_t begin = exo_arch_cycles(), end = begin;
        for (uint32_t reads = 1; reads < BENCH_HOST_READS; reads++) end = exo_arch_cycles();
        scratch[i] = end - begin;
    }
    bench_sort(scratch, count);
    return scratch[count / 2];
}

#endif
