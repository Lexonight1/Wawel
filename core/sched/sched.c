#include "trace/trace.h"
#include "sched.h"
#include "console.h"
#include "context.h"
#include "fpu.h"
#include "exo_config.h"
#include "mm/pmm.h"
#include "mmu.h"
#include "task_hooks.h"
#include "smp.h"
#include "clock.h"
#include "devices.h"

#define TASK_NO_CPU UINT32_MAX

extern uint8_t _user_phys_start[];
extern uint8_t _user_phys_end[];

static struct task tasks[MAX_TASKS];
static int current_idx[EXO_MAX_CPUS];
static uint64_t base_kernel_space = 0;
static exo_task_t next_tid = 1;
static exo_task_t first_task;   /* the task the kernel made first, which has everything to give */
/* The room of a task the kernel makes after the first, out of the first task's. */
#define KERNEL_TASK_CAPS 16U
_Static_assert(EXO_CAP_ACCOUNTS >= MAX_TASKS, "every task has a count in the capability table");
static bool scheduler_started = false;
static bool all_done_reported = false;
#ifdef EXO_BENCH
static exo_task_t exclusive_owner[EXO_MAX_CPUS];
#endif

/* The machine's CPU time, as Aegis has it: a vector of slices that every CPU walks round
 * robin. A slice is its holder's turn. Who holds it is whoever owns its capability, so a
 * slice goes from task to task as any capability does, and is free again when its
 * capability is gone. With several CPUs a slice is a share under contention, not a
 * stretch of one CPU: a CPU with nothing else to do runs the next holder that can run. */
static cap_id_t slice_cap[EXO_TIME_SLICES]; /* each slice's capability; EXO_INVALID_CAP: nobody holds it */

/* The round the CPUs walk: the slices that are held, in the vector's order, each with its
 * holder's task slot (-1 while a holder that has exited still has its capabilities). It
 * is a note of what the capability table says, made again by slices_refresh() when a
 * slice has changed hands, so that a walk costs no lookup and passes no free slice. */
struct turn {
    uint8_t slice;
    int8_t  slot;
};
_Static_assert(EXO_TIME_SLICES <= UINT8_MAX && MAX_TASKS <= INT8_MAX, "a turn holds both in a byte");
static struct turn round[EXO_TIME_SLICES];
static uint32_t round_length;
static uint64_t slices_seen;               /* exo_cap_time_slice_changes() when the round was made */
static uint32_t round_place[EXO_MAX_CPUS]; /* where in the round each CPU's walk last stopped */
static uint8_t  last_slice[EXO_MAX_CPUS];  /* and at which slice, to find the place in a new round */

/* The timer ticks on one CPU, which then tells the others, and they hear it a little
 * later. A tick ends the turns that had begun before it: one that began on another CPU
 * after the tick, and before that CPU heard of it, is not this tick's to end. */
static uint64_t tick_number;                /* the ticks so far */
static uint64_t turn_began[EXO_MAX_CPUS];   /* the tick_number at which each CPU's task was put on it */

/* An empty slot. No CPU runs it or is still on its stack. */
static void reset_slot(int slot) {
    tasks[slot] = (struct task){
        .running_cpu = TASK_NO_CPU,
        .deferred_cpu = TASK_NO_CPU,
#ifdef EXO_BENCH
        .affinity = TASK_NO_CPU,
#endif
    };
}

/* Waiting in a syscall for something another task or a device will do. */
static bool is_blocked(enum task_state state) {
    return state == TASK_SENDING || state == TASK_RECEIVING || state == TASK_REPLY_WAIT ||
           state == TASK_EVENT_WAIT || state == TASK_BLOCK_IO;
}

static void copy_task_name(char dst[16], const char *src) {
    int i = 0;
    if (src) {
        while (src[i] && i < 15) {
            dst[i] = src[i];
            i++;
        }
    }
    while (i < 16) {
        dst[i++] = '\0';
    }
}

