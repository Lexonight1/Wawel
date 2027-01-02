#include <stdbool.h>
#include "arch_init.h"
#include "clock.h"
#include "csr.h"
#include "machine.h"
#include "machine_counter.h"
#include "sbi.h"
#include "timer.h"

/* The periodic tick is the supervisor timer interrupt: the firmware raises it when the
 * time CSR reaches the value last asked for (the SBI's timer extension), and asking for
 * a new value takes the pending one away. So each tick asks for the next. */
static uint64_t period;      /* in ticks of the time CSR */
static bool tick_enabled;

static void ask_for_next(void) {
    uint64_t when = machine_counter() + period;
    /* On a 32-bit CPU the upper half is an argument of its own. */
    sbi_call(SBI_TIME, SBI_TIME_SET_TIMER, (unsigned long)when, sizeof(long) < sizeof(when) ? when >> 32 : 0);
}

/* The rate of the time CSR is the device tree's to say. */
uint64_t machine_counter_rate(void) {
    const struct fdt *fdt = machine_fdt();
    uint64_t rate;
    return fdt && fdt_property_number(fdt, fdt_node(fdt, "/cpus"), "timebase-frequency", &rate) ? rate : 0;
}

void arch_tick_init(uint32_t hz) {
    period = machine_counter_rate() / (hz ? hz : 100);
    tick_enabled = true;
    ask_for_next();
    csr_set(sie, SIE_TIMER);
}

void riscv_tick_taken(void) {
    ask_for_next();
}

/* Paused, the interrupt is masked, not cancelled: the one already asked for stays
 * pending until the tick is resumed, and asking for the next takes it away. */
void arch_tick_set(bool enabled) {
    if (enabled == tick_enabled) return;
    tick_enabled = enabled;
    if (enabled) {
        ask_for_next();
        csr_set(sie, SIE_TIMER);
    } else {
        csr_clear(sie, SIE_TIMER);
    }
}
