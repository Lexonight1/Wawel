#include "arch_init.h"
#include "clock.h"
#include "console.h"
#include "context.h"
#include "devices.h"
#include "gic.h"
#include "machine_counter.h"
#include "sysreg.h"
#include "timer.h"

/* The periodic tick is the CPU's virtual timer, the one that counts what the kernel
 * clock reads (CNTVCT_EL0): it raises its line when the counter reaches a value, and
 * stays raised until it is given a new value or turned off. So each tick asks for the
 * next. */
#define TIMER_ON 1ULL /* CNTV_CTL_EL0: enabled, its interrupt not masked */

static uint64_t period;   /* in ticks of the counter */
static uint32_t timer_line;
static bool tick_enabled;

static void ask_for_next(void) {
    sysreg_write(CNTV_TVAL_EL0, period); /* the counter's value now, plus this */
}

/* The CPU states the rate itself; one whose firmware never wrote the register reads 0. */
uint64_t machine_counter_rate(void) {
    return sysreg_read(CNTFRQ_EL0);
}

void arch_tick_init(uint32_t hz) {
    period = machine_counter_rate() / (hz ? hz : 100);
    timer_line = arm_timer_line();
    if (!arch_irq_line_open(timer_line)) {
        /* Without a tick no time slice ends and no disk request times out. */
        kprint("[TICK] FATAL: the timer's interrupt line cannot be let through.\n");
        arch_halt_forever();
    }
    tick_enabled = true;
    ask_for_next();
    sysreg_write(CNTV_CTL_EL0, TIMER_ON);
}

bool arm_tick_taken(uint32_t line) {
    if (!line || line != timer_line) return false;
    ask_for_next();
    return true;
}

/* Paused, the timer is off and raises nothing; resumed, it starts a whole period. */
void arch_tick_set(bool enabled) {
    if (enabled == tick_enabled) return;
    tick_enabled = enabled;
    if (enabled) ask_for_next();
    sysreg_write(CNTV_CTL_EL0, enabled ? TIMER_ON : 0);
}
