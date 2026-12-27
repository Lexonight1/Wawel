#ifndef _CORE_SMP_KERNEL_LOCK_H_
#define _CORE_SMP_KERNEL_LOCK_H_

#include "smp.h"
#include "sched/sched.h"

/* The kernel lock: one spinlock that serializes all trap and syscall handling. Every
 * architecture's trap handler takes it the same way, so the protocol is here and not in
 * an adapter. Inline, because every syscall takes and releases it. */
extern exo_spinlock_t exo_kernel_lock_word;

static inline void exo_kernel_lock(void) {
    exo_spin_lock(&exo_kernel_lock_word);
}

static inline void exo_kernel_unlock(void) {
    exo_spin_unlock(&exo_kernel_lock_word);
}

/* A CPU enters the kernel for a trap: take the lock, then tell the scheduler this CPU is
 * off the stack of whatever task it last switched away from. */
static inline void exo_kernel_enter(void) {
    exo_kernel_lock();
    sched_cpu_resumed();
}

/* The CPU is about to return from the trap and has already moved to the stack of what
 * it will run next (a task's, or its idle stack). Only now is the task it left free to
 * run elsewhere. */
static inline void exo_kernel_leave(void) {
    sched_cpu_resumed();
    exo_kernel_unlock();
}

/* For a CPU that has found the kernel's own state untrustworthy: take the lock and
 * never give it back, so that no other CPU runs kernel code. Does not wait for the
 * lock first: this CPU may be the one holding it. */
void exo_kernel_lock_forever(void) __attribute__((noreturn));

#endif /* !_CORE_SMP_KERNEL_LOCK_H_ */
