#include <assert.h>
#include <stdio.h>
#include "syscall_internal.h"
#include "test_frame_arch.h"
#include "sched/sched.h"

static uint64_t task_uid[4] = {0, 1000, 1001, 1002};
static bool task_alive[4] = {false, true, true, true};
static struct task task_stub;

void exo_notification_mailbox_ready(exo_task_t target, cap_id_t item) {
    (void)target;
    (void)item;
}

void exo_mailbox_space_available(int slot) {
    (void)slot;
}

struct task *sched_get_task(exo_task_t id) {
    return sched_get_task_slot(id) >= 0 ? &task_stub : NULL;
}

int exo_sync_ipc_cancel_reply(exo_task_t caller, cap_id_t reply) {
    (void)caller;
    (void)reply;
    return -1;
}

int sched_get_task_slot(exo_task_t id) {
    return id >= 1 && id <= 3 && task_alive[id] ? (int)id - 1 : -1;
}

bool sched_get_identity(exo_task_t id, uint64_t *uid, uint64_t *gid) {
    if (sched_get_task_slot(id) < 0) return false;
    *uid = task_uid[id];
    *gid = id + 10;
    return true;
}

cap_id_t exo_cap_mint(exo_task_t owner, enum cap_type type, uint64_t resource, uint16_t rights) {
    (void)owner; (void)type; (void)resource; (void)rights;
    return 1;
}

/* Capability 99 is a reply capability for task 1, whoever asks. Capabilities 61 to 63 are
 * frames, each owned by the task of its last digit and by nobody else. */
const struct exo_cap *exo_cap_lookup(exo_task_t caller, cap_id_t id, uint16_t rights) {
    static const struct exo_cap reply = {
        .type = CAP_REPLY, .resource = 1, .rights = CAP_RIGHT_WRITE
    };
    static const struct exo_cap frame = {.type = CAP_FRAME, .rights = CAP_RIGHT_READ};
    (void)rights;
    if (id == 99) return &reply;
    return id >= 61 && id <= 63 && caller == id - 60 ? &frame : NULL;
}

bool exo_cap_bind_page(exo_task_t caller, cap_id_t id, uint64_t space,
                       uint64_t vaddr, uint16_t rights) {
    (void)caller; (void)id; (void)space; (void)vaddr; (void)rights;
    return true;
}

bool exo_cap_unbind_page(exo_task_t caller, cap_id_t id) {
    (void)caller; (void)id;
    return true;
}

bool exo_cap_revoke(exo_task_t caller, cap_id_t id) {
    (void)caller; (void)id;
    return true;
}

bool exo_cap_grant(exo_task_t caller, cap_id_t id, exo_task_t owner, uint16_t rights) {
    (void)caller; (void)id; (void)owner; (void)rights;
    return true;
}

cap_id_t exo_cap_dup(exo_task_t caller, cap_id_t id, exo_task_t owner, uint16_t rights) {
    (void)caller; (void)id; (void)owner; (void)rights;
    return 1;
}

static struct trapframe last; /* the frame of the latest call, for its extra results */

static uint64_t call(exo_task_t caller, uint64_t op, uint64_t arg0,
                     uint64_t arg1, uint64_t arg2) {
    last = test_syscall_frame(op, arg0, arg1, arg2, 0);
    assert(exo_dispatch_cap_syscall(caller, 0, op, &last));
    return test_syscall_result(&last);
}

static uint64_t extra(unsigned index) {
    return test_syscall_result_extra(&last, index);
}

