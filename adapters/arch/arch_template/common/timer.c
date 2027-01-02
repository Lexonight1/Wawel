#include <stdbool.h>
#include "arch_init.h"
#include "clock.h"
#include "machine.h"
#include "machine_counter.h"
#include "timer.h"

/* The periodic tick, on the boot CPU alone: it tells the others. Each tick asks for the
 * next. */
static uint64_t period; /* in ticks of the machine's counter */
static bool tick_enabled;

static void ask_for_next(void) {
#error "blank: a timer interrupt at machine_counter() + period; asking takes a pending one away"
}

static void tick_let_through(bool on) {
#error "blank: mask the timer's interrupt, or stop the timer"
}

uint64_t machine_counter_rate(void) {
#error "blank: from the CPU or the device tree, in ticks a second; 0 if neither says, which stops the boot"
    return 0;
}

void arch_tick_init(uint32_t hz) {
    period = machine_counter_rate() / (hz ? hz : 100);
    tick_enabled = true;
    ask_for_next();
    tick_let_through(true);
}

void newcpu_tick_taken(void) {
    ask_for_next();
}

/* An idle machine takes no tick at all. */
void arch_tick_set(bool enabled) {
    if (enabled == tick_enabled) return;
    tick_enabled = enabled;
    if (enabled) ask_for_next();
    tick_let_through(enabled);
}
