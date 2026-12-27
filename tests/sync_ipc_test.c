#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "syscall_internal.h"
#include "sync_ipc.h"
#include "test_frame_arch.h"
#include "sched/sched.h"

static struct task tasks[MAX_TASKS];
static struct trapframe frames[MAX_TASKS];
static struct exo_cap caps[64];
static cap_id_t next_cap = 1;
static uint64_t invalid_address;

struct task *sched_task_at_slot(int slot) {
    if (slot < 0 || slot >= MAX_TASKS || tasks[slot].state == TASK_UNUSED ||
        tasks[slot].state == TASK_ZOMBIE) return NULL;
    return &tasks[slot];
}

struct task *sched_get_task(exo_task_t id) {
    for (int i = 0; i < MAX_TASKS; i++) {
        struct task *task = sched_task_at_slot(i);
        if (task && task->id == id) return task;
    }
    return NULL;
}

void sched_wake_task(struct task *task) {
    task->state = TASK_RUNNABLE;
}

bool exo_validate_user_buffer(uint64_t space, uint64_t address, size_t length, bool write) {
    (void)space;
    (void)length;
    (void)write;
    return address != 0 && address != invalid_address;
}

cap_id_t exo_cap_mint(exo_task_t owner, enum cap_type type, uint64_t resource, uint16_t rights) {
    assert(next_cap < sizeof(caps) / sizeof(caps[0]));
    cap_id_t id = next_cap++;
    caps[id] = (struct exo_cap){.id = id, .owner = owner, .type = type,
                                .resource = resource, .rights = rights};
    return id;
}

const struct exo_cap *exo_cap_lookup(exo_task_t owner, cap_id_t id, uint16_t rights) {
    if (id == 0 || id >= next_cap || caps[id].owner != owner || caps[id].type == CAP_NONE ||
        (caps[id].rights & rights) != rights) return NULL;
    return &caps[id];
}

bool exo_cap_revoke(exo_task_t caller, cap_id_t id) {
    if (id == 0 || id >= next_cap || caps[id].type == CAP_NONE ||
        (caller != 0 && caller != caps[id].owner)) return false;
    caps[id].type = CAP_NONE;
    return true;
}

static struct task *new_task(exo_task_t id) {
    struct task *task = &tasks[id - 1];
    *task = (struct task){.id = id, .state = TASK_RUNNABLE, .uid = 1000 + id,
                          .gid = 2000 + id,
                          .saved_frame = (uint64_t)(uintptr_t)&frames[id - 1]};
    frames[id - 1] = (struct trapframe){0};
    return task;
}

static int64_t call(struct task *task, uint64_t op, uint64_t arg, void *buffer) {
    struct trapframe *tf = &frames[task->id - 1];
    *tf = test_syscall_frame(op, arg, (uintptr_t)buffer, 0, 0);
    assert(exo_sync_ipc_dispatch(task->id, 1, op, tf));
    return (int64_t)test_syscall_result(tf);
}

static void complete(struct task *task) {
    exo_sync_ipc_complete(task, &frames[task->id - 1]);
}

static int64_t result(struct task *task) {
    return (int64_t)test_syscall_result(&frames[task->id - 1]);
}

static cap_id_t endpoint(struct task *owner, struct task *target) {
    return exo_cap_mint(owner->id, CAP_ENDPOINT, target->id, CAP_RIGHT_WRITE);
}

static void reset(void) {
    memset(tasks, 0, sizeof(tasks));
    memset(frames, 0, sizeof(frames));
    memset(caps, 0, sizeof(caps));
    next_cap = 1;
    invalid_address = 0;
}

