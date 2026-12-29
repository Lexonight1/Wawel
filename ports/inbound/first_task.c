#include "first_task.h"
#include "sched/sched.h"
#include "syscall.h"

bool exo_delegate_cap(exo_task_t dest, cap_id_t cap, uint16_t rights) {
    return cap != EXO_INVALID_CAP && exo_mailbox_send(0, dest, cap, 0) &&
           exo_cap_grant(0, cap, dest, rights);
}

/* What the devices are for, which drivers run and who gets what, time included, is the
 * first task's to decide (adapters/user/drivers/init_task.c). */
const char *exo_first_task_start(void (*entry)(void), uint64_t disk_resource) {
    /* The one time slice the kernel gives anyone: the first task's, to start on. */
    exo_task_t init_tid = sched_create_user_task("init", entry, 0);
    if (!init_tid || sched_slice_take(init_tid) == EXO_INVALID_CAP)
        return "[BOOT] FATAL: Could not create the first task.\n";

    cap_id_t devices_cap = exo_cap_mint(0, CAP_DEVICES, 0, CAP_RIGHT_READ | CAP_RIGHT_GRANT);
    cap_id_t disk_cap = exo_cap_mint(0, CAP_DISK, disk_resource,
                                     CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_GRANT);
    cap_id_t insp_cap = exo_cap_mint(0, CAP_INSPECT, 0, CAP_RIGHT_READ | CAP_RIGHT_GRANT);
    cap_id_t time_cap = exo_cap_mint(0, CAP_TIME_POOL, 0, CAP_RIGHT_READ | CAP_RIGHT_GRANT);
    /* A second right to inspect tasks, for the task that shows the console log on the
     * display. The right cannot be copied, and the first one goes on to whoever starts the
     * programs. It is made the first task's own without a message: a mailbox holds the
     * four above, and the first task finds this one among what it holds. */
    cap_id_t log_cap = exo_cap_mint(0, CAP_INSPECT, 0, CAP_RIGHT_READ | CAP_RIGHT_GRANT);
    if (!exo_delegate_cap(init_tid, devices_cap, CAP_RIGHT_READ) ||
        !exo_delegate_cap(init_tid, time_cap, CAP_RIGHT_READ | CAP_RIGHT_GRANT) ||
        !exo_delegate_cap(init_tid, disk_cap, CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_GRANT) ||
        !exo_delegate_cap(init_tid, insp_cap, CAP_RIGHT_READ | CAP_RIGHT_GRANT) ||
        !exo_cap_grant(0, log_cap, init_tid, CAP_RIGHT_READ | CAP_RIGHT_GRANT))
        return "[BOOT] FATAL: Could not hand the machine to the first task.\n";
    return 0;
}
