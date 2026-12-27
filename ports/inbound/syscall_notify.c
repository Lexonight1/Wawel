#include "syscall_internal.h"
#include "sched/sched.h"

#define NOTIFICATION_BITS 32U
#define WAIT_MAX_NOTIFICATIONS 8U
_Static_assert(MAX_TASKS <= 32, "mailbox-space watcher mask is too small");

void exo_mailbox_space_available(int slot) {
    if (slot < 0 || slot >= MAX_TASKS || slot >= 32) return;
    uint32_t mask = 1U << slot;
    for (int i = 0; i < MAX_TASKS; i++) {
        struct task *task = sched_task_at_slot(i);
        if (!task || !(task->mailbox_space_watch & mask)) continue;
        task->mailbox_space_watch &= ~mask;
        task->mailbox_space_pending = true;
        exo_notification_mailbox_ready(task->id, EXO_INVALID_CAP);
    }
}

static uint64_t notification_resource(exo_task_t target, uint32_t bit) {
    return ((uint64_t)target << 32) | bit;
}

bool exo_notification_ring_kernel(cap_id_t doorbell) {
    const struct exo_cap *cap = exo_cap_lookup(0, doorbell, CAP_RIGHT_WRITE);
    if (!cap || cap->type != CAP_DOORBELL || (uint32_t)cap->resource >= NOTIFICATION_BITS)
        return false;
    struct task *target = sched_get_task((exo_task_t)(cap->resource >> 32));
    if (!target || target->state == TASK_LOADING) return false;
    target->doorbell_pending |= 1U << (uint32_t)cap->resource;
    exo_notification_mailbox_ready(target->id, EXO_INVALID_CAP);
    return true;
}

void exo_notification_mailbox_ready(exo_task_t target, cap_id_t item) {
    struct task *task = sched_get_task(target);
    if (task && task->state == TASK_EVENT_WAIT &&
        ((item == EXO_INVALID_CAP && task->event_wait_doorbell) ||
         (item != EXO_INVALID_CAP && task->event_wait_mailbox &&
          (task->event_wait_expected == EXO_INVALID_CAP || task->event_wait_expected == item))))
        sched_wake_task(task);
}

void exo_notification_task_exit(exo_task_t dead) {
    size_t cursor = 0;
    uint64_t resource;
    while (exo_cap_next_writable(CAP_NOTIFICATION, dead, &cursor, &resource)) {
        exo_task_t target_id = (exo_task_t)(resource >> 32);
        uint32_t bit = (uint32_t)resource;
        struct task *target = sched_get_task(target_id);
        if (!target || target_id == dead || bit >= NOTIFICATION_BITS) continue;
        uint32_t mask = 1U << bit;
        target->event_pending |= mask;
        if (target->state == TASK_EVENT_WAIT && (target->event_wait_mask & mask))
            sched_wake_task(target);
    }
    cursor = 0;
    while (exo_cap_next_writable(CAP_DOORBELL, dead, &cursor, &resource)) {
        exo_task_t target_id = (exo_task_t)(resource >> 32);
        uint32_t bit = (uint32_t)resource;
        struct task *target = sched_get_task(target_id);
        if (!target || target_id == dead || bit >= NOTIFICATION_BITS) continue;
        uint32_t mask = 1U << bit;
        target->doorbell_pending |= mask;
        target->doorbell_dead |= mask;
        exo_notification_mailbox_ready(target_id, EXO_INVALID_CAP);
    }
    for (int i = 0; i < MAX_TASKS; i++) {
        struct task *task = sched_task_at_slot(i);
        if (!task || task->state != TASK_EVENT_WAIT || task->event_wait_peer != dead)
            continue;
        struct trapframe *tf = (struct trapframe *)(uintptr_t)task->saved_frame;
        arch_syscall_return(tf, exo_mailbox_contains(task->id, task->event_wait_expected)
                                ? 0 : (uint64_t)-1);
        sched_wake_task(task);
    }
}

static cap_id_t create_event(struct task *task, enum cap_type type, uint16_t rights) {
    if (!task || !rights || (rights & ~CAP_RIGHT_ALL) != 0) return EXO_INVALID_CAP;
    for (uint32_t bit = 0; bit < NOTIFICATION_BITS; bit++) {
        uint64_t resource = notification_resource(task->id, bit);
        if (exo_cap_resource_in_use(type, resource)) continue;
        cap_id_t cap = exo_cap_mint(task->id, type, resource, rights);
        if (cap != EXO_INVALID_CAP) {
            if (type == CAP_NOTIFICATION) task->event_pending &= ~(1U << bit);
            else {
                task->doorbell_pending &= ~(1U << bit);
                task->doorbell_dead &= ~(1U << bit);
            }
        }
        return cap;
    }
    return EXO_INVALID_CAP;
}

static int notify(exo_task_t caller, cap_id_t id) {
    const struct exo_cap *cap = exo_cap_lookup(caller, id, CAP_RIGHT_WRITE);
    if (!cap || cap->type != CAP_NOTIFICATION) return -1;
    uint32_t bit = (uint32_t)cap->resource;
    struct task *target = sched_get_task((exo_task_t)(cap->resource >> 32));
    if (!target || target->state == TASK_LOADING || bit >= NOTIFICATION_BITS) return -1;
    uint32_t mask = 1U << bit;
    target->event_pending |= mask;
    if (target->state == TASK_EVENT_WAIT && (target->event_wait_mask & mask))
        sched_wake_task(target);
    return 0;
}

