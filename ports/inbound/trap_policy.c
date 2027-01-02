#include "trace/trace.h"
#include "trap_policy.h"
#include "syscall.h"
#include "block.h"
#include "clock.h"
#include "console.h"
#include "sched/sched.h"
#include "smp.h"
#include "smp/kernel_lock.h"

uint64_t exo_timer_tick(uint64_t frame) {
    exo_trace(EXO_TRACE_TICK, 0, 0, 0);
    sched_tick_begin();
    block_irq_tick();

    uint32_t cpu_count = arch_cpu_count();
    if (cpu_count > EXO_MAX_CPUS) cpu_count = EXO_MAX_CPUS;
    uint32_t this_cpu = arch_cpu_id();
    for (uint32_t cpu = 0; cpu < cpu_count; cpu++) {
        if (cpu != this_cpu && sched_tick_needed(cpu)) arch_send_ipi(cpu, EXO_IPI_RESCHEDULE);
    }

    uint64_t next = sched_schedule(frame);
    /* Nothing runs, nothing waits for a CPU and no disk request is in flight: stop
     * ticking until something does. Waking a task or submitting a request resumes it. */
    if (!sched_any_tick_needed() && !block_irq_busy()) {
        sched_report_stranded();
        arch_tick_set(false);
    }
    return next;
}

/* " took exception N (name) at pc=... [address=...] code=..." */
static void print_fault(const struct exo_fault *fault) {
    kprint(" took exception ");
    kprint_hex(fault->number);
    if (fault->name) {
        kprint(" (");
        kprint(fault->name);
        kprint(")");
    }
    kprint(" at pc=");
    kprint_hex(fault->pc);
    if (fault->has_address) {
        kprint(" address=");
        kprint_hex(fault->address);
    }
    kprint(" code=");
    kprint_hex(fault->code);
    kprint("\n");
}

uint64_t exo_user_fault(struct trapframe *tf, const struct exo_fault *fault) {
    exo_task_t task = exo_syscall_current_task();
    /* Already killed from another CPU: there is nothing left to end. */
    if (!sched_get_task(task)) return sched_schedule((uint64_t)(uintptr_t)tf);

    kprint("\n[FAULT CONTAINMENT] Ring-3 Task ");
    kprint_hex(task);
    print_fault(fault);
    return sched_kill_current("Ring-3 hardware exception");
}

uint64_t exo_fpu_first_use(struct trapframe *tf, const struct exo_fault *fault) {
    return sched_fpu_start(tf) ? (uint64_t)(uintptr_t)tf : exo_user_fault(tf, fault);
}

void exo_kernel_fault(const struct exo_fault *fault) {
    kprint("\n*** KERNEL RING-0 EXCEPTION ***\n  CPU ");
    kprint_hex(arch_cpu_id());
    print_fault(fault);
    kprint("System halted.\n");
    exo_kernel_lock_forever();
}
