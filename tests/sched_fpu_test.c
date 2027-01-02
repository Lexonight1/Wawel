/* The scheduler and the floating-point registers: a task has them from its first use on,
 * finds in them what it left there whichever CPU it runs on, and no other task and no
 * idle CPU ever has them. The registers are modelled, one set a CPU. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "../core/sched/sched.c"

enum { CPUS = 3, TASKS = 7 };
#define NEW_PROGRAM 0xF00DULL   /* what a new program finds in the registers */
#define EMPTY       0ULL

static uint32_t this_cpu;
static uint64_t current_space;
static bool machine_has_fpu = true;

/* The machine: each CPU's registers, and what it has kept for each task slot. */
static struct { bool on; uint64_t value; } registers[CPUS];
static uint64_t kept[MAX_TASKS];
static unsigned saves, loads;

bool arch_fpu_start(struct trapframe *tf) {
    /* The frame is the task's that runs here: a machine may keep the switch in it. */
    assert(tf == (struct trapframe *)(uintptr_t)(0x1000ULL * tasks[current_idx[this_cpu]].id));
    if (!machine_has_fpu) return false;
    assert(!registers[this_cpu].on);
    registers[this_cpu].on = true;
    registers[this_cpu].value = NEW_PROGRAM;
    return true;
}
void arch_fpu_save(uint32_t slot) {
    assert(slot < MAX_TASKS && registers[this_cpu].on);
    kept[slot] = registers[this_cpu].value;
    registers[this_cpu].on = false;
    registers[this_cpu].value = EMPTY;
    saves++;
}
void arch_fpu_load(uint32_t slot) {
    assert(slot < MAX_TASKS && !registers[this_cpu].on && registers[this_cpu].value == EMPTY);
    registers[this_cpu].on = true;
    registers[this_cpu].value = kept[slot];
    loads++;
}

uint32_t arch_cpu_id(void) { return this_cpu; }
uint32_t arch_cpu_count(void) { return CPUS; }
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
void kprint(const char *text) { (void)text; }
void kprint_hex(uint64_t value) { (void)value; }

#define FRAME(id) (0x1000ULL * (id))

/* What each task should find in the registers, by slot; only for one that has them. */
static bool has[MAX_TASKS];
static uint64_t mine[MAX_TASKS];

/* The task that spawned all the others and never runs: what each had goes back to it. */
enum { SPAWNER = 1, SPAWNER_SLOT = MAX_TASKS - 1 };

static void task(int slot, exo_task_t id) {
    assert(exo_cap_account_open(id) && exo_cap_room_give(SPAWNER, id, 1));
    tasks[slot] = (struct task){.id = id, .parent = SPAWNER, .state = TASK_RUNNABLE, .space = 0x100 + id,
                                .saved_frame = FRAME(id), .running_cpu = TASK_NO_CPU,
                                .deferred_cpu = TASK_NO_CPU};
    has[slot] = false;
    assert(sched_slice_take(id) != EXO_INVALID_CAP);
}

static void start(void) {
    exo_cap_init();
    sched_init(1);
    assert(exo_cap_account_open(SPAWNER) && exo_cap_room_give(0, SPAWNER, MAX_TASKS));
    tasks[SPAWNER_SLOT] = (struct task){.id = SPAWNER, .state = TASK_LOADING, .running_cpu = TASK_NO_CPU,
                                        .deferred_cpu = TASK_NO_CPU};
    current_space = 1;
    this_cpu = 0;
    machine_has_fpu = true;
    saves = loads = 0;
    for (int cpu = 0; cpu < CPUS; cpu++) registers[cpu].on = false, registers[cpu].value = EMPTY;
    for (int slot = 0; slot < MAX_TASKS; slot++) has[slot] = false, kept[slot] = 0xBAD;
}

/* On every CPU: the running task's registers if it has them, and off and empty if it has
 * not or the CPU idles. */
static void check(void) {
    for (int cpu = 0; cpu < CPUS; cpu++) {
        int slot = current_idx[cpu];
        if (slot >= 0 && has[slot]) assert(registers[cpu].on && registers[cpu].value == mine[slot]);
        else assert(!registers[cpu].on && registers[cpu].value == EMPTY);
    }
}

static exo_task_t running(void) { return current_idx[this_cpu] < 0 ? 0 : tasks[current_idx[this_cpu]].id; }

/* Through the scheduler, and off the old task's stack. */
static void switched(uint64_t frame) {
    sched_cpu_resumed();
    assert(frame == (running() ? FRAME(running()) : 0));
    check();
}
static void turn(uint32_t cpu) {
    this_cpu = cpu;
    switched(sched_schedule(FRAME(running())));
}