static int wait_any(struct task *task, uint64_t space, uint64_t address,
                    uint64_t count, uint64_t include_mailbox) {
    if (!task || count > WAIT_MAX_NOTIFICATIONS || include_mailbox > 1 ||
        (!count && !include_mailbox)) return -1;
    cap_id_t ids[WAIT_MAX_NOTIFICATIONS];
    if (count) {
        if (!exo_validate_user_buffer(space, address, count * sizeof(ids[0]), false))
            return -1;
        exo_copy_from_user(ids, address, count * sizeof(ids[0]));
    }

    uint32_t mask = 0;
    for (uint64_t i = 0; i < count; i++) {
        const struct exo_cap *cap = exo_cap_lookup(task->id, ids[i], CAP_RIGHT_READ);
        if (!cap || cap->type != CAP_NOTIFICATION ||
            (exo_task_t)(cap->resource >> 32) != task->id ||
            (uint32_t)cap->resource >= NOTIFICATION_BITS) return -1;
        mask |= 1U << (uint32_t)cap->resource;
    }
    uint32_t pending = task->event_pending & mask;
    if (pending || (include_mailbox && exo_mailbox_contains(task->id, EXO_INVALID_CAP))) {
        task->event_pending &= ~pending;
        return 0;
    }
    task->event_wait_mask = mask;
    task->event_wait_mailbox = include_mailbox != 0;
    task->event_wait_doorbell = false;
    task->event_wait_expected = EXO_INVALID_CAP;
    task->event_wait_peer = 0;
    task->state = TASK_EVENT_WAIT;
    return 0;
}

bool exo_dispatch_notification_syscall(exo_task_t caller, uint64_t space, uint64_t number,
                                       struct trapframe *tf) {
    if (number == SYS_CAP_MINT &&
        (arch_syscall_arg(tf, 0) == CAP_NOTIFICATION || arch_syscall_arg(tf, 0) == CAP_DOORBELL)) {
        struct task *task = sched_get_task(caller);
        arch_syscall_return(tf, arch_syscall_arg(tf, 1) == 0 && arch_syscall_arg(tf, 2) <= CAP_RIGHT_ALL
                                ? create_event(task, (enum cap_type)arch_syscall_arg(tf, 0),
                                               (uint16_t)arch_syscall_arg(tf, 2))
                                : EXO_INVALID_CAP);
        return true;
    }
    if (number == SYS_DOORBELL_SEND) {
        const struct exo_cap *cap = exo_cap_lookup(caller, (cap_id_t)arch_syscall_arg(tf, 0),
                                                   CAP_RIGHT_WRITE);
        struct task *target = cap && cap->type == CAP_DOORBELL
                              ? sched_get_task((exo_task_t)(cap->resource >> 32)) : NULL;
        uint32_t bit = cap ? (uint32_t)cap->resource : NOTIFICATION_BITS;
        if (!target || target->state == TASK_LOADING || bit >= NOTIFICATION_BITS) {
            arch_syscall_return(tf, (uint64_t)-1);
        } else {
            target->doorbell_pending |= 1U << bit;
            exo_notification_mailbox_ready(target->id, EXO_INVALID_CAP);
            arch_syscall_return(tf, 0);
        }
        return true;
    }
    if (number == SYS_MAILBOX_TAKE_DOORBELLS) {
        struct task *task = sched_get_task(caller);
        if (!task) {
            arch_syscall_return(tf, 0);
        } else {
            arch_syscall_return(tf, ((uint64_t)task->doorbell_dead << 32) | task->doorbell_pending);
            task->doorbell_dead = task->doorbell_pending = 0;
            task->mailbox_space_pending = false;
        }
        return true;
    }
    if (number == SYS_MAILBOX_WAIT) {
        struct task *task = sched_get_task(caller);
        bool include_caps = arch_syscall_arg(tf, 0) != 0;
        if (!task || arch_syscall_arg(tf, 0) > 1) {
            arch_syscall_return(tf, (uint64_t)-1);
        } else if (task->doorbell_pending || task->mailbox_space_pending ||
                   (include_caps && exo_mailbox_contains(caller, EXO_INVALID_CAP))) {
            arch_syscall_return(tf, 0);
        } else {
            task->event_wait_mask = 0;
            task->event_wait_mailbox = include_caps;
            task->event_wait_doorbell = true;
            task->event_wait_expected = EXO_INVALID_CAP;
            task->event_wait_peer = 0;
            task->state = TASK_EVENT_WAIT;
            arch_syscall_return(tf, 0);
        }
        return true;
    }
    if (number == SYS_CAP_NOTIFY) {
        arch_syscall_return(tf,
                            (uint64_t)(int64_t)notify(caller, (cap_id_t)arch_syscall_arg(tf, 0)));
        return true;
    }
    if (number == SYS_CAP_WAIT_ANY) {
        arch_syscall_return(tf, (uint64_t)(int64_t)wait_any(sched_get_task(caller), space,
                                                            arch_syscall_arg(tf, 0),
                                                            arch_syscall_arg(tf, 1),
                                                            arch_syscall_arg(tf, 2)));
        return true;
    }
    if (number == SYS_CAP_WAIT_FOR) {
        struct task *task = sched_get_task(caller);
        cap_id_t expected = (cap_id_t)arch_syscall_arg(tf, 0);
        exo_task_t peer = (exo_task_t)arch_syscall_arg(tf, 1);
        if (!task || !expected || !peer) {
            arch_syscall_return(tf, (uint64_t)-1);
        } else if (exo_mailbox_contains(caller, expected)) {
            arch_syscall_return(tf, 0);
        } else if (!sched_get_task(peer)) {
            arch_syscall_return(tf, (uint64_t)-1);
        } else {
            task->event_wait_mask = 0;
            task->event_wait_mailbox = true;
            task->event_wait_doorbell = false;
            task->event_wait_expected = expected;
            task->event_wait_peer = peer;
            task->state = TASK_EVENT_WAIT;
            arch_syscall_return(tf, 0);
        }
        return true;
    }
    return false;
}
