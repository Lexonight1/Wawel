#include <assert.h>
#include <stdint.h>

#include "../core/sched/sched.c"
#include "no_fpu.h"
#include "test_frame_arch.h"

static uint64_t current_space;
static unsigned revoked;
static unsigned destroyed;
static unsigned freed;

uint32_t arch_cpu_id(void) { return 0; }
uint32_t arch_cpu_count(void) { return 1; }
void arch_send_ipi(uint32_t cpu, enum exo_ipi kind) { (void)cpu; (void)kind; }
static bool tick_on;
void arch_tick_set(bool enabled) { tick_on = enabled; }
void arch_set_kernel_stack(uint64_t top) { (void)top; }
uint64_t mmu_current_space(void) { return current_space; }
void mmu_switch_space(uint64_t root) { current_space = root; }
void mmu_destroy_address_space(uint64_t root, uint64_t kernel) {
    (void)root;
    (void)kernel;
    destroyed++;
}
void pmm_free_frame(uint64_t phys) { (void)phys; freed++; }
size_t exo_cap_revoke_by_owner(exo_task_t id) { (void)id; revoked++; return 0; }
/* The tasks here are put in the table by hand and are counted for nothing
 * (tests/sched_family_test.c has the counts). */
void exo_cap_account_close(exo_task_t task, exo_task_t heir) { (void)task; (void)heir; }
uint32_t exo_cap_room(exo_task_t task) { (void)task; return 0; }
void exo_syscall_clear_mailbox(int slot) { (void)slot; }
void exo_syscall_set_current_task(exo_task_t id) { (void)id; }
void exo_sync_ipc_exit(struct task *task) { (void)task; }
void exo_sync_ipc_complete(struct task *task, struct trapframe *tf) {
    (void)task;
    (void)tf;
}
void exo_notification_task_exit(exo_task_t id) { (void)id; }
void exo_block_async_task_exit(exo_task_t id) { (void)id; }
void arch_devices_task_exit(exo_task_t id) { (void)id; }
void exo_syscall_io_cleanup(exo_task_t id) { (void)id; }
void exo_syscall_io_finished(struct trapframe *tf, int status) {
    arch_syscall_return(tf, (uint64_t)(int64_t)status);
}
void exo_syscall_io_resume(struct task *task, struct trapframe *tf) {
    (void)task;
    (void)tf;
}
/* The capabilities of time slices, as far as the scheduler asks: capability i + 1 is
 * slice i's, and slice_holders[i] holds it. */
static exo_task_t slice_holders[EXO_TIME_SLICES];
cap_id_t exo_cap_mint(exo_task_t owner, enum cap_type type, uint64_t resource, uint16_t rights) {
    (void)rights;
    assert(type == CAP_TIME_SLICE && resource < EXO_TIME_SLICES);
    slice_holders[resource] = owner;
    return resource + 1;
}
uint64_t exo_cap_time_slice_changes(void) { return 0; } /* no slice changes hands in this test */
exo_task_t exo_cap_holder(cap_id_t id, enum cap_type type) {
    assert(type == CAP_TIME_SLICE && id <= EXO_TIME_SLICES);
    return id == EXO_INVALID_CAP ? 0 : slice_holders[id - 1];
}
void kprint(const char *text) { (void)text; }
void kprint_hex(uint64_t value) { (void)value; }

/* The tick leaves an idle CPU asleep unless a runnable task is waiting for a CPU. */
static void test_tick_needed(void) {
    sched_init(1);
    assert(!sched_tick_needed(0) && !sched_tick_needed(1));       /* nothing to run */
    tasks[0] = (struct task){.id = 5, .state = TASK_EVENT_WAIT, .running_cpu = TASK_NO_CPU,
                             .deferred_cpu = TASK_NO_CPU};
    assert(!sched_tick_needed(0));                                /* only a sleeping task */
    tasks[0].state = TASK_RUNNABLE;
    assert(!sched_tick_needed(0) && !sched_any_tick_needed());    /* runnable, but it holds no slice */
    assert(sched_slice_take(5) != EXO_INVALID_CAP);
    assert(sched_tick_needed(0) && sched_tick_needed(1));         /* runnable, on no CPU */
    tasks[0].running_cpu = 1;
    current_idx[1] = 0;
    assert(sched_tick_needed(1) && !sched_tick_needed(0));        /* CPU 1 runs it; CPU 0 stays asleep */
    assert(!sched_tick_needed(EXO_MAX_CPUS));

    /* The tick as a whole: the test has one CPU, so only a waiting task or CPU 0 counts. */
    assert(!sched_any_tick_needed());                             /* its task runs on CPU 1 */
    tasks[0].running_cpu = TASK_NO_CPU;
    current_idx[1] = -1;
    assert(sched_any_tick_needed());                              /* runnable, on no CPU */
    tasks[0].state = TASK_EVENT_WAIT;
    assert(!sched_any_tick_needed());                             /* everything asleep */

    /* Waking a task turns the tick back on. */
    scheduler_started = true;
    tick_on = false;
    sched_wake_task(&tasks[0]);
    assert(tick_on && tasks[0].state == TASK_RUNNABLE && sched_any_tick_needed());
    scheduler_started = false;
}

