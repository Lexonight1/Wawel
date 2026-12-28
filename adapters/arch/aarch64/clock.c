#include "clock.h"
#include "entropy.h"
#include "sysreg.h"

/* The kernel clock is the CPU's generic timer: a counter that every CPU reads the same
 * (CNTVCT_EL0) and that runs at the rate the CPU itself states (CNTFRQ_EL0), with
 * interrupts on or off. Nothing has to be measured. */
#define MICROSECONDS 1000000ULL

static uint64_t ticks_per_second;
static uint64_t first_tick;

bool arch_clock_init(void) {
    uint64_t frequency = sysreg_read(CNTFRQ_EL0);
    /* Slower than a tick a microsecond, the clock could not time what the kernel times;
     * and a CPU whose firmware never wrote the register reads 0. */
    if (frequency < MICROSECONDS) return false;
    ticks_per_second = frequency;
    first_tick = sysreg_read(CNTVCT_EL0);
    return true;
}

uint64_t arch_clock_us(void) {
    uint64_t ticks = sysreg_read(CNTVCT_EL0) - first_tick;
    /* Whole seconds and the rest apart, so that the product cannot overflow. */
    return ticks / ticks_per_second * MICROSECONDS +
           ticks % ticks_per_second * MICROSECONDS / ticks_per_second;
}

uint64_t arch_clock_cycles_per_us(void) {
    return ticks_per_second / MICROSECONDS;
}

/* What the entropy pool is stirred with between its hardware samples: the same counter. */
uint64_t arch_entropy_counter(void) {
    return sysreg_read(CNTVCT_EL0);
}
