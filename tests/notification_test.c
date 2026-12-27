#include <assert.h>
#include <stdio.h>
#include "syscall_internal.h"
#include "test_frame_arch.h"
#include "sched/sched.h"

static struct task tasks[2] = {
    {.id = 1, .state = TASK_RUNNABLE},
    {.id = 2, .state = TASK_RUNNABLE},
};
static struct exo_cap caps[16];
static cap_id_t mailbox_item;

struct task *sched_get_task(exo_task_t id) {
    return id >= 1 && id <= 2 ? &tasks[id - 1] : NULL;
}

void sched_wake_task(struct task *task) {
    task->state = TASK_RUNNABLE;
}

struct task *sched_task_at_slot(int slot) {
    return slot >= 0 && slot < 2 ? &tasks[slot] : NULL;
}

bool exo_mailbox_contains(exo_task_t target, cap_id_t expected) {
    return target == 1 && mailbox_item &&
           (expected == EXO_INVALID_CAP || expected == mailbox_item);
}

bool exo_validate_user_buffer(uint64_t space, uint64_t address, size_t size, bool write) {
    (void)space;
    (void)size;
    (void)write;
    return address != 0;
}

bool exo_cap_resource_in_use(enum cap_type type, uint64_t resource) {
    for (size_t i = 0; i < 16; i++)
        if (caps[i].type == type && caps[i].resource == resource) return true;
    return false;
}

bool exo_cap_next_writable(enum cap_type type, exo_task_t owner, size_t *cursor,
                           uint64_t *resource) {
    while (*cursor < 16) {
        const struct exo_cap *cap = &caps[(*cursor)++];
        if (cap->type == type && cap->owner == owner && (cap->rights & CAP_RIGHT_WRITE)) {
            *resource = cap->resource;
            return true;
        }
    }
    return false;
}

cap_id_t exo_cap_mint(exo_task_t owner, enum cap_type type, uint64_t resource, uint16_t rights) {
    for (size_t i = 0; i < 16; i++) {
        if (caps[i].type == CAP_NONE) {
            caps[i] = (struct exo_cap){
                .id = (cap_id_t)i + 1, .owner = owner, .type = type,
                .resource = resource, .rights = rights,
            };
            return caps[i].id;
        }
    }
    return EXO_INVALID_CAP;
}

const struct exo_cap *exo_cap_lookup(exo_task_t owner, cap_id_t id, uint16_t rights) {
    if (!id || id > 16) return NULL;
    const struct exo_cap *cap = &caps[id - 1];
    return cap->type != CAP_NONE && cap->owner == owner && (cap->rights & rights) == rights
           ? cap : NULL;
}

static uint64_t call(exo_task_t caller, uint64_t op, uint64_t a, uint64_t b, uint64_t c) {
    struct trapframe tf = test_syscall_frame(op, a, b, c, 0);
    assert(exo_dispatch_notification_syscall(caller, 0, op, &tf));
    return test_syscall_result(&tf);
}