void sched_init(uint64_t kernel_space) {
    base_kernel_space = kernel_space;
    next_tid = 1;
    first_task = 0;
    scheduler_started = false;
    all_done_reported = false;
    for (uint32_t cpu = 0; cpu < EXO_MAX_CPUS; cpu++) {
        current_idx[cpu] = -1;
        round_place[cpu] = 0;
        last_slice[cpu] = EXO_TIME_SLICES - 1; /* so that its first walk begins at the first slice */
        turn_began[cpu] = 0;
#ifdef EXO_BENCH
        exclusive_owner[cpu] = 0;
#endif
    }
    for (uint32_t i = 0; i < EXO_TIME_SLICES; i++) slice_cap[i] = EXO_INVALID_CAP;
    round_length = 0;
    slices_seen = exo_cap_time_slice_changes();
    tick_number = 0;
    for (int i = 0; i < MAX_TASKS; i++) {
        reset_slot(i);
        exo_syscall_clear_mailbox(i);
    }
}

static size_t sched_cleanup_task(int slot) {
    struct task *t = &tasks[slot];
    if (t->resources_cleaned || t->io_in_flight) return 0;

    exo_syscall_io_cleanup(t->id);
#ifdef EXO_BENCH
    if (t->affinity < EXO_MAX_CPUS && exclusive_owner[t->affinity] == t->id) {
        exclusive_owner[t->affinity] = 0;
        arch_send_ipi(t->affinity, EXO_IPI_RESCHEDULE);
    }
#endif
    size_t reclaimed = exo_cap_revoke_by_owner(t->id);
    exo_cap_account_close(t->id, t->parent);
    exo_syscall_clear_mailbox(slot);
    t->resources_cleaned = true;
    return reclaimed;
}

/* The slot is empty again: the task that spawned its task, or took over from the one
 * that did, may spawn one more, and those this one never spawned. */
static void release_slot(int slot) {
    struct task *heir = sched_get_task(tasks[slot].parent);
    if (heir) heir->task_room += 1 + tasks[slot].task_room;
    reset_slot(slot);
}

/* A task's kernel stack is one frame; kstack_top is the kernel's pointer just past it. */
static void free_kernel_stack(const struct task *task) {
    if (task->kstack_top >= PAGE_SIZE) {
        pmm_free_frame(arch_ptr_phys((const void *)(uintptr_t)(task->kstack_top - PAGE_SIZE)));
    }
}

static void sched_reap_zombies(void) {
    uint64_t active_space = mmu_current_space();
    for (int i = 0; i < MAX_TASKS; i++) {
        if (tasks[i].state == TASK_ZOMBIE &&
            !tasks[i].io_in_flight &&
            tasks[i].running_cpu == TASK_NO_CPU &&
            tasks[i].deferred_cpu == TASK_NO_CPU &&
            tasks[i].space != active_space) {
            sched_cleanup_task(i);
            if (tasks[i].space != 0) {
                mmu_destroy_address_space(tasks[i].space, base_kernel_space);
            }
            free_kernel_stack(&tasks[i]);
            exo_syscall_clear_mailbox(i);
            release_slot(i);
        }
    }
}

static bool sched_has_tasks(void) {
    for (int i = 0; i < MAX_TASKS; i++) {
        if (tasks[i].state != TASK_UNUSED) return true;
    }
    return false;
}

static void sched_wake_idle_cpus(uint32_t current_cpu) {
    if (!scheduler_started) return;
    arch_tick_set(true); /* a task is runnable again: time slices and the safety net are back */

    uint32_t cpu_count = arch_cpu_count();
    if (cpu_count > EXO_MAX_CPUS) cpu_count = EXO_MAX_CPUS;
    for (uint32_t cpu = 0; cpu < cpu_count; cpu++) {
        if (cpu != current_cpu && current_idx[cpu] < 0) {
            arch_send_ipi(cpu, EXO_IPI_RESCHEDULE);
        }
    }
}

static bool map_in_image_user_code(uint64_t space) {
    uint64_t phys_start = arch_ptr_phys(_user_phys_start);
    uint64_t phys_end   = (arch_ptr_phys(_user_phys_end) + 0xFFFULL) & ~0xFFFULL;

    for (uint64_t off = 0; phys_start + off < phys_end; off += PAGE_SIZE) {
        if (!mmu_map_page(space, USER_CODE_BASE + off, phys_start + off,
                          MMU_MAP_READ | MMU_MAP_USER | MMU_MAP_EXEC)) {
            return false;
        }
    }
    return true;
}

