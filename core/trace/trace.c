#include "trace/trace.h"

#ifdef EXO_TRACE
#include "clock.h"
#include "entropy.h"
#include "smp.h"

static struct exo_trace_event ring[EXO_TRACE_EVENTS];
static uint64_t recorded;   /* events ever put in the ring */
static uint64_t taken;      /* the oldest event still in it: handed out, or overwritten */
static uint64_t lost;       /* overwritten before anyone read them, since the last header */
static bool reading;        /* a read-out is under way: nothing is recorded */

void exo_trace(enum exo_trace_type type, uint32_t task, uint64_t arg0, uint64_t arg1) {
    if (reading) return;
    ring[recorded % EXO_TRACE_EVENTS] = (struct exo_trace_event){
        .time = arch_entropy_counter(), .arg0 = arg0, .arg1 = arg1,
        .task = task, .cpu = (uint16_t)arch_cpu_id(), .type = (uint16_t)type,
    };
    recorded++;
    if (recorded - taken > EXO_TRACE_EVENTS) {
        /* The ring was full: the event just written lies where the oldest was. */
        taken = recorded - EXO_TRACE_EVENTS;
        lost++;
    }
}

bool exo_trace_take(struct exo_trace_event *out) {
    if (!reading) {
        reading = true;
        *out = (struct exo_trace_event){
            .time = arch_entropy_counter(), .arg0 = arch_clock_cycles_per_us(), .arg1 = lost,
            .cpu = (uint16_t)arch_cpu_id(), .type = EXO_TRACE_HEADER,
        };
        lost = 0;
        return true;
    }
    if (taken == recorded) return false;
    *out = ring[taken++ % EXO_TRACE_EVENTS];
    return true;
}

void exo_trace_resume(void) {
    reading = false;
}
#endif
