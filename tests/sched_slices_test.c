/* The scheduler's walk over the time slices, with the real capability table behind it:
 * whose turn it is, on one CPU and on two, as slices are taken, passed on, given up and
 * left behind by a task that has gone. */
#include <assert.h>
#include <stdint.h>

#include "../core/sched/sched.c"
#include "no_fpu.h"

static uint32_t this_cpu;
static uint64_t current_space;

uint32_t arch_cpu_id(void) { return this_cpu; }
uint32_t arch_cpu_count(void) { return 2; }
void arch_send_ipi(uint32_t cpu, enum exo_ipi kind) { (void)cpu; (void)kind; }
void arch_tick_set(bool enabled) { (void)enabled; }
void arch_set_kernel_stack(uint64_t top) { (void)top; }
uint64_t mmu_current_space(void) { return current_space; }
void mmu_switch_space(uint64_t root) { current_space = root; }
void mmu_destroy_address_space(uint64_t root, uint64_t kernel) { (void)root; (void)kernel; }
void mmu_unmap_page(uint64_t space, uint64_t vaddr) { (void)space; (void)vaddr; }
bool mmu_map_page(uint64_t space, uint64_t vaddr, uint64_t phys, uint64_t flags) {
    (void)space; (void)vaddr; (void)phys; (void)flags;
    return false;
}
uint64_t mmu_virt_to_phys(uint64_t space, uint64_t vaddr) { (void)space; (void)vaddr; return 0; }
bool mmu_check_user_page(uint64_t space, uint64_t vaddr, bool write) {
    (void)space; (void)vaddr; (void)write;
    return false;
}
uint64_t pmm_alloc_frame(void) { return 0; }
void pmm_free_frame(uint64_t phys) { (void)phys; }
void exo_syscall_clear_mailbox(int slot) { (void)slot; }
void exo_syscall_set_current_task(exo_task_t id) { (void)id; }
void exo_sync_ipc_exit(struct task *task) { (void)task; }
void exo_sync_ipc_complete(struct task *task, struct trapframe *tf) { (void)task; (void)tf; }
void exo_notification_task_exit(exo_task_t id) { (void)id; }
void exo_block_async_task_exit(exo_task_t id) { (void)id; }
void arch_devices_task_exit(exo_task_t id) { (void)id; }
void exo_syscall_io_cleanup(exo_task_t id) { (void)id; }
void exo_syscall_io_finished(struct trapframe *tf, int status) { (void)tf; (void)status; }
void exo_syscall_io_resume(struct task *task, struct trapframe *tf) { (void)task; (void)tf; }
static unsigned console_tasks; /* the tasks the scheduler has named on the console */
void kprint(const char *text) { (void)text; }
void kprint_hex(uint64_t value) { (void)value; console_tasks++; }

/* A task's saved frame is a number made from its ID, so that a frame names its task. */
#define FRAME(id) (0x1000ULL * (id))

/* An empty machine: no task, every slice free. */
static void start(void) {
    exo_cap_init();
    sched_init(1);
    current_space = 1;
    this_cpu = 0;
}

/* A runnable task in `slot`; it holds no slice. */
static void task(int slot, exo_task_t id) {
    /* Room for the slices it is to hold: who is given how much is another test's. */
    if (!exo_cap_room(id)) assert(exo_cap_account_open(id) && exo_cap_room_give(0, id, EXO_TIME_SLICES));
    tasks[slot] = (struct task){.id = id, .state = TASK_RUNNABLE, .space = 0x100 + id,
                                .saved_frame = FRAME(id), .running_cpu = TASK_NO_CPU,
                                .deferred_cpu = TASK_NO_CPU};
}

/* A runnable task in `slot` that holds `count` slices; its last slice's capability. */
static cap_id_t holder(int slot, exo_task_t id, int count) {
    cap_id_t cap = EXO_INVALID_CAP;
    task(slot, id);
    for (int i = 0; i < count; i++) {
        cap = sched_slice_take(id);
        assert(cap != EXO_INVALID_CAP);
    }
    return cap;
}

/* The task `cpu` runs now, 0 if it idles. */
static exo_task_t running(uint32_t cpu) {
    return current_idx[cpu] < 0 ? 0 : tasks[current_idx[cpu]].id;
}

/* One trip of `cpu` through the scheduler, as on a timer tick, and the task it runs
 * afterwards. The frame handed in is the running task's, and the frame that comes back
 * must be the next one's. */
