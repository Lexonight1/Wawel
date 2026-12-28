#include "trace/trace.h"
#include "syscall_internal.h"
#include "sync_ipc.h"
#include "sched/sched.h"

static bool copy_in(uint64_t space, uint64_t address, struct exo_ipc_message *msg,
                    bool writable) {
    if (!exo_validate_user_buffer(space, address, sizeof(*msg), writable)) return false;
    exo_copy_from_user(msg, address, sizeof(*msg));
    return true;
}

static void finish_error(struct task *task, int error) {
    exo_trace(EXO_TRACE_SYNC_ERROR, task->id, (uint64_t)(int64_t)error, 0);
    struct trapframe *tf = (struct trapframe *)(uintptr_t)task->saved_frame;
    arch_syscall_return(tf, (uint64_t)(int64_t)error);
    task->ipc_wait_target = 0;
    task->ipc_reply = EXO_INVALID_CAP;
    task->ipc_copyout = false;
    if (task->state != TASK_RUNNABLE) sched_wake_task(task);
}

static void remove_sender(struct task *target, struct task *sender) {
    struct task **link = &target->ipc_send_head;
    while (*link && *link != sender) link = &(*link)->ipc_send_next;
    if (*link) *link = sender->ipc_send_next;
    sender->ipc_send_next = 0;
}

static bool would_deadlock(struct task *caller, struct task *target) {
    for (int i = 0; target && i < MAX_TASKS; i++) {
        if (target == caller) return true;
        if (target->state != TASK_SENDING && target->state != TASK_REPLY_WAIT &&
            (target->state != TASK_RECEIVING || target->ipc_wait_target == EXO_IPC_ANY)) {
            return false;
        }
        target = sched_get_task(target->ipc_wait_target);
    }
    return target != 0;
}

static int deliver(struct task *sender, struct task *receiver) {
    cap_id_t reply = exo_cap_mint(receiver->id, CAP_SYNC_REPLY, sender->id, CAP_RIGHT_WRITE);
    if (reply == EXO_INVALID_CAP) return EXO_IPC_ENOMEM;
    receiver->ipc_message = sender->ipc_message;
    receiver->ipc_message.reply = reply;
    receiver->ipc_copyout = true;
    sender->ipc_reply = reply;
    sender->state = TASK_REPLY_WAIT;
    if (receiver->state == TASK_RECEIVING) {
        receiver->ipc_wait_target = 0;
        sched_wake_task(receiver);
    }
    exo_trace(EXO_TRACE_SYNC_SEND, sender->id, receiver->id, 0);
    return 0;
}

static int sendrec(struct task *caller, uint64_t space, cap_id_t endpoint, uint64_t buffer) {
    const struct exo_cap *cap = exo_cap_lookup(caller->id, endpoint, CAP_RIGHT_WRITE);
    if (!cap || cap->type != CAP_ENDPOINT) return EXO_IPC_EPERM;
    struct task *target = sched_get_task((exo_task_t)cap->resource);
    if (!target || target->state == TASK_LOADING) return EXO_IPC_ESRCH;
    struct exo_ipc_message msg;
    if (!copy_in(space, buffer, &msg, true)) return EXO_IPC_EFAULT;
    msg.sender = caller->id;
    msg.uid = caller->uid;
    msg.gid = caller->gid;
    msg.reply = EXO_INVALID_CAP;

    bool waiting = target->state == TASK_RECEIVING &&
                   (target->ipc_wait_target == EXO_IPC_ANY ||
                    target->ipc_wait_target == caller->id);
    if ((!waiting && would_deadlock(caller, target)) || target == caller) {
        return EXO_IPC_EDEADLK;
    }
    caller->ipc_message = msg;
    caller->ipc_user_buffer = buffer;
    caller->ipc_wait_target = target->id;
    if (waiting) {
        int rc = deliver(caller, target);
        if (rc != 0) caller->ipc_wait_target = 0;
        return rc;
    }
    struct task **link = &target->ipc_send_head;
    while (*link) link = &(*link)->ipc_send_next;
    *link = caller;
    caller->ipc_send_next = 0;
    caller->state = TASK_SENDING;
    return 0;
}

static int receive(struct task *caller, uint64_t space, exo_task_t from, uint64_t buffer) {
    if (!exo_validate_user_buffer(space, buffer, sizeof(struct exo_ipc_message), true)) {
        return EXO_IPC_EFAULT;
    }
    struct task *source = 0;
    if (from != EXO_IPC_ANY) {
        source = sched_get_task(from);
        if (!source || source->state == TASK_LOADING) return EXO_IPC_ESRCH;
    }
    struct task *sender = caller->ipc_send_head;
    while (sender && from != EXO_IPC_ANY && sender->id != from) sender = sender->ipc_send_next;
    caller->ipc_user_buffer = buffer;
    if (sender) {
        int rc = deliver(sender, caller);
        if (rc == 0) remove_sender(caller, sender);
        return rc;
    }
    if (source && would_deadlock(caller, source)) return EXO_IPC_EDEADLK;
    caller->ipc_wait_target = from;
    caller->state = TASK_RECEIVING;
    return 0;
}