static exo_task_t alloc_task_internal(const char *name, uint64_t entry_vaddr,
                                      bool map_builtin_user_code, enum task_state initial_state,
                                      exo_task_t spawner, uint32_t caps) {
    sched_reap_zombies();

    int slot = -1;
    for (int i = 0; i < MAX_TASKS; i++) {
        if (tasks[i].state == TASK_UNUSED) {
            slot = i;
            break;
        }
    }
    if (slot < 0) return 0;

    /* Who pays for it: its spawner, with a task it may spawn and the room for what is
     * made here. The first task pays nobody and is given everything. */
    bool first = !spawner && !first_task;
    if (!spawner && !first) {
        spawner = first_task;
        caps = KERNEL_TASK_CAPS;
    }
    struct task *parent = sched_get_task(spawner);
    if (!first && (!parent || !parent->task_room)) return 0;

    if (next_tid == 0) return 0;
    exo_task_t id = next_tid++;
    if (!exo_cap_account_open(id)) return 0;
    if (!exo_cap_room_give(spawner, id, first ? exo_cap_room(0) : caps)) {
        exo_cap_account_close(id, spawner);
        return 0;
    }

    uint64_t kstack_phys = pmm_alloc_frame();
    uint64_t space = kstack_phys ? mmu_create_address_space(base_kernel_space) : 0;
    cap_id_t stack_cap = EXO_INVALID_CAP;
    if (space && (!map_builtin_user_code || map_in_image_user_code(space)))
        stack_cap = exo_cap_mint(id, CAP_FRAME, 0, CAP_RIGHT_READ | CAP_RIGHT_WRITE);
    if (stack_cap == EXO_INVALID_CAP ||
        !exo_cap_bind_page(id, stack_cap, space, USER_STACK_VADDR, CAP_RIGHT_READ | CAP_RIGHT_WRITE)) {
        if (stack_cap != EXO_INVALID_CAP) exo_cap_revoke(0, stack_cap);
        if (space) mmu_destroy_address_space(space, base_kernel_space);
        if (kstack_phys) pmm_free_frame(kstack_phys);
        exo_cap_account_close(id, spawner);
        return 0;
    }
    uint64_t kstack_top = (uint64_t)(uintptr_t)arch_phys_ptr(kstack_phys) + PAGE_SIZE;

    uint64_t tf_addr = arch_init_user_context(kstack_top, entry_vaddr, USER_STACK_VADDR + PAGE_SIZE);

    exo_syscall_clear_mailbox(slot);
    tasks[slot] = (struct task){
        .id         = id,
        .state      = initial_state,
        .space  = space,
        .kstack_top = kstack_top,
        .saved_frame  = tf_addr,
        .running_cpu = TASK_NO_CPU,
        .deferred_cpu = TASK_NO_CPU,
#ifdef EXO_BENCH
        .affinity = TASK_NO_CPU,
#endif
        .builtin_image = map_builtin_user_code,
        .parent = spawner,
        .task_room = first ? MAX_TASKS - 1 : 0,
    };
    if (first) first_task = id;
    else parent->task_room--;
    copy_task_name(tasks[slot].name, name);
    all_done_reported = false;
    if (initial_state == TASK_RUNNABLE) {
        sched_wake_idle_cpus(arch_cpu_id());
    }

    return id;
}

exo_task_t sched_create_user_task(const char *name, void (*entry)(void), exo_task_t spawner) {
    /* Its stack is all that is made for it: the image is the kernel's own. */
    return alloc_task_internal(name, (uint64_t)(uintptr_t)entry, true, TASK_RUNNABLE, spawner, 1);
}

bool sched_is_child(exo_task_t spawner, exo_task_t task) {
    const struct task *child = sched_get_task(task);
    return spawner && child && child->parent == spawner;
}

/* Is `ancestor` the task `task` descends from, at any remove? */
static bool sched_descends_from(exo_task_t task, exo_task_t ancestor) {
    /* A line of descent is no longer than the table. */
    for (int depth = 0; depth < MAX_TASKS; depth++) {
        const struct task *at = sched_get_task(task);
        if (!at || !at->parent) return false;
        if (at->parent == ancestor) return true;
        task = at->parent;
    }
    return false;
}

bool sched_give_allowance(exo_task_t spawner, exo_task_t child, uint32_t caps, uint32_t tasks) {
    struct task *giver = sched_get_task(spawner), *taker = sched_get_task(child);
    if (!giver || !taker || taker->parent != spawner || giver->task_room < tasks ||
        !exo_cap_room_give(spawner, child, caps)) return false;
    giver->task_room -= tasks;
    taker->task_room += tasks;
    return true;
}

