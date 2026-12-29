/* Who spawned whom, and what follows from it: a task's room in the capability table and
 * the tasks it may spawn come out of its spawner's, go back when it ends, and its own
 * children end with it. The scheduler's and the capability table's own code run. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "../core/sched/sched.c"

uint8_t _user_phys_start[1], _user_phys_end[1];   /* a built-in image of no pages */

static uint32_t this_cpu;
static uint64_t current_space = 1;
static unsigned frames_out, spaces_out, interrupts_sent;

uint32_t arch_cpu_id(void) { return this_cpu; }
uint32_t arch_cpu_count(void) { return 2; }
void arch_send_ipi(uint32_t cpu, enum exo_ipi kind) { (void)cpu; (void)kind; interrupts_sent++; }
void arch_tick_set(bool enabled) { (void)enabled; }
void arch_set_kernel_stack(uint64_t top) { (void)top; }
uint64_t arch_init_user_context(uint64_t kstack_top, uint64_t entry, uint64_t stack_top) {
    (void)entry; (void)stack_top;
    return kstack_top - 64;
}
uint64_t mmu_current_space(void) { return current_space; }
void mmu_switch_space(uint64_t root) { current_space = root; }
uint64_t mmu_create_address_space(uint64_t kernel) { (void)kernel; spaces_out++; return 0x1000ULL * (10 + spaces_out); }
void mmu_destroy_address_space(uint64_t root, uint64_t kernel) { (void)root; (void)kernel; }
void mmu_unmap_page(uint64_t space, uint64_t vaddr) { (void)space; (void)vaddr; }
bool mmu_map_page(uint64_t space, uint64_t vaddr, uint64_t phys, uint64_t flags) {
    (void)space; (void)vaddr; (void)phys; (void)flags;
    return true;
}
uint64_t mmu_virt_to_phys(uint64_t space, uint64_t vaddr) { (void)space; (void)vaddr; return 0; }
bool mmu_check_user_page(uint64_t space, uint64_t vaddr, bool write) {
    (void)space; (void)vaddr; (void)write;
    return false;
}
/* Frames are this program's memory; those a test leaves out are freed before the next. */
#define FRAMES 128
static void *frame[FRAMES];
static bool out_of_frames;
uint64_t pmm_alloc_frame(void) {
    if (out_of_frames) return 0;
    for (int i = 0; i < FRAMES; i++) {
        if (frame[i]) continue;
        frames_out++;
        return (uint64_t)(uintptr_t)(frame[i] = aligned_alloc(4096, 4096));
    }
    abort();
}
void pmm_free_frame(uint64_t phys) {
    for (int i = 0; i < FRAMES; i++) {
        if (frame[i] != (void *)(uintptr_t)phys) continue;
        free(frame[i]);
        frame[i] = 0;
        frames_out--;
        return;
    }
    abort();
}
static void free_frames(void) {
    for (int i = 0; i < FRAMES; i++) {
        free(frame[i]);
        frame[i] = 0;
    }
    frames_out = 0;
}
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

#define ALL (EXO_MAX_CAPS - EXO_KERNEL_CAPS)

static void entry(void) {}

/* The books: every capability and every bit of room add up to what there was to give,
 * and every slot of the task table is a task or a task somebody may still spawn. */
static void check_books(void) {
    unsigned caps = 0, places = 0;
    size_t slot = 0;
    struct exo_cap_info cap;
    while (exo_cap_next_info(0, true, &slot, &cap)) caps += cap.owner != 0;
    caps += exo_cap_room(0);
    for (int i = 0; i < MAX_TASKS; i++) {
        if (tasks[i].state == TASK_UNUSED) continue;
        places += 1 + tasks[i].task_room;
        if (!tasks[i].resources_cleaned) caps += exo_cap_room(tasks[i].id);
    }
    assert(caps == ALL && places == MAX_TASKS);
}

static struct task *of(exo_task_t id) {
    for (int i = 0; i < MAX_TASKS; i++)
        if (tasks[i].state != TASK_UNUSED && tasks[i].id == id) return &tasks[i];
    return 0;
}

/* The first task, which has everything. */
static exo_task_t start(void) {
    free_frames();
    exo_cap_init();
    sched_init(1);
    current_space = 1;
    this_cpu = 0;
    exo_task_t first = sched_create_user_task("init", entry, 0);
    assert(first == 1 && of(first)->parent == 0 && of(first)->task_room == MAX_TASKS - 1);
    assert(exo_cap_room(0) == 0 && exo_cap_room(first) == ALL - 1);   /* its stack is its own */
    check_books();
    return first;
}

