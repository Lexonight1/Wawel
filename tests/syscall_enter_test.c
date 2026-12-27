/* Host test of exo_syscall_enter(): what one syscall does to its caller. */
#include <assert.h>
#include <stdio.h>
#include "../ports/inbound/syscall.c"
#include "test_frame_arch.h"

enum { CALLER = 7, OTHER_FRAME = 0x9000, CLAIMED_BY_IO = 500, CLAIMED_BY_MACHINE = 501,
       READY_TASK = 8, LENT_FRAME = 0xA000 };

static struct task caller_task = {.id = CALLER, .state = TASK_RUNNABLE};
static bool alive, blocks;
static unsigned dispatched, scheduled, killed, completed;

uint32_t arch_cpu_id(void) { return 0; }
uint64_t mmu_current_space(void) { return 0x5000; }
struct task *sched_get_task(exo_task_t id) { return alive && id == CALLER ? &caller_task : 0; }
bool sched_current_blocked(void) { return blocks; }
uint64_t sched_schedule(uint64_t frame) { (void)frame; scheduled++; return OTHER_FRAME; }
uint64_t sched_kill_current(const char *reason) { (void)reason; killed++; return OTHER_FRAME; }
/* A directed yield reaches only READY_TASK; the caller's result must be in its frame
 * by then, because the frame is not the kernel's to write once another task runs. */
uint64_t sched_yield_to(uint64_t frame, exo_task_t target) {
    assert(test_syscall_result((struct trapframe *)(uintptr_t)frame) == 0);
    return target == READY_TASK ? LENT_FRAME : 0;
}
void exo_sync_ipc_complete(struct task *task, struct trapframe *tf) {
    (void)tf;
    assert(task == &caller_task);
    completed++;
}
void kprint(const char *text) { (void)text; }
void kprint_hex(uint64_t value) { (void)value; }

/* The dispatchers: every family is offered the call in turn; here only the last portable
 * one and the machine's claim anything. */
#define DECLINES(name) \
    bool name(exo_task_t caller, uint64_t space, uint64_t number, struct trapframe *tf) { \
        (void)space; (void)number; (void)tf; assert(caller == CALLER); dispatched++; return false; }
DECLINES(exo_sync_ipc_dispatch)
DECLINES(exo_dispatch_notification_syscall)
DECLINES(exo_dispatch_cap_syscall)
DECLINES(exo_dispatch_block_async_syscall)
bool exo_dispatch_io_syscall(exo_task_t caller, uint64_t space, uint64_t number,
                             struct trapframe *tf) {
    assert(caller == CALLER && space == 0x5000);
    dispatched++;
    if (number != CLAIMED_BY_IO) return false;
    arch_syscall_return(tf, 41);
    return true;
}
bool arch_dispatch_machine_syscall(exo_task_t caller, uint64_t number, struct trapframe *tf) {
    assert(caller == CALLER);
    dispatched++;
    if (number != CLAIMED_BY_MACHINE) return false;
    arch_syscall_return(tf, 42);
    return true;
}

static struct trapframe tf;
static uint64_t enter(uint64_t number, uint64_t arg0) {
    dispatched = scheduled = killed = completed = 0;
    tf = test_syscall_frame(number, arg0, 0, 0, 0);
    return exo_syscall_enter(&tf);
}
#define SAME_FRAME ((uint64_t)(uintptr_t)&tf)

int main(void) {
    exo_syscall_set_current_task(CALLER);
    alive = true;

    /* An ordinary call: dispatched, its result set, the same task resumes. */
    assert(enter(CLAIMED_BY_IO, 0) == SAME_FRAME && test_syscall_result(&tf) == 41);
    assert(dispatched == 5 && completed == 1 && scheduled == 0 && killed == 0);

    /* The machine's dispatcher is asked last, and a number nobody claims returns -1. */
    assert(enter(CLAIMED_BY_MACHINE, 0) == SAME_FRAME && test_syscall_result(&tf) == 42);
    assert(dispatched == 6);
    assert(enter(999, 0) == SAME_FRAME && (int64_t)test_syscall_result(&tf) == -1);
    assert(dispatched == 6 && completed == 1);

    /* A call that blocks the caller hands the CPU to the scheduler. */
    blocks = true;
    assert(enter(CLAIMED_BY_IO, 0) == OTHER_FRAME && scheduled == 1 && completed == 0);
    blocks = false;

    /* Yield and exit never reach a dispatcher. */
    assert(enter(SYS_YIELD, 0) == OTHER_FRAME && scheduled == 1 && dispatched == 0);
    assert(enter(SYS_EXIT, 0) == OTHER_FRAME && killed == 1 && dispatched == 0);
    assert(enter(SYS_EXIT, 3) == OTHER_FRAME && killed == 1 && dispatched == 0);

    /* A directed yield: the named task's frame is resumed and the caller will find 0; a
     * task that cannot run now leaves the caller running, with -1. */
    assert(enter(SYS_YIELD_TO, READY_TASK) == LENT_FRAME && test_syscall_result(&tf) == 0);
    assert(dispatched == 0 && scheduled == 0);
    assert(enter(SYS_YIELD_TO, READY_TASK + 1) == SAME_FRAME && (int64_t)test_syscall_result(&tf) == -1);
    assert(dispatched == 0 && scheduled == 0);

    /* A task killed from another CPU while it waited for the kernel lock makes no call:
     * not even exit, which has already been done for it. */
    alive = false;
    assert(enter(CLAIMED_BY_IO, 0) == OTHER_FRAME && scheduled == 1);
    assert(dispatched == 0 && completed == 0 && killed == 0 && test_syscall_result(&tf) == CLAIMED_BY_IO);
    assert(enter(SYS_EXIT, 0) == OTHER_FRAME && scheduled == 1 && killed == 0);

    puts("syscall entry tests passed");
    return 0;
}