bool sched_builtin_entry(uint64_t entry) {
    uint64_t size = arch_ptr_phys(_user_phys_end) - arch_ptr_phys(_user_phys_start);
    return entry >= USER_CODE_BASE && entry - USER_CODE_BASE < size;
}

exo_task_t sched_create_empty_task(const char *name, uint64_t uid, uint64_t gid, exo_task_t spawner) {
    /* Its stack is all that is made for it: the image is its spawner's to put there. */
    exo_task_t id = alloc_task_internal(name, USER_CODE_BASE, false, TASK_LOADING, spawner, 1);
    if (id) sched_set_identity(id, uid, gid);
    return id;
}

/* The slot of a task that `spawner` has made and not started yet, or -1. */
static int unstarted_slot(exo_task_t spawner, exo_task_t id) {
    int slot = sched_is_child(spawner, id) ? sched_get_task_slot(id) : -1;
    return slot >= 0 && tasks[slot].state == TASK_LOADING ? slot : -1;
}

uint64_t sched_unstarted_space(exo_task_t spawner, exo_task_t id) {
    int slot = unstarted_slot(spawner, id);
    return slot >= 0 ? tasks[slot].space : 0;
}

bool sched_start_task(exo_task_t spawner, exo_task_t id, uint64_t entry_vaddr) {
    int slot = unstarted_slot(spawner, id);
    if (slot < 0) return false;
    tasks[slot].saved_frame = arch_init_user_context(tasks[slot].kstack_top, entry_vaddr,
                                                     USER_STACK_VADDR + PAGE_SIZE);
    tasks[slot].state = TASK_RUNNABLE;
    sched_wake_idle_cpus(arch_cpu_id());
    return true;
}

int sched_get_task_slot(exo_task_t id) {
    if (id == 0) return -1;
    for (int i = 0; i < MAX_TASKS; i++) {
        if (tasks[i].state != TASK_UNUSED && tasks[i].state != TASK_ZOMBIE &&
            tasks[i].id == id) {
            return i;
        }
    }
    return -1;
}

struct task *sched_get_task(exo_task_t id) {
    int slot = sched_get_task_slot(id);
    return slot < 0 ? 0 : &tasks[slot];
}

struct task *sched_task_at_slot(int slot) {
    if (slot < 0 || slot >= MAX_TASKS ||
        tasks[slot].state == TASK_UNUSED || tasks[slot].state == TASK_ZOMBIE) return 0;
    return &tasks[slot];
}

/* Make the round from the capability table: who holds each slice now. A slice whose
 * capability is gone is free. Each CPU's place is found again by the slice it last
 * stopped at, so that its walk goes on from there. */
static void round_rebuild(void) {
    slices_seen = exo_cap_time_slice_changes();
    round_length = 0;
    for (uint32_t i = 0; i < EXO_TIME_SLICES; i++) {
        exo_task_t holder = exo_cap_holder(slice_cap[i], CAP_TIME_SLICE);
        if (!holder) {
            slice_cap[i] = EXO_INVALID_CAP;
            continue;
        }
        round[round_length++] = (struct turn){.slice = (uint8_t)i, .slot = (int8_t)sched_get_task_slot(holder)};
    }
    for (uint32_t cpu = 0; cpu < EXO_MAX_CPUS; cpu++) {
        uint32_t passed = 0; /* the turns at or before the slice this CPU last stopped at */
        while (passed < round_length && round[passed].slice <= last_slice[cpu]) passed++;
        round_place[cpu] = passed ? passed - 1 : (round_length ? round_length - 1 : 0);
    }
}

/* The round is made again only when a slice's capability has changed hands or gone
 * since it was made. Everything that reads the round calls this first. A holder that has
 * exited keeps its slices until its capabilities are revoked, which counts as a change. */
static void slices_refresh(void) {
    if (exo_cap_time_slice_changes() != slices_seen) round_rebuild();
}

cap_id_t sched_slice_take(exo_task_t holder) {
    if (sched_get_task_slot(holder) < 0) return EXO_INVALID_CAP;
    slices_refresh();
    for (uint32_t i = 0; i < EXO_TIME_SLICES; i++) {
        if (slice_cap[i] != EXO_INVALID_CAP) continue;
        slice_cap[i] = exo_cap_mint(holder, CAP_TIME_SLICE, i, CAP_RIGHT_READ | CAP_RIGHT_GRANT);
        round_rebuild();
        return slice_cap[i];
    }
    return EXO_INVALID_CAP;
}

