#include "clock.h"
#include "entropy.h"
#include "machine_counter.h"

/* The kernel clock of a machine with a counter that states its own rate. */
#define MICROSECONDS 1000000ULL

static uint64_t ticks_per_second;
static uint64_t first_tick;

bool arch_clock_init(void) {
    uint64_t frequency = machine_counter_rate();
    /* Slower than a tick a microsecond, the clock could not time what the kernel times;
     * and a machine that does not say reads 0. */
    if (frequency < MICROSECONDS) return false;
    ticks_per_second = frequency;
    first_tick = machine_counter();
    return true;
}

uint64_t arch_clock_us(void) {
    uint64_t ticks = machine_counter() - first_tick;
    /* Whole seconds and the rest apart, so that the product cannot overflow. */
    return ticks / ticks_per_second * MICROSECONDS +
           ticks % ticks_per_second * MICROSECONDS / ticks_per_second;
}

uint64_t arch_clock_cycles_per_us(void) {
    return ticks_per_second / MICROSECONDS;
}

/* What the entropy pool is stirred with between its hardware samples: the same counter. */
uint64_t arch_entropy_counter(void) {
    return machine_counter();
}