static exo_task_t turn(uint32_t cpu) {
    this_cpu = cpu;
    uint64_t frame = sched_schedule(FRAME(running(cpu)));
    sched_cpu_resumed(); /* the CPU is on the next task's stack, or its own */
    assert(frame == FRAME(running(cpu)));
    return running(cpu);
}

static unsigned free_slices(void) {
    unsigned count = 0;
    slices_refresh();
    for (uint32_t i = 0; i < EXO_TIME_SLICES; i++) count += slice_cap[i] == EXO_INVALID_CAP;
    return count;
}

/* One slice each is round robin, in the order of the slices. */
static void test_round_robin(void) {
    start();
    holder(0, 10, 1);
    holder(1, 11, 1);
    holder(2, 12, 1);
    for (int round = 0; round < 3; round++)
        assert(turn(0) == 10 && turn(0) == 11 && turn(0) == 12);
}

/* A task that holds two slices has two turns in a round. */
static void test_shares(void) {
    start();
    holder(0, 10, 2);
    holder(1, 11, 1);
    unsigned turns[2] = {0, 0};
    for (int i = 0; i < 30; i++) turns[turn(0) - 10]++;
    assert(turns[0] == 20 && turns[1] == 10);
}

/* A slice whose holder sleeps is passed over at once; with every holder asleep the CPU
 * idles and the tick is not needed. */
static void test_blocked_holders(void) {
    start();
    holder(0, 10, 1);
    holder(1, 11, 1);
    tasks[1].state = TASK_EVENT_WAIT;
    assert(turn(0) == 10 && turn(0) == 10 && turn(0) == 10); /* nobody to give way to */
    tasks[0].state = TASK_EVENT_WAIT;
    assert(turn(0) == 0 && !sched_any_tick_needed());
    tasks[1].state = TASK_RUNNABLE;
    assert(sched_any_tick_needed() && turn(0) == 11);
}

/* A task that holds no slice has no turn, however idle the machine is, and does not
 * keep the tick going. Put on a CPU by other means, it leaves it at the next trip
 * through the scheduler. */
static void test_no_slice_no_turn(void) {
    start();
    task(0, 10);
    assert(turn(0) == 0 && !sched_any_tick_needed() && !sched_tick_needed(0));

    tasks[0].running_cpu = 0; /* as a directed yield leaves it */
    current_idx[0] = 0;
    assert(sched_tick_needed(0));                  /* its borrowed turn has to end */
    assert(turn(0) == 0 && tasks[0].running_cpu == TASK_NO_CPU && tasks[0].state == TASK_RUNNABLE);
    assert(tasks[0].saved_frame == FRAME(10));     /* it was saved, to be run again when lent time */

    holder(1, 11, 1);
    assert(turn(0) == 11 && turn(0) == 11);
}

/* Two CPUs never run one task, whatever it holds; and a CPU does not take a task whose
 * stack the other is still on. */
static void test_two_cpus(void) {
    start();
    holder(0, 10, 2);
    holder(1, 11, 1);
    assert(turn(0) == 10);
    assert(turn(1) == 11);                         /* task 10's second slice is passed over */
    tasks[1].state = TASK_EVENT_WAIT;
    assert(turn(1) == 0 && running(0) == 10);      /* CPU 1 idles: the only runnable task is on CPU 0 */
    assert(!sched_tick_needed(1) && sched_tick_needed(0)); /* and is left asleep by the tick */
    assert(turn(0) == 10);

    /* CPU 0 gives task 10 up and has not left its stack yet: CPU 1 must wait for that. */
    tasks[1].state = TASK_RUNNABLE;
    this_cpu = 0;
    assert(sched_schedule(FRAME(10)) == FRAME(11) && tasks[0].deferred_cpu == 0);
    this_cpu = 1;
    assert(sched_schedule(0) == 0);
    this_cpu = 0;
    sched_cpu_resumed();
    assert(turn(1) == 10);
}

/* A device interrupt on a CPU that runs a task does not end the task's turn. */
static void test_interrupt_keeps_the_turn(void) {
    start();
    holder(0, 10, 1);
    holder(1, 11, 1);
    assert(turn(0) == 10);
    uint32_t place = round_place[0];
    assert(sched_resume_after_irq(FRAME(10)) == FRAME(10));
    assert(running(0) == 10 && round_place[0] == place);
    assert(turn(0) == 11);
}

/* A slice goes where its capability goes, has one holder, and is free again when its
 * capability is gone. */