void sched_wake_task(struct task *task) {
    task->state = TASK_RUNNABLE;
    sched_wake_idle_cpus(arch_cpu_id());
}

bool sched_current_blocked(void) {
    uint32_t cpu = arch_cpu_id();
    if (cpu >= EXO_MAX_CPUS || current_idx[cpu] < 0) return false;
    return is_blocked(tasks[current_idx[cpu]].state);
}

uint64_t sched_begin_block_io(exo_task_t id) {
    struct task *task = sched_get_task(id);
    if (!task || task->state != TASK_RUNNABLE || task->io_in_flight ||
        task->running_cpu != arch_cpu_id() || task->io_generation == UINT64_MAX)
        return 0;
    task->io_generation++;
    task->io_in_flight = true;
    task->state = TASK_BLOCK_IO;
    return task->io_generation;
}

bool sched_cancel_block_io(exo_task_t id, uint64_t generation) {
    struct task *task = sched_get_task(id);
    if (!task || task->state != TASK_BLOCK_IO || !task->io_in_flight ||
        task->io_generation != generation || task->running_cpu != arch_cpu_id())
        return false;
    task->io_in_flight = false;
    task->state = TASK_RUNNABLE;
    return true;
}

bool sched_complete_block_io(exo_task_t id, uint64_t generation, int status) {
    for (int i = 0; i < MAX_TASKS; i++) {
        struct task *task = &tasks[i];
        if (task->state == TASK_UNUSED || task->id != id || !task->io_in_flight ||
           task->io_generation != generation) continue;
        if (task->state == TASK_ZOMBIE) {
           task->io_in_flight = false;
           return true;
        }
        if (task->state != TASK_BLOCK_IO || task->running_cpu != TASK_NO_CPU ||
           !task->saved_frame) return false;
        exo_syscall_io_finished((struct trapframe *)(uintptr_t)task->saved_frame, status);
        task->io_in_flight = false;
        sched_wake_task(task);
        return true;
    }
    return false;
}

bool sched_get_identity(exo_task_t id, uint64_t *uid, uint64_t *gid) {
    int slot = sched_get_task_slot(id);
    if (slot < 0) return false;
    *uid = tasks[slot].uid;
    *gid = tasks[slot].gid;
    return true;
}

bool sched_set_identity(exo_task_t id, uint64_t uid, uint64_t gid) {
    int slot = sched_get_task_slot(id);
    if (slot < 0) return false;
    tasks[slot].uid = uid;
    tasks[slot].gid = gid;
    return true;
}

bool sched_next_task_info(exo_task_t caller, bool privileged, int *slot, struct exo_task_info *out) {
    while (*slot >= 0 && *slot < MAX_TASKS) {
        const struct task *task = &tasks[(*slot)++];
        if (task->state == TASK_UNUSED || (!privileged && task->id != caller)) continue;
        out->id        = task->id;
        out->state     = (uint32_t)task->state;
        copy_task_name(out->name, task->name);
        out->slices    = 0;
        slices_refresh();
        for (uint32_t place = 0; place < round_length; place++)
            out->slices += round[place].slot == *slot - 1;
        out->cap_room  = exo_cap_room(task->id);
        out->task_room = task->task_room;
        return true;
    }
    return false;
}

#ifdef EXO_BENCH
static bool cpu_allowed(const struct task *task, uint32_t cpu) {
    if (exclusive_owner[cpu] && exclusive_owner[cpu] != task->id) return false;
    if (task->affinity != TASK_NO_CPU) return task->affinity == cpu;
    return true;
}

bool sched_set_affinity(exo_task_t id, uint32_t cpu, bool exclusive) {
    int slot = sched_get_task_slot(id);
    if (slot < 0 || cpu >= EXO_MAX_CPUS ||
        (exclusive_owner[cpu] && exclusive_owner[cpu] != id)) return false;
    if (exclusive) {
        for (int i = 0; i < MAX_TASKS; i++) {
            if (i != slot && tasks[i].state != TASK_UNUSED &&
                tasks[i].state != TASK_ZOMBIE && tasks[i].affinity == cpu) return false;
        }
    }
    uint32_t old_cpu = tasks[slot].affinity;
    if (old_cpu < EXO_MAX_CPUS && exclusive_owner[old_cpu] == id) {
        exclusive_owner[old_cpu] = 0;
        arch_send_ipi(old_cpu, EXO_IPI_RESCHEDULE);
    }
    tasks[slot].affinity = cpu;
    if (exclusive) exclusive_owner[cpu] = id;
    arch_send_ipi(cpu, EXO_IPI_RESCHEDULE);
    return true;
}
#endif

