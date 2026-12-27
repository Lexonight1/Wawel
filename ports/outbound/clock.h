#ifndef _PORTS_OUTBOUND_CLOCK_H_
#define _PORTS_OUTBOUND_CLOCK_H_

#include <stdbool.h>
#include <stdint.h>

/* Monotonic time from a counter that keeps running with interrupts off (the TSC on
 * x86_64), for bounding waits by time. A wait bounded by a number of loop iterations
 * lasts a different time on every machine and emulator. */

/* Calibrate the counter. Call once on the boot CPU before anything waits; false if the
 * counter could not be calibrated, in which case no wait can be bounded. */
bool arch_clock_init(void);
/* Microseconds since arch_clock_init(). */
uint64_t arch_clock_us(void);
/* Counter cycles per microsecond, as calibrated. */
uint64_t arch_clock_cycles_per_us(void);

static inline uint64_t exo_clock_deadline_us(uint64_t us) {
    return arch_clock_us() + us;
}

static inline bool exo_clock_passed(uint64_t deadline_us) {
    return arch_clock_us() >= deadline_us;
}

/* A polled wait looks at the clock before it looks at the hardware:
 *
 *     uint64_t deadline = exo_clock_deadline_us(TIMEOUT_US);
 *     for (;;) {
 *         bool expired = exo_clock_passed(deadline);
 *         if (<the hardware is done>) return true;
 *         if (expired) return false;
 *         arch_cpu_pause();
 *     }
 *
 * In that order the hardware is always checked once more after the time is up, so a CPU
 * that was descheduled across the deadline does not report a timeout for something that
 * finished meanwhile. */

/* Busy-wait at least `us` microseconds, for the fixed delays some hardware asks for. */
void arch_cpu_pause(void);
static inline void exo_clock_delay_us(uint64_t us) {
    uint64_t deadline = exo_clock_deadline_us(us);
    while (!exo_clock_passed(deadline)) arch_cpu_pause();
}

/* The periodic tick gives running tasks their time slices and lets the block layer time
 * out a stuck request. It is paused while nothing needs it, so an idle machine takes no
 * timer interrupts, and resumed the moment something does. Call with the kernel lock
 * held. Time itself does not depend on it: arch_clock_us() keeps running. */
void arch_tick_set(bool enabled);

/* Length of each of the two waits in an EXO_CLOCK_TEST build. */
#define EXO_CLOCK_TEST_US 1000000ULL

#endif /* !_PORTS_OUTBOUND_CLOCK_H_ */