static void test_slices_follow_capabilities(void) {
    start();
    cap_id_t slice = holder(0, 10, 1);
    holder(1, 11, 1);
    assert(free_slices() == EXO_TIME_SLICES - 2);

    /* Passed on: task 11 now has both turns. */
    assert(exo_cap_grant(10, slice, 11, CAP_RIGHT_READ | CAP_RIGHT_GRANT));
    for (int i = 0; i < 4; i++) assert(turn(0) == 11);
    assert(free_slices() == EXO_TIME_SLICES - 2);

    /* Never copied: one slice, one holder. */
    assert(exo_cap_dup(11, slice, 10, CAP_RIGHT_READ) == EXO_INVALID_CAP);
    /* Without the right to grant it stays where it is. */
    cap_id_t kept = sched_slice_take(10);
    assert(exo_cap_grant(10, kept, 11, CAP_RIGHT_READ));
    assert(!exo_cap_grant(11, kept, 10, CAP_RIGHT_READ));

    /* Only a slice's capability names a slice's holder, and only a task that exists
     * can be given one. */
    assert(exo_cap_holder(slice, CAP_TIME_SLICE) == 11 && exo_cap_holder(slice, CAP_FRAME) == 0);
    assert(sched_slice_take(99) == EXO_INVALID_CAP);

    /* Given up: free at once. */
    assert(exo_cap_revoke(11, slice) && free_slices() == EXO_TIME_SLICES - 2);
    assert(exo_cap_holder(slice, CAP_TIME_SLICE) == 0);

    /* Left behind: a task that is killed frees what it held, once it is off its CPU.
     * Until then it has ended and is still there, with room of its own: it is given no
     * slice, which only the scheduler can refuse (the capability table still knows it). */
    assert(sched_kill_task(0, 11) && free_slices() == EXO_TIME_SLICES - 2);
    assert(sched_slice_take(11) == EXO_INVALID_CAP && free_slices() == EXO_TIME_SLICES - 2);
    assert(turn(0) == 0 && free_slices() == EXO_TIME_SLICES);

    /* A capability that is gone names nobody, even when its place in the table holds
     * another slice's capability by now. Places are handed out in turn, so capabilities
     * are made and let go until one is made in the old one's place. (Filling the table
     * did this once; since a task has only so much room in it, the table no longer
     * fills, and the place was never reached.) */
    cap_id_t again = EXO_INVALID_CAP;
    unsigned made = 0;
    do {
        assert(made++ <= EXO_MAX_CAPS);
        if (again != EXO_INVALID_CAP) assert(exo_cap_revoke(10, again));
        again = exo_cap_mint(10, CAP_TIME_SLICE, 0, CAP_RIGHT_READ);
        assert(again != EXO_INVALID_CAP);
    } while ((again & 0xFFFF) != (slice & 0xFFFF)); /* an ID's low 16 bits: its place */
    assert(again != slice && exo_cap_holder(again, CAP_TIME_SLICE) == 10);
    assert(exo_cap_holder(slice, CAP_TIME_SLICE) == 0);
    assert(exo_cap_revoke(10, again));
}

/* The round is made again when a slice changes hands, and each CPU's walk goes on from
 * the slice it had stopped at, whatever the round looks like now. */
static void test_round_changes_under_the_walk(void) {
    start();
    cap_id_t first = holder(0, 10, 1);
    holder(1, 11, 1);
    holder(2, 12, 1);
    assert(turn(0) == 10 && turn(0) == 11);
    assert(exo_cap_revoke(10, first));             /* the round is one shorter, before the place */
    assert(turn(0) == 12 && turn(0) == 11 && turn(0) == 12);
    assert(sched_slice_take(10) != EXO_INVALID_CAP); /* and one longer again: slice 0 is task 10's */
    assert(turn(0) == 10 && turn(0) == 11 && turn(0) == 12);
}

/* A holder that has exited keeps its capabilities while the disk still uses its memory.
 * Its slice is nobody's turn until then. */
static void test_exited_holder(void) {
    start();
    holder(0, 10, 1);
    holder(1, 11, 1);
    holder(2, 12, 1);
    tasks[1].state = TASK_ZOMBIE;
    tasks[1].io_in_flight = true;
    assert(exo_cap_revoke(12, sched_slice_take(12))); /* any change: the round is made again */
    for (int i = 0; i < 3; i++) assert(turn(0) == 10 && turn(0) == 12);
    assert(free_slices() == EXO_TIME_SLICES - 3);
}