/* May this CPU run the task in `slot` now? Not one that another CPU runs or whose stack
 * another CPU is still on. The task this CPU runs already may carry on. */
static bool can_run(int slot, uint32_t cpu_idx) {
    const struct task *task = &tasks[slot];
    if (task->state != TASK_RUNNABLE) return false;
#ifdef EXO_BENCH
    if (!cpu_allowed(task, cpu_idx)) return false;
#endif
    if (task->running_cpu == cpu_idx) return true;
    return task->running_cpu == TASK_NO_CPU && task->deferred_cpu == TASK_NO_CPU;
}

/* The task stops being this CPU's. The CPU still uses the task's trap stack until it has
 * switched, so no other CPU may take the task before sched_cpu_resumed(). Every way off a
 * CPU is this one, a task's end included, so what it had in the floating-point registers
 * never stays there. */
static void leave_cpu(struct task *task, uint32_t cpu_idx) {
    if (task->uses_fpu) arch_fpu_save((uint32_t)(task - tasks));
    task->running_cpu = TASK_NO_CPU;
    task->deferred_cpu = cpu_idx;
}

/* The task in `slot` is this CPU's from here on; its saved frame is what to resume. */
static uint64_t run_task(uint32_t cpu_idx, int slot) {
    struct task *t = &tasks[slot];
    if (current_idx[cpu_idx] != slot)
        exo_trace(EXO_TRACE_SWITCH, t->id, current_idx[cpu_idx] >= 0 ? tasks[current_idx[cpu_idx]].id : 0,
                  last_slice[cpu_idx]);
    current_idx[cpu_idx] = slot;
    /* A task that was here all along still has its registers. */
    if (t->uses_fpu && t->running_cpu != cpu_idx) arch_fpu_load((uint32_t)slot);
    t->running_cpu = cpu_idx;
    turn_began[cpu_idx] = tick_number;

    arch_set_kernel_stack(t->kstack_top);
    exo_syscall_set_current_task(t->id);
    if (mmu_current_space() != t->space) {
        mmu_switch_space(t->space);
    }

    exo_syscall_io_resume(t, (struct trapframe *)(uintptr_t)t->saved_frame);
    exo_sync_ipc_complete(t, (struct trapframe *)(uintptr_t)t->saved_frame);
    sched_reap_zombies();
    return t->saved_frame;
}

/* Whose turn it is on this CPU: the holder of the first slice, after the one this CPU's
 * walk last stopped at, whose holder can run here. A slice whose holder is asleep is
 * passed over at once, and the walk ends on the slice it started from, so a task with
 * nobody to give way to carries on. -1: no slice's holder can run, and the CPU idles;
 * a task that holds no slice is not chosen here at all. */
static int pick_next_runnable(uint32_t cpu_idx) {
    slices_refresh();
    uint32_t place = round_place[cpu_idx];
    for (uint32_t step = 0; step < round_length; step++) {
        if (++place >= round_length) place = 0;
        int slot = round[place].slot;
        if (slot >= 0 && can_run(slot, cpu_idx)) {
            round_place[cpu_idx] = place;
            last_slice[cpu_idx] = round[place].slice;
            return slot;
        }
    }
    return -1;
}

uint64_t sched_resume_after_irq(uint64_t current_frame) {
    uint32_t cpu_idx = arch_cpu_id();
    bool idle = cpu_idx < EXO_MAX_CPUS && current_idx[cpu_idx] < 0;
    return idle ? sched_schedule(current_frame) : current_frame;
}

bool sched_tick_needed(uint32_t cpu) {
    if (cpu >= EXO_MAX_CPUS) return false;
    if (current_idx[cpu] >= 0) return true;
    slices_refresh();
    for (uint32_t place = 0; place < round_length; place++) {
        int slot = round[place].slot;
        if (slot >= 0 && tasks[slot].state == TASK_RUNNABLE && tasks[slot].running_cpu == TASK_NO_CPU)
            return true;
    }
    return false;
}

