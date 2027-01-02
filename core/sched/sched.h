#ifndef _KERNEL_SCHED_H_
#define _KERNEL_SCHED_H_

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "cap/cap.h"
#include "ipc_message.h"

#define MAX_TASKS 16
/* The machine's CPU time is this many slices, which every CPU walks in turn. More than
 * there are tasks, so that every task can hold one and some can hold several. */
#define EXO_TIME_SLICES 32
_Static_assert(EXO_TIME_SLICES >= MAX_TASKS, "every task must be able to hold a time slice");

enum task_state {
    TASK_UNUSED = 0,
    TASK_RUNNABLE,
    TASK_ZOMBIE,
    TASK_LOADING,
    TASK_SENDING,
    TASK_RECEIVING,
    TASK_REPLY_WAIT,
    TASK_EVENT_WAIT,
    TASK_BLOCK_IO,
};

struct task {
    exo_task_t      id;
    enum task_state state;
    char            name[16];
    uint64_t        space;
    uint64_t        kstack_top;
    uint64_t        saved_frame;
    uint64_t        uid;
    uint64_t        gid;
    uint32_t        running_cpu;
    uint32_t        deferred_cpu;
#ifdef EXO_BENCH
    uint32_t        affinity;
#endif
    exo_task_t      parent;          /* the task that spawned it, or the one that took over when
                                        that one ended: where its room goes back to; 0 for the first */
    uint32_t        task_room;       /* how many tasks it may still spawn */
    bool            builtin_image;   /* it runs the kernel's built-in user image */
    bool            resources_cleaned;
    bool            stranded_reported; /* it has been said once that this task holds no time slice */
    bool            io_in_flight;
    uint64_t        io_generation;
    uint32_t        event_pending;
    uint32_t        doorbell_pending;
    uint32_t        doorbell_dead;
    uint32_t        mailbox_space_watch;
    bool            mailbox_space_pending;
    uint32_t        event_wait_mask;
    bool            event_wait_mailbox;
    bool            event_wait_doorbell;
    cap_id_t        event_wait_expected;
    exo_task_t      event_wait_peer;
    exo_task_t      ipc_wait_target;
    struct task    *ipc_send_head;
    struct task    *ipc_send_next;
    struct exo_ipc_message ipc_message;
    uint64_t        ipc_user_buffer;
    cap_id_t        ipc_reply;
    bool            ipc_copyout;
    bool            uses_fpu; /* it has the floating-point registers: kept for it while it is on no CPU */
};

/* User-visible task snapshot returned by SYS_PS */
struct exo_task_info {
    exo_task_t id;
    uint32_t   state;
    char       name[16];
    uint32_t   slices; /* the time slices it holds: with none it runs only on time it is lent */
    uint32_t   cap_room;  /* how many more capabilities it may come to hold */
    uint32_t   task_room; /* how many tasks it may still spawn */
};
_Static_assert(sizeof(struct exo_task_info) == 36, "copied to user programs: no padding");

void sched_init(uint64_t kernel_space);

/* What a task may consume is what its spawner gave it out of its own: room in the
 * capability table (cap.h) and tasks it may spawn in its turn. The first task has all of
 * both. A task is spawned with the room for what the kernel makes for it, its stack,
 * taken from its spawner's, and with no task of its own to spawn; sched_give_allowance()
 * adds to that. When a task ends, what it had goes back to its spawner, and its own
 * children end with it.
 *
 * A task the kernel makes after the first (spawner 0) is the first task's child, with a
 * little room from the first task's. */
exo_task_t sched_create_user_task(const char *name, void (*entry)(void), exo_task_t spawner);
/* `caps` of `spawner`'s room and `tasks` of the tasks it may spawn become `child`'s, a
 * task it spawned itself. False, and nothing moved, if it has less of either or the
 * task is not its child. */
bool       sched_give_allowance(exo_task_t spawner, exo_task_t child, uint32_t caps, uint32_t tasks);
/* Did `spawner` spawn `task`, which still runs? */
bool       sched_is_child(exo_task_t spawner, exo_task_t task);

/* Is `entry` an address in the built-in user image, where a task of it may start? */
bool       sched_builtin_entry(uint64_t entry);
/* A task of a program's own image, as its spawner builds it: made here with a stack and
 * nothing else in its address space, and room for that stack alone (0 if the spawner may
 * not, or it cannot be made). It runs no instruction until sched_start_task(), and until
 * then, and no longer, its spawner puts frames into it (exo_cap_place()), at the address
 * space sched_unstarted_space() names (0 for a task that is not the spawner's own child,
 * or has been started). One that is not to be started after all is ended with
 * sched_drop_task(), which needs no right to end tasks: nothing has run in it. */