/* The task this CPU runs uses the registers for the first time. */
static void first_use(void) {
    int slot = current_idx[this_cpu];
    assert(sched_fpu_start((struct trapframe *)(uintptr_t)FRAME(running())));
    has[slot] = true;
    mine[slot] = NEW_PROGRAM;
    check();
}
/* It computes: its registers change. */
static void compute(uint64_t value) {
    registers[this_cpu].value = mine[current_idx[this_cpu]] = value;
}

static void test_first_use(void) {
    start();
    task(0, 10);
    /* No task here to give them to. */
    assert(!sched_fpu_start((struct trapframe *)(uintptr_t)FRAME(10)) && !registers[0].on);
    turn(0);
    first_use();
    compute(0x111);
    /* A second trap is not a first use: the instruction is one the CPU refuses anyway. */
    assert(!sched_fpu_start((struct trapframe *)(uintptr_t)FRAME(10)));
    check();

    /* A machine without them, and then with: nothing was noted of the refusal. */
    task(1, 11);
    this_cpu = 1;
    turn(1);
    assert(running() == 11);
    machine_has_fpu = false;
    assert(!sched_fpu_start((struct trapframe *)(uintptr_t)FRAME(11)));
    check();
    turn(1);
    assert(saves == 0 && loads == 0);
    machine_has_fpu = true;

    /* A task ended from another CPU while its trap waited for the lock is given nothing. */
    end_task(1);
    assert(!sched_fpu_start((struct trapframe *)(uintptr_t)FRAME(11)));
    check();
    assert(!sched_fpu_start((struct trapframe *)(uintptr_t)FRAME(11)));
}

/* A task that stays where it is pays nothing, and nor does one that never used them. */
static void test_cost(void) {
    start();
    task(0, 10);
    turn(0);
    first_use();
    for (int i = 0; i < 5; i++) turn(0);
    assert(saves == 0 && loads == 0);
    task(1, 11);
    turn(0);
    assert(running() == 11 && saves == 1 && loads == 0);
    turn(0);
    assert(running() == 10 && saves == 1 && loads == 1);

    start();
    task(0, 10);
    task(1, 11);
    for (int i = 0; i < 6; i++) turn(0);
    assert(saves == 0 && loads == 0);
}

/* A task that sleeps leaves its CPU, which then idles without its registers, and has them
 * again when it is woken. */
static void test_sleep_and_return(void) {
    start();
    task(0, 10);
    turn(0);
    first_use();
    compute(0x222);
    tasks[0].state = TASK_EVENT_WAIT;
    turn(0);
    assert(running() == 0 && saves == 1);
    tasks[0].state = TASK_RUNNABLE;
    turn(0);
    assert(running() == 10 && loads == 1);
}

/* A new task in the place of one that had the registers has them not, and finds what
 * every new program finds. */
static void test_slot_used_again(void) {
    start();
    task(0, 10);
    turn(0);
    first_use();
    compute(0x5EC4E7);
    switched(sched_kill_current("test"));
    assert(running() == 0);
    sched_reap_zombies();
    assert(tasks[0].state == TASK_UNUSED);
    task(0, 12);
    turn(0);
    assert(running() == 12);
    first_use();
}

/* Any order of ticks, lent turns, sleeps, wake-ups, first uses and ends, on three CPUs. */
static void test_any_order(void) {
    start();
    exo_task_t next_id = 10;
    unsigned began = 0, lent = 0, ended = 0;
    srand(1);
    for (int step = 0; step < 200000; step++) {
        this_cpu = (uint32_t)rand() % CPUS;
        int slot = current_idx[this_cpu], other = rand() % TASKS;
        switch (rand() % 8) {
        case 0: case 1:
            turn(this_cpu);
            break;
        case 2:
            if (slot < 0) break;
            if (!has[slot]) { first_use(); began++; }
            compute((uint64_t)rand() + 1);
            break;
        case 3:
            if (slot < 0) break;
            tasks[slot].state = TASK_EVENT_WAIT;
            turn(this_cpu);
            break;
        case 4:
            if (tasks[other].state == TASK_EVENT_WAIT) tasks[other].state = TASK_RUNNABLE;
            break;
        case 5: {
            uint64_t frame = slot < 0 ? 0 : sched_yield_to(FRAME(running()), tasks[other].id);
            if (frame) { switched(frame); lent++; }
            break;
        }
        case 6:
            if (rand() % 16) break;
            if (slot >= 0) { switched(sched_kill_current("test")); ended++; }
            break;
        case 7:
            if (tasks[other].state == TASK_UNUSED) task(other, next_id++);
            break;
        }
        check();
    }
    assert(began > 500 && lent > 500 && ended > 500 && saves > 5000 && loads > 5000);
}

int main(void) {
    test_first_use();
    test_cost();
    test_sleep_and_return();
    test_slot_used_again();
    test_any_order();
    puts("Scheduler and floating-point registers: PASS");
    return 0;
}
