#include "clock.h"
#include "entropy.h"
#include "csr.h"
#include "machine.h"

/* The kernel clock is the time CSR: a counter that every hart reads the same and that
 * runs at the rate the device tree states (/cpus/timebase-frequency), with interrupts
 * on or off. Nothing has to be measured. */
#define MICROSECONDS 1000000ULL

static uint64_t ticks_per_second;
static uint64_t first_tick;

bool arch_clock_init(void) {
    const struct fdt *fdt = machine_fdt();
    uint64_t frequency;
    /* Slower than a tick a microsecond, the clock could not time what the kernel times. */
    if (!fdt || !fdt_property_number(fdt, fdt_node(fdt, "/cpus"), "timebase-frequency", &frequency) ||
        frequency < MICROSECONDS) return false;
    ticks_per_second = frequency;
    first_tick = riscv_time();
    return true;
}

uint64_t arch_clock_us(void) {
    uint64_t ticks = riscv_time() - first_tick;
    /* Whole seconds and the rest apart, so that the product cannot overflow. */
    return ticks / ticks_per_second * MICROSECONDS +
           ticks % ticks_per_second * MICROSECONDS / ticks_per_second;
}

uint64_t arch_clock_cycles_per_us(void) {
    return ticks_per_second / MICROSECONDS;
}

/* What the entropy pool is stirred with between its hardware samples: the same counter. */
uint64_t arch_entropy_counter(void) {
    return riscv_time();
}

uint64_t riscv_ticks_per_second(void) {
    return ticks_per_second;
}