/* A directed yield from the task `cpu` runs, as the syscall makes it; the task the CPU
 * runs afterwards. */
static exo_task_t yield_to(uint32_t cpu, exo_task_t target) {
    this_cpu = cpu;
    uint64_t frame = sched_yield_to(FRAME(running(cpu)), target);
    if (frame) {
        sched_cpu_resumed();
        assert(frame == FRAME(target) && running(cpu) == target);
    }
    return frame ? target : running(cpu);
}

/* A directed yield lends the rest of a turn: the target runs now, the giver stays
 * runnable, and the round goes on from the giver's slice, so nobody gains a turn. */
static void test_directed_yield(void) {
    start();
    holder(0, 10, 1);
    holder(1, 11, 1);
    holder(2, 12, 1);
    assert(turn(0) == 10);
    uint32_t place = round_place[0];
    tasks[0].saved_frame = 0;                              /* where it stopped is saved by the yield */
    assert(yield_to(0, 12) == 12 && round_place[0] == place);
    assert(tasks[0].state == TASK_RUNNABLE && tasks[0].running_cpu == TASK_NO_CPU);
    assert(tasks[0].saved_frame == FRAME(10));
    assert(turn(0) == 11 && turn(0) == 12 && turn(0) == 10); /* the round after task 10's slice */
}

/* A task that holds no slice runs on lent time, until the CPU's next trip through the
 * scheduler, and can lend what it was lent. */
static void test_lent_time(void) {
    start();
    holder(0, 10, 1);
    task(1, 11);
    task(2, 12);
    assert(turn(0) == 10 && turn(0) == 10);                /* tasks 11 and 12 have no turn */
    assert(yield_to(0, 11) == 11 && sched_tick_needed(0));
    assert(yield_to(0, 12) == 12);                         /* passed on by task 11 */
    assert(tasks[1].state == TASK_RUNNABLE && tasks[1].running_cpu == TASK_NO_CPU);
    assert(turn(0) == 10 && running(0) == 10);             /* the tick: back to the round */
    assert(tasks[2].running_cpu == TASK_NO_CPU);

    /* With its giver asleep the borrower's time ends at the tick all the same. */
    assert(yield_to(0, 11) == 11);
    tasks[0].state = TASK_EVENT_WAIT;
    assert(turn(0) == 0 && tasks[1].state == TASK_RUNNABLE && !sched_any_tick_needed());
}

/* Is a directed yield from the task `cpu` runs to `target` refused, with nothing changed? */
static bool refused(uint32_t cpu, exo_task_t target) {
    exo_task_t giver = running(cpu);
    this_cpu = cpu;
    return sched_yield_to(FRAME(giver), target) == 0 && running(cpu) == giver &&
           tasks[current_idx[cpu]].running_cpu == cpu && tasks[current_idx[cpu]].deferred_cpu == TASK_NO_CPU;
}

/* A directed yield is refused, and changes nothing, when the target cannot run here now. */
static void test_directed_yield_refused(void) {
    start();
    holder(0, 10, 1);
    holder(1, 11, 1);
    holder(2, 12, 1);
    assert(turn(0) == 10 && turn(1) == 11);
    assert(refused(0, 99));                                /* no such task */
    assert(refused(0, 10));                                /* itself */
    assert(refused(0, 11));                                /* on another CPU */
    tasks[2].state = TASK_EVENT_WAIT;
    assert(refused(0, 12));                                /* asleep */
    tasks[2].state = TASK_ZOMBIE;
    assert(refused(0, 12));                                /* gone */
    tasks[2].state = TASK_RUNNABLE;
    tasks[2].deferred_cpu = 1;
    assert(refused(0, 12));                                /* another CPU is still on its stack */
    tasks[2].deferred_cpu = TASK_NO_CPU;
    assert(yield_to(0, 12) == 12);

    /* The giver is runnable still, and an idle CPU takes it up through its slice. */
    tasks[1].state = TASK_EVENT_WAIT;
    assert(turn(1) == 10);
    /* A CPU that runs no task has no turn to lend. */
    tasks[0].state = TASK_EVENT_WAIT;
    assert(turn(1) == 0);
    tasks[0].state = TASK_RUNNABLE;
    this_cpu = 1;
    assert(sched_yield_to(0, 10) == 0 && running(1) == 0);
}

/* A task that could run and holds no slice is named on the console when the machine
 * goes quiet, once: not a task that holds one, sleeps, or is running on lent time. */