/* A task `spawner` spawns, with `caps` of room and `can_spawn` tasks of its own. */
static exo_task_t child(exo_task_t spawner, uint32_t caps, uint32_t can_spawn) {
    exo_task_t id = sched_create_elf_task("child", 0x40000000, 0, 0, spawner, 1);
    assert(id && sched_activate_task(id));
    assert(sched_give_allowance(spawner, id, caps, can_spawn));
    return id;
}

static void test_spawning(void) {
    exo_task_t init = start();
    /* A task the kernel makes later is the first task's child, on a little of its room. */
    exo_task_t second = sched_create_user_task("probe", entry, 0);
    assert(second && of(second)->parent == init && of(second)->task_room == 0);
    assert(exo_cap_room(second) == KERNEL_TASK_CAPS - 1 && exo_cap_room(init) == ALL - 1 - KERNEL_TASK_CAPS);
    assert(of(init)->task_room == MAX_TASKS - 2);
    check_books();

    /* A spawned task has room for what was made for it and nothing over, and may spawn
     * nothing itself: both come out of its spawner's. */
    uint32_t room = exo_cap_room(init);
    exo_task_t made = sched_create_elf_task("prog", 0x40000000, 1000, 0, init, 5);
    assert(made && of(made)->parent == init && of(made)->task_room == 0);
    assert(exo_cap_room(made) == 4 && exo_cap_room(init) == room - 5);
    assert(of(init)->task_room == MAX_TASKS - 3);
    assert(sched_is_child(init, made) && !sched_is_child(made, init) && !sched_is_child(second, made));
    assert(!sched_is_child(0, init));
    check_books();
    unsigned frames = frames_out;
    assert(!sched_create_elf_task("none", 0x40000000, 0, 0, made, 1));       /* no task to spawn */
    assert(!sched_create_user_task("none", entry, made));
    assert(!sched_create_elf_task("none", 0x40000000, 0, 0, 77, 1));         /* no such spawner */
    assert(!sched_create_elf_task("none", 0x40000000, 0, 0, init, ALL));     /* more than it has */
    assert(frames_out == frames && exo_cap_room(init) == room - 5 && of(init)->task_room == MAX_TASKS - 3);
    check_books();
    /* However often a spawn is refused, nothing of it is left to be in the way of the next. */
    for (int i = 0; i < 3 * MAX_TASKS; i++) assert(!sched_create_elf_task("none", 0x40000000, 0, 0, init, ALL));
    exo_task_t after = sched_create_elf_task("prog", 0x40000000, 0, 0, init, 1);
    assert(after);
    sched_abort_task(after);
    /* The stack cannot be made: nothing is left behind, and the room goes back. */
    out_of_frames = true;
    assert(!sched_create_elf_task("none", 0x40000000, 0, 0, init, 3));
    out_of_frames = false;
    assert(exo_cap_room(init) == room - 5 && of(init)->task_room == MAX_TASKS - 3);
    check_books();
    /* A task whose loading is given up gives back what it was made with. */
    sched_abort_task(made);
    assert(!of(made) && exo_cap_room(init) == room && of(init)->task_room == MAX_TASKS - 2);
    check_books();
}

static void test_allowance(void) {
    exo_task_t init = start();
    exo_task_t a = child(init, 20, 3), b = child(init, 1, 1);
    assert(exo_cap_room(a) == 20 && of(a)->task_room == 3 && exo_cap_room(b) == 1);
    exo_task_t grandchild = child(a, 5, 1);
    assert(of(a)->task_room == 1 && of(grandchild)->task_room == 1 && exo_cap_room(a) == 14);
    check_books();
    /* Only to a task one spawned oneself: not a grandchild, not a sibling, not one's
     * spawner, not oneself, not a task that is not there. */
    assert(!sched_give_allowance(init, grandchild, 1, 0));
    assert(!sched_give_allowance(a, b, 1, 0) && !sched_give_allowance(a, init, 1, 0));
    assert(!sched_give_allowance(a, a, 1, 0) && !sched_give_allowance(a, 77, 1, 0));
    /* And only what one has, of each: with too little of either, nothing moves. */
    assert(!sched_give_allowance(a, grandchild, 15, 0) && !sched_give_allowance(a, grandchild, 1, 2));
    assert(exo_cap_room(a) == 14 && of(a)->task_room == 1 && exo_cap_room(grandchild) == 5);
    assert(sched_give_allowance(a, grandchild, 14, 1));
    assert(exo_cap_room(a) == 0 && of(a)->task_room == 0 && of(grandchild)->task_room == 2);
    check_books();

    /* What a task is told of itself (SYS_PS): the room it has, and the tasks it may spawn. */
    struct exo_task_info info;
    int place = 0;
    bool found = false;
    while (sched_next_task_info(grandchild, false, &place, &info)) {
        assert(info.id == grandchild && info.cap_room == 19 && info.task_room == 2);
        found = true;
    }
    assert(found);

    /* No task ends one it descends from, at any remove; any other, it may. */
    assert(!sched_kill_task(grandchild, a) && !sched_kill_task(grandchild, init) && !sched_kill_task(a, init));
    assert(of(a) && of(grandchild));
    exo_task_t cousin = child(b, 0, 0);
    assert(sched_kill_task(grandchild, cousin) && !of(cousin));
    assert(sched_descends_from(grandchild, a) && sched_descends_from(grandchild, init));
    assert(sched_descends_from(a, init) && !sched_descends_from(a, grandchild));
    assert(!sched_descends_from(grandchild, b) && !sched_descends_from(init, init));
    assert(!sched_descends_from(init, 0) && !sched_descends_from(77, init));
}