bool sched_any_tick_needed(void) {
    uint32_t cpu_count = arch_cpu_count();
    if (cpu_count > EXO_MAX_CPUS) cpu_count = EXO_MAX_CPUS;
    for (uint32_t cpu = 0; cpu < cpu_count; cpu++)
        if (sched_tick_needed(cpu)) return true;
    return false;
}

void sched_report_stranded(void) {
    bool holds_slice[MAX_TASKS] = {false};
    slices_refresh();
    for (uint32_t place = 0; place < round_length; place++)
        if (round[place].slot >= 0) holds_slice[round[place].slot] = true;

    for (int i = 0; i < MAX_TASKS; i++) {
        struct task *task = &tasks[i];
        if (task->state != TASK_RUNNABLE || task->running_cpu != TASK_NO_CPU || holds_slice[i] ||
            task->stranded_reported) continue;
        task->stranded_reported = true;
        kprint("[SCHED] Task ");
        kprint_hex(task->id);
        kprint(" (");
        kprint(task->name);
        kprint(") can run but holds no time slice: it waits to be lent a turn.\n");
    }
}

void sched_cpu_resumed(void) {
    uint32_t cpu_idx = arch_cpu_id();
    if (cpu_idx >= EXO_MAX_CPUS) return;

    for (int i = 0; i < MAX_TASKS; i++) {
        if (tasks[i].deferred_cpu == cpu_idx) {
            tasks[i].deferred_cpu = TASK_NO_CPU;
        }
    }
}

uint64_t sched_schedule(uint64_t current_frame) {
    uint32_t cpu_idx = arch_cpu_id();
    if (cpu_idx >= EXO_MAX_CPUS) return 0;

    int previous = current_idx[cpu_idx];
    bool previous_runnable = false;
    if (previous >= 0) {
        struct task *current = &tasks[previous];
#ifdef EXO_BENCH
        if (current->state == TASK_RUNNABLE && !cpu_allowed(current, cpu_idx)) {
            /* Pinned elsewhere: hand it off like a blocked task. */
            current->saved_frame = current_frame;
            leave_cpu(current, cpu_idx);
        } else
#endif
        if (current->state == TASK_RUNNABLE) {
            current->saved_frame = current_frame;
            previous_runnable = true;
        } else if (current->state == TASK_ZOMBIE) {
            sched_cleanup_task(previous);
            leave_cpu(current, cpu_idx);
        } else if (is_blocked(current->state)) {
            current->saved_frame = current_frame;
            leave_cpu(current, cpu_idx);
        }
    }

    int next = pick_next_runnable(cpu_idx);
    /* It is another task's turn, or nobody's: the task leaves this CPU. */
    if (previous_runnable && next != previous) leave_cpu(&tasks[previous], cpu_idx);
    if (next >= 0) return run_task(cpu_idx, next);

    if (previous >= 0) exo_trace(EXO_TRACE_SWITCH, 0, tasks[previous].id, last_slice[cpu_idx]);
    current_idx[cpu_idx] = -1;
    exo_syscall_set_current_task(0);
    if (mmu_current_space() != base_kernel_space) {
        mmu_switch_space(base_kernel_space);
    }
    sched_reap_zombies();

    if (!all_done_reported && !sched_has_tasks()) {
        kprint("[SCHED] All user tasks finished & reaped. System idle.\n");
        all_done_reported = true;
    }
    return 0;
}

void sched_tick_begin(void) {
    tick_number++;
}

uint64_t sched_reschedule(uint64_t current_frame) {
    uint32_t cpu_idx = arch_cpu_id();
    if (cpu_idx < EXO_MAX_CPUS && current_idx[cpu_idx] >= 0 && turn_began[cpu_idx] == tick_number &&
        can_run(current_idx[cpu_idx], cpu_idx)) return current_frame;
    return sched_schedule(current_frame);
}

uint64_t sched_yield_to(uint64_t current_frame, exo_task_t target) {
    uint32_t cpu_idx = arch_cpu_id();
    int slot = sched_get_task_slot(target);
    if (cpu_idx >= EXO_MAX_CPUS || current_idx[cpu_idx] < 0 || slot < 0 ||
        slot == current_idx[cpu_idx] || !can_run(slot, cpu_idx)) return 0;

    struct task *giver = &tasks[current_idx[cpu_idx]];
    giver->saved_frame = current_frame;
    leave_cpu(giver, cpu_idx);
    return run_task(cpu_idx, slot);
}