int main(void) {
    cap_id_t event = call(1, SYS_CAP_MINT, CAP_NOTIFICATION, 0, CAP_RIGHT_ALL);
    cap_id_t other = call(1, SYS_CAP_MINT, CAP_NOTIFICATION, 0, CAP_RIGHT_ALL);
    assert(event && other && caps[event - 1].resource != caps[other - 1].resource);
    cap_id_t writer = exo_cap_mint(2, CAP_NOTIFICATION, caps[event - 1].resource, CAP_RIGHT_WRITE);
    cap_id_t second_writer = exo_cap_mint(2, CAP_NOTIFICATION, caps[other - 1].resource, CAP_RIGHT_WRITE);

    assert(call(2, SYS_CAP_NOTIFY, writer, 0, 0) == 0);
    assert(call(1, SYS_CAP_WAIT_ANY, (uintptr_t)&event, 1, 1) == 0);
    assert(tasks[0].state == TASK_RUNNABLE && tasks[0].event_pending == 0);

    assert(call(1, SYS_CAP_WAIT_ANY, (uintptr_t)&event, 1, 1) == 0);
    assert(tasks[0].state == TASK_EVENT_WAIT);
    assert(call(2, SYS_CAP_NOTIFY, second_writer, 0, 0) == 0);
    assert(tasks[0].state == TASK_EVENT_WAIT);
    assert(call(2, SYS_CAP_NOTIFY, writer, 0, 0) == 0);
    assert(tasks[0].state == TASK_RUNNABLE);
    assert(call(1, SYS_CAP_WAIT_ANY, (uintptr_t)&event, 1, 1) == 0);
    assert(tasks[0].state == TASK_RUNNABLE);
    assert(call(1, SYS_CAP_WAIT_ANY, (uintptr_t)&other, 1, 0) == 0);

    assert(call(1, SYS_CAP_WAIT_ANY, (uintptr_t)&event, 1, 0) == 0);
    mailbox_item = 55;
    exo_notification_mailbox_ready(1, mailbox_item);
    assert(tasks[0].state == TASK_EVENT_WAIT);
    assert(call(2, SYS_CAP_NOTIFY, writer, 0, 0) == 0);
    assert(tasks[0].state == TASK_RUNNABLE);
    assert(call(1, SYS_CAP_WAIT_ANY, (uintptr_t)&event, 1, 0) == 0);
    mailbox_item = 0;
    assert(call(1, SYS_CAP_WAIT_ANY, (uintptr_t)&event, 1, 1) == 0);
    assert(tasks[0].state == TASK_EVENT_WAIT);
    mailbox_item = 55;
    exo_notification_mailbox_ready(1, mailbox_item);
    assert(tasks[0].state == TASK_RUNNABLE);
    assert(call(1, SYS_CAP_WAIT_ANY, (uintptr_t)&event, 1, 1) == 0);
    assert(tasks[0].state == TASK_RUNNABLE);
    assert((int64_t)call(2, SYS_CAP_WAIT_ANY, (uintptr_t)&writer, 1, 0) == -1);
    assert((int64_t)call(1, SYS_CAP_WAIT_ANY, 0, 1, 0) == -1);
    assert((int64_t)call(1, SYS_CAP_WAIT_ANY, 0, 0, 0) == -1);
    assert((int64_t)call(1, SYS_CAP_WAIT_ANY, (uintptr_t)&event, 9, 0) == -1);
    assert((int64_t)call(2, SYS_CAP_NOTIFY, event, 0, 0) == -1);

    mailbox_item = 55;
    assert(call(1, SYS_CAP_WAIT_FOR, 55, 2, 0) == 0);
    assert(tasks[0].state == TASK_RUNNABLE);
    struct trapframe saved = {0};
    tasks[0].saved_frame = (uintptr_t)&saved;
    assert(call(1, SYS_CAP_WAIT_FOR, 56, 2, 0) == 0);
    assert(tasks[0].state == TASK_EVENT_WAIT);
    exo_notification_mailbox_ready(1, 55);
    assert(tasks[0].state == TASK_EVENT_WAIT);
    exo_notification_task_exit(2);
    assert(tasks[0].state == TASK_RUNNABLE && (int64_t)test_syscall_result(&saved) == -1);
    assert(tasks[0].event_pending != 0);

    mailbox_item = 0;
    cap_id_t bell = call(1, SYS_CAP_MINT, CAP_DOORBELL, 0, CAP_RIGHT_ALL);
    cap_id_t bell_writer = exo_cap_mint(2, CAP_DOORBELL, caps[bell - 1].resource, CAP_RIGHT_WRITE);
    assert(call(2, SYS_DOORBELL_SEND, bell_writer, 0, 0) == 0);
    assert(call(2, SYS_DOORBELL_SEND, bell_writer, 0, 0) == 0);
    assert(call(1, SYS_MAILBOX_WAIT, 0, 0, 0) == 0);
    assert(tasks[0].state == TASK_RUNNABLE);
    assert(call(1, SYS_MAILBOX_TAKE_DOORBELLS, 0, 0, 0) == 1);
    assert(call(1, SYS_MAILBOX_TAKE_DOORBELLS, 0, 0, 0) == 0);
    assert(call(1, SYS_MAILBOX_WAIT, 0, 0, 0) == 0);
    assert(tasks[0].state == TASK_EVENT_WAIT);
    exo_notification_task_exit(2);
    assert(tasks[0].state == TASK_RUNNABLE);
    assert(call(1, SYS_MAILBOX_TAKE_DOORBELLS, 0, 0, 0) == ((1ULL << 32) | 1));
    mailbox_item = 55;
    assert(call(1, SYS_MAILBOX_WAIT, 0, 0, 0) == 0);
    assert(tasks[0].state == TASK_EVENT_WAIT);
    exo_mailbox_space_available(0);
    assert(tasks[0].state == TASK_EVENT_WAIT);
    tasks[0].mailbox_space_watch = 1U << 1;
    exo_mailbox_space_available(1);
    assert(tasks[0].state == TASK_RUNNABLE);
    assert(call(1, SYS_MAILBOX_WAIT, 0, 0, 0) == 0);
    call(1, SYS_MAILBOX_TAKE_DOORBELLS, 0, 0, 0);
    puts("Notification tests passed");
    return 0;
}