int main(void) {
    for (int i = 0; i < MAX_TASKS; i++) exo_syscall_clear_mailbox(i);

    for (cap_id_t id = 50; id < 54; id++)
        assert(call(2, SYS_CAP_SEND, 1, id, CAP_RIGHT_READ) == 0);
    /* A mailbox holds four. */
    assert((int64_t)call(2, SYS_CAP_SEND, 1, 54, CAP_RIGHT_READ) == -1);
    assert((int64_t)call(2, SYS_CAP_REPLY, 99, 22, CAP_RIGHT_READ) == -11);
    assert(task_stub.mailbox_space_watch & 1U);
    exo_syscall_clear_mailbox(0);

    assert(call(2, SYS_CAP_SEND, 1, 21, CAP_RIGHT_READ) == 0);
    assert(call(3, SYS_CAP_SEND, 1, 31, CAP_RIGHT_READ) == 0);
    assert(call(1, SYS_CAP_RECV_FROM, 31, 0, 123) == 31 && extra(1) == 3);
    assert(call(1, SYS_CAP_RECV_FROM, EXO_INVALID_CAP, 0, 123) == 21 && extra(1) == 2);
    assert(call(1, SYS_CAP_RECV_FROM, EXO_INVALID_CAP, 0, 123) == EXO_INVALID_CAP &&
           extra(1) == 0);

    assert(call(2, SYS_CAP_REPLY, 99, 22, CAP_RIGHT_READ) == 0);
    assert(call(2, SYS_CAP_REPLY_VALIDATE, 99, 1, 0) == 0);
    assert((int64_t)call(2, SYS_CAP_REPLY_VALIDATE, 99, 2, 0) == -1);
    assert(call(1, SYS_CAP_RECV_FROM, EXO_INVALID_CAP, 0, 123) == 22 && extra(1) == 2);
    assert(call(3, SYS_CAP_REPLY, 99, 23, CAP_RIGHT_READ) == 0);
    assert(call(1, SYS_CAP_RECV_IDENTITY, EXO_INVALID_CAP, 0, 123) == 23 && extra(1) == 3 &&
           extra(2) == 1002 && extra(3) == 13);
    assert(call(0, SYS_CAP_SEND, 1, 40, 0) == 0);
    assert(call(1, SYS_CAP_RECV_FROM, EXO_INVALID_CAP, 0, 123) == 40 && extra(1) == 0);

    /* Without rights a capability is only named, and a task names only its own. One the
     * receiver owns is not a message from anyone else: a server revokes what arrives
     * and it cannot use, and a stranger could have it revoke its own code. */
    assert(call(2, SYS_CAP_SEND, 1, 62, 0) == 0);
    assert(call(1, SYS_CAP_RECV_FROM, EXO_INVALID_CAP, 0, 123) == 62 && extra(1) == 2);
    assert((int64_t)call(2, SYS_CAP_SEND, 1, 61, 0) == -1);
    assert((int64_t)call(2, SYS_CAP_SEND, 1, 63, 0) == -1);
    assert((int64_t)call(2, SYS_CAP_SEND, 1, 77, 0) == -1);
    assert(call(1, SYS_CAP_RECV_FROM, EXO_INVALID_CAP, 0, 123) == EXO_INVALID_CAP);

    assert(call(3, SYS_CAP_SEND, 1, 41, CAP_RIGHT_READ) == 0);
    /* A plain receive has no extra result: argument 2 is left as it was. */
    assert(call(1, SYS_CAP_RECV, EXO_INVALID_CAP, 0, 123) == 41 &&
           arch_syscall_arg(&last, 2) == 123);
    assert(call(2, SYS_CAP_SEND, 1, 42, CAP_RIGHT_READ) == 0);
    exo_syscall_clear_mailbox(0);
    assert(call(1, SYS_CAP_RECV_FROM, EXO_INVALID_CAP, 0, 123) == EXO_INVALID_CAP &&
           extra(1) == 0);

    assert(call(2, SYS_CAP_SEND, 1, 43, CAP_RIGHT_READ) == 0);
    task_uid[2] = 9000;
    task_alive[2] = false;
    assert(call(1, SYS_CAP_RECV_IDENTITY, EXO_INVALID_CAP, 0, 123) == 43 && extra(1) == 2 &&
           extra(2) == 1001 && extra(3) == 12);
    assert(call(1, SYS_CAP_RECV_IDENTITY, EXO_INVALID_CAP, 0, 123) == EXO_INVALID_CAP &&
           extra(2) == UINT64_MAX && extra(3) == UINT64_MAX);
    /* A task that is gone sends nothing. */
    assert((int64_t)call(2, SYS_CAP_SEND, 1, 44, CAP_RIGHT_READ) == -1);
    assert(call(1, SYS_CAP_RECV, EXO_INVALID_CAP, 0, 0) == EXO_INVALID_CAP);
    puts("IPC sender tests passed");
    return 0;
}
