#include "syscall_internal.h"
#include "console.h"
#include "machine_syscall.h"
#include "sched/sched.h"
#include "mmu.h"
#include "smp.h"
#include "sync_ipc.h"
#include "trace/trace.h"

static exo_task_t current_tasks[EXO_MAX_CPUS];

static uint32_t current_cpu_index(void) {
    uint32_t cpu_idx = arch_cpu_id();
    return cpu_idx < EXO_MAX_CPUS ? cpu_idx : 0;
}

void exo_syscall_set_current_task(exo_task_t task_id) {
    current_tasks[current_cpu_index()] = task_id;
}

exo_task_t exo_syscall_current_task(void) {
    return current_tasks[current_cpu_index()];
}

#ifdef EXO_TRACE
/* The flight recorder's two syscalls. A stamp is anybody's to make. Reading is for the
 * holder of the right to inspect tasks, whatever its UID: the shell at its prompt is an
 * ordinary user, and it is where a person asks for the trace. */
static bool trace_syscall(exo_task_t caller, uint64_t caller_space, uint64_t number, struct trapframe *tf) {
    if (number == SYS_TRACE) {
        exo_trace(EXO_TRACE_USER, caller, arch_syscall_arg(tf, 0), arch_syscall_arg(tf, 1));
        arch_syscall_return(tf, 0);
        return true;
    }
    if (number != SYS_TRACE_READ) return false;

    uint64_t out = arch_syscall_arg(tf, 1);
    size_t max = (size_t)arch_syscall_arg(tf, 2);
    const struct exo_cap *cap = exo_cap_lookup(caller, (cap_id_t)arch_syscall_arg(tf, 0), CAP_RIGHT_READ);
    if (!cap || cap->type != CAP_INSPECT || max == 0 || max > EXO_TRACE_READ_MAX ||
        !exo_validate_user_buffer(caller_space, out, max * sizeof(struct exo_trace_event), true)) {
        arch_syscall_return(tf, (uint64_t)-1);
        return true;
    }
    size_t count = 0;
    struct exo_trace_event event;
    while (count < max && exo_trace_take(&event)) {
        exo_copy_to_user(out + count * sizeof(event), &event, sizeof(event));
        count++;
    }
    /* Fewer than asked for: the ring is empty, and the read-out is over. */
    if (count < max) exo_trace_resume();
    arch_syscall_return(tf, count);
    return true;
}
#endif

/* Offer the call to each family of syscalls in turn, then to the machine's own; a number
 * nobody claims returns -1. */
static void dispatch(exo_task_t caller, uint64_t number, struct trapframe *tf) {
    uint64_t caller_space = mmu_current_space();

#ifdef EXO_TRACE
    if (trace_syscall(caller, caller_space, number, tf)) return;
#endif
    if (exo_sync_ipc_dispatch(caller, caller_space, number, tf)) {
        return;
    }
    if (exo_dispatch_notification_syscall(caller, caller_space, number, tf)) {
        return;
    }
    if (exo_dispatch_cap_syscall(caller, caller_space, number, tf)) {
        return;
    }
    if (exo_dispatch_block_async_syscall(caller, caller_space, number, tf)) {
        return;
    }
    if (exo_dispatch_io_syscall(caller, caller_space, number, tf)) {
        return;
    }
    if (arch_dispatch_machine_syscall(caller, number, tf)) {
        return;
    }
    arch_syscall_return(tf, (uint64_t)-1);
}

uint64_t exo_syscall_enter(struct trapframe *tf) {
    uint64_t frame = (uint64_t)(uintptr_t)tf;
    exo_task_t caller = exo_syscall_current_task();
    struct task *task = sched_get_task(caller);
    /* Killed from another CPU while this one waited for the kernel lock: its exit has
     * already been processed, so it makes no further call. */
    if (!task) return sched_schedule(frame);

    uint64_t number = arch_syscall_number(tf);
    exo_trace(EXO_TRACE_SYSCALL_ENTER, caller, number, arch_syscall_arg(tf, 0));
    if (number == SYS_EXIT) {
        uint64_t status = arch_syscall_arg(tf, 0);
        if (status != 0) {
            kprint("[SYS_EXIT] Task ");
            kprint_hex(caller);
            kprint(" exited with non-zero status ");
            kprint_hex(status);
            kprint("\n");
        }
        return sched_kill_current("clean SYS_EXIT");
    }
    if (number == SYS_YIELD) return sched_schedule(frame);
    if (number == SYS_YIELD_TO) {
        /* The argument first: a result may share its register. The result is set before
         * the switch, for the caller to find when it runs again. */
        exo_task_t target = (exo_task_t)arch_syscall_arg(tf, 0);
        arch_syscall_return(tf, 0);
        uint64_t lent = sched_yield_to(frame, target);
        if (lent) return lent;
        arch_syscall_return(tf, (uint64_t)-1);
        exo_trace(EXO_TRACE_SYSCALL_EXIT, caller, number, arch_syscall_result(tf));
        return frame;
    }

    dispatch(caller, number, tf);
    if (sched_current_blocked()) return sched_schedule(frame);
    exo_sync_ipc_complete(task, tf);
    exo_trace(EXO_TRACE_SYSCALL_EXIT, caller, number, arch_syscall_result(tf));
    return frame;
}