/* SYS_PS walks the task table one task at a time. */
static void test_listing(void) {
    sched_init(1);
    tasks[2] = (struct task){.id = 5, .state = TASK_RUNNABLE, .space = 0x5000, .name = "five"};
    tasks[9] = (struct task){.id = 6, .state = TASK_ZOMBIE, .space = 0x6000, .name = "six"};

    struct exo_task_info info;
    int slot = 0;
    assert(sched_next_task_info(6, false, &slot, &info) && info.id == 6 &&
           info.state == TASK_ZOMBIE && info.name[0] == 's' && info.name[3] == '\0');
    assert(!sched_next_task_info(6, false, &slot, &info) && slot == MAX_TASKS);

    slot = 0;
    assert(sched_next_task_info(6, true, &slot, &info) && info.id == 5 && slot == 3);
    assert(sched_next_task_info(6, true, &slot, &info) && info.id == 6);
    assert(!sched_next_task_info(6, true, &slot, &info));
    slot = -1; /* never trusted as an index */
    assert(!sched_next_task_info(6, true, &slot, &info));
}

int main(void) {
    test_tick_needed();
    test_listing();
    struct trapframe tf = {0};
    sched_init(0x1000);
    current_space = 0x2000;
    tasks[0] = (struct task){
        .id = 42, .state = TASK_RUNNABLE, .space = 0x2000,
        .kstack_top = 0x4000, .running_cpu = 0, .deferred_cpu = TASK_NO_CPU,
    };
    current_idx[0] = 0;
    assert(sched_slice_take(42) != EXO_INVALID_CAP);

    uint64_t first = sched_begin_block_io(42);
    assert(first != 0 && sched_current_blocked());
    assert(!sched_begin_block_io(42));
    assert(!sched_complete_block_io(42, first, -5));
    assert(sched_schedule((uint64_t)(uintptr_t)&tf) == 0);
    sched_cpu_resumed();
    assert(tasks[0].saved_frame == (uint64_t)(uintptr_t)&tf);
    assert(!sched_cancel_block_io(42, first));
    assert(!sched_complete_block_io(42, first + 1, -5));
    assert(sched_complete_block_io(42, first, -5));
    assert(test_syscall_result(&tf) == (uint64_t)(int64_t)-5 && tasks[0].state == TASK_RUNNABLE);
    assert(!sched_complete_block_io(42, first, 0));
    assert(sched_schedule(0) == (uint64_t)(uintptr_t)&tf);

    uint64_t second = sched_begin_block_io(42);
    assert(second != 0 && second != first);
    assert(!sched_cancel_block_io(42, first));
    assert(sched_cancel_block_io(42, second));
    assert(tasks[0].state == TASK_RUNNABLE && !tasks[0].io_in_flight);

    uint64_t third = sched_begin_block_io(42);
    assert(third != 0);
    assert(sched_schedule((uint64_t)(uintptr_t)&tf) == 0);
    sched_cpu_resumed();
    assert(sched_kill_task(0, 42));
    /* A zombie is not a task any more: exo_syscall_enter() relies on this to refuse a
     * syscall from a task killed while it waited for the kernel lock. */
    assert(!sched_get_task(42) && sched_get_task_slot(42) < 0);
    assert(tasks[0].state == TASK_ZOMBIE && tasks[0].io_in_flight);
    assert(revoked == 0 && destroyed == 0 && freed == 0);
    assert(!sched_complete_block_io(42, second, 0));
    assert(sched_complete_block_io(42, third, -5));
    assert(tasks[0].state == TASK_ZOMBIE);
    assert(sched_schedule(0) == 0);
    assert(tasks[0].state == TASK_UNUSED);
    assert(revoked == 1 && destroyed == 1 && freed == 1);
    assert(!sched_complete_block_io(42, third, 0));
    tasks[0] = (struct task){
        .id = 43, .state = TASK_RUNNABLE, .running_cpu = 0,
        .deferred_cpu = TASK_NO_CPU, .io_generation = UINT64_MAX,
    };
    current_idx[0] = 0;
    assert(!sched_begin_block_io(43));
    assert(!sched_complete_block_io(42, third, 0));
    return 0;
}
