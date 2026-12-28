#ifndef _EXO_TRACE_H_
#define _EXO_TRACE_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* A flight recorder: what the kernel did, in the order it did it, kept in a ring of the
 * last EXO_TRACE_EVENTS events. It exists only in a build with -DEXO_TRACE. In any other
 * build exo_trace() is nothing at all, its arguments are not evaluated, and trace.c is
 * empty: the kernel is the same bytes as one that never heard of it.
 *
 * There is one ring for all CPUs. Every place that records holds the kernel lock, so the
 * ring's order is the order things happened in across the whole machine, with no clock
 * to trust for it and nothing to sort (FreeBSD's KTR is built the same way; Linux's
 * tracer has a ring for each CPU because its writers take no lock: reference/trace.md).
 * A place that runs without the kernel lock must not record.
 *
 * A trace build shows every task's syscalls and their first arguments to whoever holds
 * the right to inspect tasks. It is a test build, like every other -DEXO_ flag. */
enum exo_trace_type {
    EXO_TRACE_HEADER,        /* the first event of a read-out: arg0 = ticks of the counter in a
                              * microsecond, arg1 = events lost to overwriting since the last */
    EXO_TRACE_SYSCALL_ENTER, /* arg0 = the syscall's number, arg1 = its first argument */
    EXO_TRACE_SYSCALL_EXIT,  /* arg0 = the number, arg1 = the result; only for a call that
                              * returned to its caller at once: one that blocked, yielded or
                              * ended the task is followed by a switch instead */
    EXO_TRACE_SWITCH,        /* this CPU runs `task` from here on (0: nobody, it idles); arg0 =
                              * whom it ran before (0: nobody), arg1 = the time slice its walk
                              * of the round stands on */
    EXO_TRACE_TICK,          /* the periodic tick, on the CPU that takes it */
    EXO_TRACE_IRQ,           /* a device's interrupt for a driver task: arg0 = the line */
    EXO_TRACE_SYNC_SEND,     /* a synchronous message of `task` reached its receiver, arg0. It
                              * is recorded where it is delivered: in the sender's call if
                              * the receiver was waiting, in the receiver's if the sender was */
    EXO_TRACE_SYNC_REPLY,    /* `task` replied to one: arg0 = the task it replied to */
    EXO_TRACE_SYNC_ERROR,    /* `task`'s wait, for a receiver, a message or a reply, was ended
                              * with an error by something another task did: arg0 = the error */
    EXO_TRACE_MAILBOX_SEND,  /* `task` (0: the kernel) put a capability in a mailbox: arg0 =
                              * the receiver, arg1 = the capability */
    EXO_TRACE_USER,          /* a task's own stamp (SYS_TRACE): arg0 = its tag, arg1 = its value */
};

/* Copied to user programs as it is. `time` is the CPU's counter, the one the kernel clock
 * counts by: the header says how many of its ticks make a microsecond. */
struct exo_trace_event {
    uint64_t time;
    uint64_t arg0;
    uint64_t arg1;
    uint32_t task; /* the task the event is about; 0 where it is no task's doing */
    uint16_t cpu;  /* the CPU that recorded it */
    uint16_t type; /* enum exo_trace_type */
};
_Static_assert(sizeof(struct exo_trace_event) == 32, "copied to user programs: no padding");

#define EXO_TRACE_EVENTS   4096U
#define EXO_TRACE_READ_MAX 256U  /* events one SYS_TRACE_READ hands out, at most */

#ifdef EXO_TRACE
/* Record an event, unless a read-out is under way. Call with the kernel lock held. */
void exo_trace(enum exo_trace_type type, uint32_t task, uint64_t arg0, uint64_t arg1);
/* Take the oldest event out. The first take of a read-out stops the recording and gives
 * the header; false when the ring holds no more. Recording stays stopped until
 * exo_trace_resume(): what a reader does to print an event must not become events. */
bool exo_trace_take(struct exo_trace_event *out);
void exo_trace_resume(void);
#else
#define exo_trace(type, task, arg0, arg1) ((void)0)
#endif

#endif /* !_EXO_TRACE_H_ */