static void queue_and_reply_test(void) {
    reset();
    struct task *a = new_task(1), *server = new_task(2), *b = new_task(3);
    struct task *rogue = new_task(4);
    cap_id_t a_ep = endpoint(a, server), b_ep = endpoint(b, server);
    struct exo_ipc_message am = {.sender = 99, .uid = 0, .data = {11}};
    struct exo_ipc_message bm = {.data = {22}}, incoming = {0}, out = {.data = {42}};
    assert(call(a, SYS_IPC_SENDREC, a_ep, &am) == 0 && a->state == TASK_SENDING);
    assert(call(b, SYS_IPC_SENDREC, b_ep, &bm) == 0 && b->state == TASK_SENDING);
    am.data[0] = 77;
    assert(call(server, SYS_IPC_RECEIVE, b->id, &incoming) == 0);
    complete(server);
    assert(incoming.sender == b->id && incoming.data[0] == 22 && incoming.uid == b->uid);
    assert(call(rogue, SYS_IPC_REPLY, incoming.reply, &out) == EXO_IPC_EPERM);
    cap_id_t reply = incoming.reply;
    assert(call(server, SYS_IPC_REPLY, reply, &out) == 0);
    assert(call(server, SYS_IPC_REPLY, reply, &out) == EXO_IPC_EPERM);
    complete(b);
    assert(bm.sender == server->id && bm.uid == server->uid && bm.data[0] == 42);
    assert(call(server, SYS_IPC_RECEIVE, EXO_IPC_ANY, &incoming) == 0);
    complete(server);
    assert(incoming.sender == a->id && incoming.uid == a->uid && incoming.data[0] == 11);
    assert(call(server, SYS_IPC_REPLY, incoming.reply, &out) == 0);
    complete(a);
    assert(am.data[0] == 42 && am.sender == server->id && a->state == TASK_RUNNABLE);

    assert(call(a, SYS_IPC_SENDREC, a_ep, &am) == 0);
    assert(call(b, SYS_IPC_SENDREC, b_ep, &bm) == 0);
    assert(call(server, SYS_IPC_RECEIVE, EXO_IPC_ANY, &incoming) == 0);
    complete(server);
    assert(incoming.sender == a->id);
    assert(exo_sync_ipc_cancel_reply(server->id, incoming.reply) == 0);
    assert(a->state == TASK_RUNNABLE && result(a) == EXO_IPC_EPIPE);
    assert(call(server, SYS_IPC_RECEIVE, EXO_IPC_ANY, &incoming) == 0);
    complete(server);
    assert(incoming.sender == b->id);
    exo_sync_ipc_exit(server);
    server->state = TASK_ZOMBIE;
    assert(b->state == TASK_RUNNABLE && result(b) == EXO_IPC_EPIPE);
}

static void copyout_and_exit_test(void) {
    reset();
    struct task *a = new_task(1), *server = new_task(2);
    cap_id_t ep = endpoint(a, server);
    struct exo_ipc_message msg = {0}, incoming = {0};
    assert(call(server, SYS_IPC_RECEIVE, EXO_IPC_ANY, &incoming) == 0);
    assert(server->state == TASK_RECEIVING);
    assert(call(a, SYS_IPC_SENDREC, ep, &msg) == 0);
    assert(a->state == TASK_REPLY_WAIT && server->state == TASK_RUNNABLE);
    invalid_address = (uintptr_t)&incoming;
    complete(server);
    assert(result(server) == EXO_IPC_EFAULT && result(a) == EXO_IPC_EFAULT);
    assert(a->state == TASK_RUNNABLE);
    invalid_address = 0;

    assert(call(server, SYS_IPC_RECEIVE, EXO_IPC_ANY, &incoming) == 0);
    assert(call(a, SYS_IPC_SENDREC, ep, &msg) == 0);
    exo_sync_ipc_exit(a);
    a->state = TASK_ZOMBIE;
    assert(server->state == TASK_RUNNABLE && result(server) == EXO_IPC_EPIPE);

    a = new_task(1);
    ep = endpoint(a, server);
    assert(call(a, SYS_IPC_SENDREC, ep, &msg) == 0);
    assert(a->state == TASK_SENDING);
    exo_sync_ipc_exit(server);
    server->state = TASK_ZOMBIE;
    assert(result(a) == EXO_IPC_EPIPE && a->state == TASK_RUNNABLE);
    assert(call(a, SYS_IPC_SENDREC, ep, &msg) == EXO_IPC_ESRCH);
}

static void chain_test(void) {
    reset();
    struct task *a = new_task(1), *b = new_task(2), *c = new_task(3);
    cap_id_t ab = endpoint(a, b), bc = endpoint(b, c), ca = endpoint(c, a);
    struct exo_ipc_message am = {0}, bm = {0}, cm = {0};
    assert(call(a, SYS_IPC_SENDREC, ab, &am) == 0);
    assert(call(b, SYS_IPC_SENDREC, bc, &bm) == 0);
    assert(call(c, SYS_IPC_SENDREC, ca, &cm) == EXO_IPC_EDEADLK);
    exo_sync_ipc_exit(b);
    b->state = TASK_ZOMBIE;
    assert(result(a) == EXO_IPC_EPIPE && a->state == TASK_RUNNABLE);
    assert(c->ipc_send_head == NULL);
    assert(call(c, SYS_IPC_RECEIVE, a->id, &cm) == 0);
    exo_sync_ipc_exit(a);
    a->state = TASK_ZOMBIE;
    assert(result(c) == EXO_IPC_EPIPE && c->state == TASK_RUNNABLE);
}

int main(void) {
    queue_and_reply_test();
    copyout_and_exit_test();
    chain_test();
    puts("Synchronous IPC tests passed");
    return 0;
}