static void test_the_table_is_shared_out(void) {
    exo_task_t init = start();
    /* Fifteen more tasks and the table is full: nobody may spawn another. */
    for (int i = 0; i < MAX_TASKS - 1; i++) child(init, 0, 0);
    assert(of(init)->task_room == 0);
    assert(!sched_create_elf_task("none", 0x40000000, 0, 0, init, 1));
    check_books();
}

static void test_ending(void) {
    exo_task_t init = start();
    uint32_t room = exo_cap_room(init);
    unsigned frames = frames_out;
    exo_task_t a = child(init, 30, 4);
    /* It holds something of its own, has given some room on, and ends: all of it is
     * its spawner's again, and the slot. */
    assert(exo_cap_mint(a, CAP_ENDPOINT, a, CAP_RIGHT_READ));
    exo_task_t b = child(a, 10, 2), c = child(b, 3, 0), d = child(a, 0, 0);
    assert(sched_kill_task(0, a));
    assert(!of(a) && !of(b) && !of(c) && !of(d));               /* its children end with it */
    assert(exo_cap_room(init) == room && of(init)->task_room == MAX_TASKS - 1);
    assert(frames_out == frames && !sched_kill_task(0, a) && !sched_kill_task(0, init));
    check_books();
}

/* Another CPU is still running one of the tasks that ends: it is cleared away later,
 * and by then the task it would have given its room back to is gone. What it had goes
 * to the task that one's would have gone to. */
static void test_ending_out_of_order(void) {
    exo_task_t init = start();
    uint32_t room = exo_cap_room(init);
    exo_task_t x = child(init, 60, 5), a = child(x, 40, 3), b = child(a, 10, 1), c = child(b, 2, 0);
    of(b)->running_cpu = 1;
    unsigned sent = interrupts_sent;
    assert(sched_kill_task(0, a));
    /* A and C are gone; B has ended and waits for its CPU, and is X's to hear from. */
    assert(!of(a) && !of(c) && of(b)->state == TASK_ZOMBIE && of(b)->parent == x);
    assert(interrupts_sent == sent + 1 && !sched_get_task(b));
    assert(!sched_create_elf_task("none", 0x40000000, 0, 0, b, 1));   /* a task that has ended spawns nothing */
    assert(exo_cap_room(x) == 60 - 40 - 1 + (40 - 10 - 1) + 1 + (2 + 1));   /* A's and C's, not B's */
    check_books();
    /* X ends before B is cleared away: B is the first task's to hear from. */
    assert(sched_kill_task(0, x) && !of(x) && of(b)->parent == init);
    assert(interrupts_sent == sent + 1);                       /* B was told once; it has ended */
    assert(exo_cap_room(init) == room - (10 - 2 - 1) - 1);     /* all but B's room and its stack */
    check_books();
    of(b)->running_cpu = TASK_NO_CPU;
    sched_reap_zombies();
    assert(!of(b) && exo_cap_room(init) == room && of(init)->task_room == MAX_TASKS - 1);
    check_books();
}

static void test_a_task_that_ends_itself(void) {
    exo_task_t init = start();
    uint32_t room = exo_cap_room(init);
    exo_task_t a = child(init, 20, 2), b = child(a, 5, 0);
    assert(sched_slice_take(a) != EXO_INVALID_CAP);
    assert(sched_schedule(0) != 0 && tasks[current_idx[0]].id == a);
    sched_kill_current("test");                   /* A exits, or faults: B goes with it */
    assert(!sched_get_task(a) && !of(b));
    sched_cpu_resumed();                          /* this CPU is off A's stack: A can be cleared away */
    sched_reap_zombies();
    assert(!of(a) && exo_cap_room(init) == room && of(init)->task_room == MAX_TASKS - 1);
    check_books();
}

int main(void) {
    test_spawning();
    test_allowance();
    test_the_table_is_shared_out();
    test_ending();
    test_ending_out_of_order();
    test_a_task_that_ends_itself();
    free_frames();
    puts("Spawner and allowance tests passed");
    return 0;
}
