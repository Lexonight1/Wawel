#ifndef _EXO_TRAP_POLICY_H_
#define _EXO_TRAP_POLICY_H_

#include <stdbool.h>
#include <stdint.h>

struct trapframe;

/* What an architecture's trap handler calls for everything that is not a syscall
 * (syscall.h has exo_syscall_enter() for those). With these, a handler decides only
 * which kind of trap it took; what happens next is the same on every machine. Each
 * returns the frame to resume, as the scheduler gives it: 0 means this CPU has nothing
 * to run. The caller holds the kernel lock, except where noted. */

/* The periodic tick, on the one CPU that takes it: time the disk request in flight, send
 * the other CPUs that need a time slice to the scheduler, reschedule this one, and pause
 * the tick (arch_tick_set()) when nothing needs it any more. `frame` is the saved frame
 * of what this CPU was running. */
uint64_t exo_timer_tick(uint64_t frame);

/* What the architecture knows about a CPU exception. */
struct exo_fault {
    uint64_t    number;      /* the architecture's number for it */
    const char *name;        /* its name, or 0 */
    uint64_t    code;        /* the architecture's error code, 0 if it has none */
    uint64_t    pc;          /* where it happened */
    uint64_t    address;     /* what could not be accessed, if has_address */
    bool        has_address;
};

/* The task whose saved frame is `tf` took a CPU exception in user mode. Reports it on
 * the console under "FAULT CONTAINMENT" and ends the task; the system carries on. */
uint64_t exo_user_fault(struct trapframe *tf, const struct exo_fault *fault);

/* The task whose saved frame is `tf` took the exception its CPU raises for a
 * floating-point instruction while the registers are off: give it the registers and have
 * it try again. If it had them already, or there are none to give, the instruction is one
 * this CPU refuses, and that is the task's fault as above. So an architecture may come
 * here with any exception such an instruction could have raised, without reading it. */
uint64_t exo_fpu_first_use(struct trapframe *tf, const struct exo_fault *fault);

/* A CPU exception in kernel mode: the kernel's own state cannot be trusted. Reports it
 * under "KERNEL RING-0 EXCEPTION" and stops every CPU. Call it WITHOUT the kernel lock:
 * the faulting CPU may be holding it, and waiting for it would hang with no report.
 *
 * Every test suite treats those two quoted texts as a failure, which is why they are
 * printed here and not by each architecture. */
void exo_kernel_fault(const struct exo_fault *fault) __attribute__((noreturn));

#endif /* !_EXO_TRAP_POLICY_H_ */
