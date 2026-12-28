/* Host test of the flight recorder's ring (core/trace/trace.c): the order events come
 * out in, what a full ring loses and says it lost, and that a read-out stops the
 * recording until the reader lets it go on. */
#define EXO_TRACE
#include <assert.h>
#include <stdio.h>
#include "../core/trace/trace.c"

static uint64_t counter = 1000, this_cpu;
uint64_t arch_entropy_counter(void) { return counter++; }
uint64_t arch_clock_cycles_per_us(void) { return 2400; }
uint32_t arch_cpu_id(void) { return (uint32_t)this_cpu; }

/* Take one event, which must be there and must be this one. */
static struct exo_trace_event expect(enum exo_trace_type type, uint32_t task, uint64_t arg0, uint64_t arg1) {
    struct exo_trace_event event;
    assert(exo_trace_take(&event));
    assert(event.type == type && event.task == task && event.arg0 == arg0 && event.arg1 == arg1);
    return event;
}

static void expect_empty(void) {
    struct exo_trace_event event = {.time = 77};
    assert(!exo_trace_take(&event) && event.time == 77); /* and nothing is written through it */
}

int main(void) {
    /* A read-out of an empty ring: the header alone, with the counter's rate. */
    expect(EXO_TRACE_HEADER, 0, 2400, 0);
    expect_empty();
    exo_trace_resume();

    /* Events come out oldest first, each as it was recorded, on the CPU that recorded it
     * and at the time it did. */
    this_cpu = 3;
    uint64_t began = counter;
    exo_trace(EXO_TRACE_SYSCALL_ENTER, 7, 19, 0xABCDEF0123456789ULL);
    this_cpu = 0;
    exo_trace(EXO_TRACE_SWITCH, 9, 7, 31);
    exo_trace(EXO_TRACE_USER, 0xFFFFFFFFU, ~0ULL, 1);
    struct exo_trace_event header = expect(EXO_TRACE_HEADER, 0, 2400, 0);
    assert(header.time == began + 3 && header.cpu == 0);
    struct exo_trace_event first = expect(EXO_TRACE_SYSCALL_ENTER, 7, 19, 0xABCDEF0123456789ULL);
    assert(first.time == began && first.cpu == 3);
    struct exo_trace_event second = expect(EXO_TRACE_SWITCH, 9, 7, 31);
    assert(second.time == began + 1 && second.cpu == 0);
    expect(EXO_TRACE_USER, 0xFFFFFFFFU, ~0ULL, 1);
    expect_empty();

    /* While a read-out is under way nothing is recorded, however often the reader asks:
     * what it does to print an event must not become events. */
    exo_trace(EXO_TRACE_TICK, 0, 0, 0);
    expect_empty();
    exo_trace(EXO_TRACE_TICK, 0, 0, 0);
    expect_empty();
    exo_trace_resume();
    expect(EXO_TRACE_HEADER, 0, 2400, 0);
    expect_empty();
    exo_trace_resume();
    exo_trace_resume(); /* resuming what is not stopped changes nothing */

    /* A read-out in two parts: what was not taken waits, and nothing joins it. */
    for (uint32_t i = 0; i < 5; i++) exo_trace(EXO_TRACE_IRQ, 0, i, 0);
    expect(EXO_TRACE_HEADER, 0, 2400, 0);
    expect(EXO_TRACE_IRQ, 0, 0, 0);
    expect(EXO_TRACE_IRQ, 0, 1, 0);
    exo_trace(EXO_TRACE_IRQ, 0, 99, 0);
    for (uint32_t i = 2; i < 5; i++) expect(EXO_TRACE_IRQ, 0, i, 0);
    expect_empty();
    exo_trace_resume();

    /* A full ring keeps the newest events, and the next header says how many it lost. */
    for (uint64_t i = 0; i < EXO_TRACE_EVENTS; i++) exo_trace(EXO_TRACE_USER, 1, i, 0);
    expect(EXO_TRACE_HEADER, 0, 2400, 0);                 /* exactly full: nothing lost */
    for (uint64_t i = 0; i < EXO_TRACE_EVENTS; i++) expect(EXO_TRACE_USER, 1, i, 0);
    expect_empty();
    exo_trace_resume();
    for (uint64_t i = 0; i < EXO_TRACE_EVENTS + 3; i++) exo_trace(EXO_TRACE_USER, 2, i, 0);
    expect(EXO_TRACE_HEADER, 0, 2400, 3);
    for (uint64_t i = 3; i < EXO_TRACE_EVENTS + 3; i++) expect(EXO_TRACE_USER, 2, i, 0);
    expect_empty();
    exo_trace_resume();

    /* The count of lost events is of the time since the last header, not for ever; and
     * events left unread when the ring overflows are lost like any others. */
    exo_trace(EXO_TRACE_TICK, 0, 0, 0);
    expect(EXO_TRACE_HEADER, 0, 2400, 0);
    exo_trace_resume();                                   /* the tick was not taken */
    for (uint64_t i = 0; i < EXO_TRACE_EVENTS; i++) exo_trace(EXO_TRACE_USER, 3, i, 0);
    expect(EXO_TRACE_HEADER, 0, 2400, 1);                 /* the tick */
    expect(EXO_TRACE_USER, 3, 0, 0);
    exo_trace_resume();

    puts("Trace ring tests passed");
    return 0;
}