bool sched_fpu_start(struct trapframe *tf) {
    uint32_t cpu_idx = arch_cpu_id();
    if (cpu_idx >= EXO_MAX_CPUS || current_idx[cpu_idx] < 0) return false;
    struct task *task = &tasks[current_idx[cpu_idx]];
    if (task->state != TASK_RUNNABLE || task->uses_fpu || !arch_fpu_start(tf)) return false;
    task->uses_fpu = true;
    return true;
}

static void kill_slot(int slot);

/* The task in `slot` will run no more: make it a zombie and let everything that was
 * waiting on it know. Its resources are reclaimed separately, once it is off every CPU.
 * The tasks it spawned end with it. Each of them, and each that has ended and is not
 * yet cleared away, gives what it had to the task this one would have given its own to:
 * so whatever order they are cleared away in, nothing is given to a task that is gone
 * and nothing is given twice. */
static void end_task(int slot) {
    exo_task_t id = tasks[slot].id, heir = tasks[slot].parent;
    exo_sync_ipc_exit(&tasks[slot]);
    tasks[slot].state = TASK_ZOMBIE;
    exo_block_async_task_exit(id);
    exo_notification_task_exit(id);
    arch_devices_task_exit(id);
    for (int i = 0; i < MAX_TASKS; i++) {
        if (tasks[i].state == TASK_UNUSED || tasks[i].parent != id) continue;
        tasks[i].parent = heir;
        if (tasks[i].state != TASK_ZOMBIE) kill_slot(i);
    }
}

uint64_t sched_kill_current(const char *reason) {
    uint32_t cpu_idx = arch_cpu_id();
    if (cpu_idx < EXO_MAX_CPUS && current_idx[cpu_idx] >= 0) {
        int slot = current_idx[cpu_idx];
        exo_task_t dead_id = tasks[slot].id;
        end_task(slot);
        size_t reclaimed = sched_cleanup_task(slot);

        kprint("[SCHED] Terminating Task ");
        kprint_hex(dead_id);
        kprint(" (");
        kprint(reason);
        kprint(", reclaimed caps: ");
        kprint_hex(reclaimed);
        kprint(")\n");

    }
    return sched_schedule(0);
}

/* End the task in `slot`, which is not this CPU's own. One that another CPU is running
 * is cleared away when that CPU has left it. */
static void kill_slot(int slot) {
    exo_task_t id = tasks[slot].id;
    uint32_t running_cpu = tasks[slot].running_cpu;
    end_task(slot);

    if (running_cpu == TASK_NO_CPU) {
        size_t reclaimed = sched_cleanup_task(slot);
        kprint("[SCHED] Killed Task ");
        kprint_hex(id);
        kprint(" (reclaimed caps: ");
        kprint_hex(reclaimed);
        kprint(")\n");
    } else {
        arch_send_ipi(running_cpu, EXO_IPI_RESCHEDULE);
        kprint("[SCHED] Requested termination of Task ");
        kprint_hex(id);
        kprint(" on CPU ");
        kprint_hex(running_cpu);
        kprint("\n");
    }
}

bool sched_kill_task(exo_task_t killer, exo_task_t target_id) {
    int slot = target_id > 1 ? sched_get_task_slot(target_id) : -1;
    if (slot < 0 || sched_descends_from(killer, target_id)) return false;
    kill_slot(slot);
    /* Only now: a task and those it spawned are cleared away once all of them have ended. */
    sched_reap_zombies();
    return true;
}

bool sched_drop_task(exo_task_t spawner, exo_task_t id) {
    int slot = unstarted_slot(spawner, id);
    if (slot < 0) return false;
    kill_slot(slot);
    sched_reap_zombies();
    return true;
}

void sched_start(void) {
    scheduler_started = true;
    uint64_t first_frame = sched_schedule(0);
    uint32_t current_cpu = arch_cpu_id();
    uint32_t cpu_count = arch_cpu_count();
    if (cpu_count > EXO_MAX_CPUS) cpu_count = EXO_MAX_CPUS;
    for (uint32_t cpu = 0; cpu < cpu_count; cpu++) {
        if (cpu != current_cpu) {
            arch_send_ipi(cpu, EXO_IPI_RESCHEDULE);
        }
    }
    if (first_frame == 0) {
        arch_enter_idle(arch_cpu_idle_stack_top());
    }
    arch_enter_user_context(first_frame);
}