static void test_stranded_task_is_reported(void) {
    start();
    holder(0, 10, 1);
    task(1, 11);
    task(2, 12);
    task(3, 13);
    tasks[2].state = TASK_EVENT_WAIT;
    assert(turn(0) == 10 && yield_to(0, 13) == 13);
    console_tasks = 0;
    sched_report_stranded();
    assert(console_tasks == 1 && tasks[1].stranded_reported && !tasks[0].stranded_reported &&
           !tasks[2].stranded_reported && !tasks[3].stranded_reported);
    sched_report_stranded();
    assert(console_tasks == 1);
}

/* A tick ends the turns that had begun before it. The tick's word reaches another CPU a
 * little late: a task put on that CPU in between keeps its turn, and loses it at the
 * next tick. A CPU that is asked for any other reason goes through the scheduler. */
static void test_tick_spares_a_turn_begun_after_it(void) {
    start();
    holder(0, 10, 1);
    task(1, 11);
    assert(turn(1) == 10);

    /* The tick, and then its word to CPU 1, with nothing in between: the turn ends, and
     * it is the next holder's. */
    holder(2, 12, 1);
    sched_tick_begin();
    this_cpu = 1;
    assert(sched_reschedule(FRAME(10)) == FRAME(12) && running(1) == 12);
    sched_cpu_resumed();
    assert(sched_kill_task(0, 12) && turn(1) == 10);

    /* The tick; task 10 lends its turn on CPU 1 before the word arrives: task 11 keeps
     * it, and the next tick ends it. */
    sched_tick_begin();
    assert(yield_to(1, 11) == 11);
    this_cpu = 1;
    assert(sched_reschedule(FRAME(11)) == FRAME(11) && running(1) == 11);
    sched_tick_begin();
    assert(sched_reschedule(FRAME(11)) == FRAME(10) && running(1) == 10);
    sched_cpu_resumed();

    /* An idle CPU that is asked takes up the task that can run, whenever it last ran
     * one; and that task, put on it after the tick, keeps its turn the same way. */
    tasks[0].state = TASK_EVENT_WAIT;
    assert(turn(1) == 0);                          /* idle, within the tick it last ran a task in */
    tasks[0].state = TASK_RUNNABLE;
    this_cpu = 1;
    assert(sched_reschedule(0) == FRAME(10) && running(1) == 10);
    sched_cpu_resumed();
    uint32_t place = round_place[1];
    assert(sched_reschedule(FRAME(10)) == FRAME(10) && round_place[1] == place);

    /* But a task that was killed in between leaves at once, as does one that sleeps. */
    assert(yield_to(1, 11) == 11);
    assert(sched_kill_task(0, 11));
    this_cpu = 1;
    assert(sched_reschedule(FRAME(11)) == FRAME(10) && running(1) == 10);
    sched_cpu_resumed();
}

/* The task listing says how many slices each task holds. */
static void test_listing_counts_slices(void) {
    start();
    holder(0, 10, 1);
    task(1, 11);
    holder(2, 12, 3);
    struct exo_task_info info;
    int slot = 0;
    assert(sched_next_task_info(10, true, &slot, &info) && info.id == 10 && info.slices == 1);
    assert(sched_next_task_info(10, true, &slot, &info) && info.id == 11 && info.slices == 0);
    assert(sched_next_task_info(10, true, &slot, &info) && info.id == 12 && info.slices == 3);
    assert(!sched_next_task_info(10, true, &slot, &info));
}

/* The slices run out, and a freed one can be taken again. */
static void test_all_taken(void) {
    start();
    cap_id_t last = holder(0, 10, EXO_TIME_SLICES);
    assert(free_slices() == 0 && sched_slice_take(10) == EXO_INVALID_CAP);
    assert(exo_cap_revoke(10, last) && sched_slice_take(10) != EXO_INVALID_CAP);
    assert(turn(0) == 10);
}

int main(void) {
    test_round_robin();
    test_shares();
    test_blocked_holders();
    test_no_slice_no_turn();
    test_two_cpus();
    test_interrupt_keeps_the_turn();
    test_slices_follow_capabilities();
    test_round_changes_under_the_walk();
    test_exited_holder();
    test_directed_yield();
    test_lent_time();
    test_directed_yield_refused();
    test_stranded_task_is_reported();
    test_tick_spares_a_turn_begun_after_it();
    test_listing_counts_slices();
    test_all_taken();
    return 0;
}