exo_task_t sched_create_empty_task(const char *name, uint64_t uid, uint64_t gid, exo_task_t spawner);
uint64_t   sched_unstarted_space(exo_task_t spawner, exo_task_t id);
bool       sched_start_task(exo_task_t spawner, exo_task_t id, uint64_t entry_vaddr);
bool       sched_drop_task(exo_task_t spawner, exo_task_t id);
bool       sched_get_identity(exo_task_t id, uint64_t *uid, uint64_t *gid);
bool       sched_set_identity(exo_task_t id, uint64_t uid, uint64_t gid);

/* Look up active TCB slot index (0..MAX_TASKS-1) for a live task ID, or -1 */
int sched_get_task_slot(exo_task_t id);
struct task *sched_get_task(exo_task_t id);
struct task *sched_task_at_slot(int slot);
void sched_wake_task(struct task *task);
bool sched_current_blocked(void);
/* Hold the kernel lock. Cancel only before submission; complete only after DMA
 * can no longer touch task resources. Completion supplies a syscall status,
 * not a user-buffer copyout. Failed quiescence must retain the I/O reference. */
uint64_t sched_begin_block_io(exo_task_t id);
bool sched_cancel_block_io(exo_task_t id, uint64_t generation);
bool sched_complete_block_io(exo_task_t id, uint64_t generation, int status);

/* SYS_PS, one task at a time: describe the first task at or after *slot that the caller
 * may see (every task if privileged, otherwise its own) and move *slot past it. False
 * when none is left. Start with *slot = 0. */
bool sched_next_task_info(exo_task_t caller, bool privileged, int *slot, struct exo_task_info *out);

/* A time slice nobody holds becomes `holder`'s: its capability (CAP_TIME_SLICE, which
 * its holder may pass on), or EXO_INVALID_CAP when every slice is held. A slice is free
 * again when its capability is gone: revoked, or its holder has exited. */
cap_id_t sched_slice_take(exo_task_t holder);

void     sched_start(void);
uint64_t sched_schedule(uint64_t current_frame);
/* The timer has ticked: called first thing by the CPU that takes the timer interrupt.
 * The turns running now, on every CPU, end with this tick. */
void     sched_tick_begin(void);
/* Another CPU asked this one to go through the scheduler: the tick's word reaching it, a
 * wake-up for an idle CPU, a task of its own that was killed. As sched_schedule(), but
 * for one case: a task that was put on this CPU after the last tick, while the tick's
 * word was still on its way here, keeps its turn. Without this a turn that began in
 * those microseconds was ended at once, which is where a turn lent at a tick went
 * (found 2026-12-27: three workers lent turns 3:2:1 counted 2:1:1 on four CPUs). */
uint64_t sched_reschedule(uint64_t current_frame);

/* The task this CPU runs, whose saved frame is `tf`, has used a floating-point register
 * for the first time: from now on it has them (ports/outbound/fpu.h). False if it had
 * them already, if the CPU has none, or if the task has been ended meanwhile. */
struct trapframe;
bool     sched_fpu_start(struct trapframe *tf);
/* Return path of a device interrupt. A handler may have made a task runnable: a CPU
 * that was idle goes and runs it now instead of halting until the next timer tick. A
 * CPU that was running a task carries on with it. */
uint64_t sched_resume_after_irq(uint64_t current_frame);
/* A directed yield: the task this CPU runs gives the rest of its turn to `target`, which
 * runs here until this CPU next goes through the scheduler (the tick, at the latest).
 * The CPU's place in the round does not move: the turn is still the giver's, lent, and
 * the walk goes on from it afterwards. The target needs no slice of its own, which is how
 * a task runs others on its time. Returns the target's frame, or 0 and changes nothing if
 * the target cannot run here now: no such task, the giver itself, asleep, on another
 * CPU, or just off one. */
uint64_t sched_yield_to(uint64_t current_frame, exo_task_t target);
uint64_t sched_kill_current(const char *reason);
/* `killer` ends `target` (0: the kernel does), and the tasks it spawned with it. False for
 * the first task, for a task that is not there, and for a task `killer` descends from:
 * a task's end is its descendants' end, so none of them may bring it about. */
bool sched_kill_task(exo_task_t killer, exo_task_t target_id);
void sched_cpu_resumed(void);
/* Should the timer tick send this CPU to the scheduler? One that is running a task,
 * yes: its turn is up. An idle one only if some runnable task that holds a time slice
 * has no CPU, which also catches a task whose wake-up reached no idle CPU. With nothing
 * to run, idle CPUs are left asleep; a runnable task that holds no slice is nothing to run. */
bool sched_tick_needed(uint32_t cpu);
/* True while any CPU needs the tick; when false the tick can be paused. */
bool sched_any_tick_needed(void);
/* The machine is about to go quiet. A task that could run and holds no time slice will
 * then wait until somebody lends it a turn, which nobody awake is there to do: say so on
 * the console, once for each such task. It is what a spawner that forgot to give its
 * child a slice looks like, and nothing else would tell. */
void sched_report_stranded(void);
#ifdef EXO_BENCH
bool sched_set_affinity(exo_task_t id, uint32_t cpu, bool exclusive);
#endif
#endif /* !_KERNEL_SCHED_H_ */