static int reply(struct task *caller, uint64_t space, cap_id_t reply_id, uint64_t buffer) {
    const struct exo_cap *cap = exo_cap_lookup(caller->id, reply_id, CAP_RIGHT_WRITE);
    if (!cap || cap->type != CAP_SYNC_REPLY) return EXO_IPC_EPERM;
    struct task *target = sched_get_task((exo_task_t)cap->resource);
    if (!target || target->state != TASK_REPLY_WAIT ||
        target->ipc_wait_target != caller->id || target->ipc_reply != reply_id) {
        return EXO_IPC_EINVAL;
    }
    struct exo_ipc_message msg;
    if (!copy_in(space, buffer, &msg, false)) return EXO_IPC_EFAULT;
    msg.sender = caller->id;
    msg.uid = caller->uid;
    msg.gid = caller->gid;
    msg.reply = EXO_INVALID_CAP;
    if (!exo_cap_revoke(caller->id, reply_id)) return EXO_IPC_EIO;
    target->ipc_message = msg;
    target->ipc_copyout = true;
    target->ipc_wait_target = 0;
    target->ipc_reply = EXO_INVALID_CAP;
    sched_wake_task(target);
    exo_trace(EXO_TRACE_SYNC_REPLY, caller->id, target->id, 0);
    return 0;
}

int exo_sync_ipc_cancel_reply(exo_task_t caller, cap_id_t reply_id) {
    const struct exo_cap *cap = exo_cap_lookup(caller, reply_id, CAP_RIGHT_WRITE);
    if (!cap || cap->type != CAP_SYNC_REPLY) return EXO_IPC_EPERM;
    struct task *target = sched_get_task((exo_task_t)cap->resource);
    if (!exo_cap_revoke(caller, reply_id)) return EXO_IPC_EIO;
    if (target && target->state == TASK_REPLY_WAIT &&
        target->ipc_wait_target == caller && target->ipc_reply == reply_id) {
        finish_error(target, EXO_IPC_EPIPE);
    }
    return 0;
}

bool exo_sync_ipc_dispatch(exo_task_t caller_id, uint64_t space, uint64_t number,
                           struct trapframe *tf) {
    if (number != SYS_IPC_SENDREC && number != SYS_IPC_RECEIVE && number != SYS_IPC_REPLY) return false;
    struct task *caller = sched_get_task(caller_id);
    int rc = EXO_IPC_ESRCH;
    if (caller) {
        if (number == SYS_IPC_SENDREC) {
            rc = sendrec(caller, space, (cap_id_t)arch_syscall_arg(tf, 0), arch_syscall_arg(tf, 1));
        } else if (number == SYS_IPC_RECEIVE) {
            rc = receive(caller, space, (exo_task_t)arch_syscall_arg(tf, 0),
                         arch_syscall_arg(tf, 1));
        } else {
            rc = reply(caller, space, (cap_id_t)arch_syscall_arg(tf, 0), arch_syscall_arg(tf, 1));
        }
    }
    arch_syscall_return(tf, (uint64_t)(int64_t)rc);
    return true;
}

void exo_sync_ipc_complete(struct task *task, struct trapframe *tf) {
    if (!task->ipc_copyout) return;
    task->ipc_copyout = false;
    if (!exo_validate_user_buffer(task->space, task->ipc_user_buffer,
                                  sizeof(task->ipc_message), true)) {
        if (task->ipc_message.reply != EXO_INVALID_CAP) {
            struct task *sender = sched_get_task(task->ipc_message.sender);
            if (sender && sender->state == TASK_REPLY_WAIT &&
                sender->ipc_reply == task->ipc_message.reply) {
                exo_cap_revoke(0, sender->ipc_reply);
                finish_error(sender, EXO_IPC_EFAULT);
            }
        }
        arch_syscall_return(tf, (uint64_t)(int64_t)EXO_IPC_EFAULT);
        return;
    }
    exo_copy_to_user(task->ipc_user_buffer, &task->ipc_message, sizeof(task->ipc_message));
    arch_syscall_return(tf, 0);
}

void exo_sync_ipc_exit(struct task *task) {
    if (task->state == TASK_SENDING) {
        struct task *target = sched_get_task(task->ipc_wait_target);
        if (target) remove_sender(target, task);
    }
    if (task->ipc_reply != EXO_INVALID_CAP) exo_cap_revoke(0, task->ipc_reply);

    for (int i = 0; i < MAX_TASKS; i++) {
        struct task *other = sched_task_at_slot(i);
        if (!other || other == task) continue;
        if ((other->state == TASK_SENDING || other->state == TASK_REPLY_WAIT ||
             other->state == TASK_RECEIVING) && other->ipc_wait_target == task->id) {
            if (other->ipc_reply != EXO_INVALID_CAP) exo_cap_revoke(0, other->ipc_reply);
            other->ipc_send_next = 0;
            finish_error(other, EXO_IPC_EPIPE);
        } else if (other->ipc_copyout && other->ipc_message.reply != EXO_INVALID_CAP &&
                   other->ipc_message.sender == task->id) {
            exo_cap_revoke(0, other->ipc_message.reply);
            finish_error(other, EXO_IPC_EPIPE);
        }
    }
    task->ipc_send_head = 0;
}
