#include "trace/trace.h"
#include "syscall_internal.h"
#include "sync_ipc.h"
#include "sched/sched.h"

#define MAILBOX_SLOTS 4

struct mailbox_entry {
    cap_id_t cap;
    exo_task_t sender;
    uint64_t uid;
    uint64_t gid;
    bool reply;   /* it came by a reply capability of the receiver's: the receiver asked for it */
};

static struct mailbox_entry task_mailbox[MAX_TASKS][MAILBOX_SLOTS];

void exo_syscall_clear_mailbox(int slot) {
    if (slot < 0 || slot >= MAX_TASKS) return;
    exo_mailbox_space_available(slot);
    for (int s = 0; s < MAILBOX_SLOTS; s++) {
        task_mailbox[slot][s] = (struct mailbox_entry){0};
    }
}

bool exo_mailbox_contains(exo_task_t target, cap_id_t expected) {
    int slot = sched_get_task_slot(target);
    if (slot < 0) return false;
    for (int i = 0; i < MAILBOX_SLOTS; i++) {
        cap_id_t cap = task_mailbox[slot][i].cap;
        if (cap != EXO_INVALID_CAP && (expected == EXO_INVALID_CAP || cap == expected))
            return true;
    }
    return false;
}

bool exo_mailbox_send(exo_task_t caller, exo_task_t dest, cap_id_t id, uint16_t new_rights) {
    uint64_t uid = 0, gid = 0;
    if (caller != 0 && !sched_get_identity(caller, &uid, &gid)) return false;

    int dest_slot = sched_get_task_slot(dest);
    if (dest_slot < 0) return false;

    /* A mailbox is four slots for everyone who sends, so a sender is held to one of them
     * at a time, and what nobody asked for leaves one free: a reply the task waits for is
     * then never shut out by strangers, and no one task fills a server's mailbox. The
     * task's spawner is not held to this, nor the kernel at boot: a spawner hands a task
     * all it starts with, and could as well not have spawned it. */
    int free_slot = -1;
    unsigned unasked = 0;
    bool has_one = false;
    for (int s = 0; s < MAILBOX_SLOTS; s++) {
        const struct mailbox_entry *entry = &task_mailbox[dest_slot][s];
        if (entry->cap == EXO_INVALID_CAP) {
            if (free_slot < 0) free_slot = s;
        } else if (!entry->reply) {
            unasked++;
            if (entry->sender == caller) has_one = true;
        }
    }
    if (free_slot < 0) return false;
    if (caller != 0 && sched_task_at_slot(dest_slot)->parent != caller &&
        (has_one || unasked >= MAILBOX_SLOTS - 1)) return false;

    /* A task sends only what it owns: handed over with rights, or named without any. An
     * ID the receiver owns is not a message from anyone else. A server revokes what
     * arrives and it cannot use, and it would revoke its own. */
    if (new_rights != 0) {
        if (caller != 0 && !exo_cap_grant(caller, id, dest, new_rights)) return false;
    } else if (caller != 0 && !exo_cap_lookup(caller, id, 0)) {
        return false;
    }

    task_mailbox[dest_slot][free_slot] = (struct mailbox_entry){id, caller, uid, gid, false};
    exo_notification_mailbox_ready(dest, id);
    exo_trace(EXO_TRACE_MAILBOX_SEND, caller, dest, id);
    return true;
}

bool exo_dispatch_cap_syscall(exo_task_t caller, uint64_t caller_space, uint64_t number,
                              struct trapframe *tf) {
    switch (number) {
    case SYS_CAP_MINT: {
        enum cap_type type = (enum cap_type)arch_syscall_arg(tf, 0);
        uint64_t resource  = arch_syscall_arg(tf, 1);
        uint16_t rights    = (uint16_t)arch_syscall_arg(tf, 2);

        if ((rights & ~CAP_RIGHT_ALL) != 0 || rights == 0) {
            arch_syscall_return(tf, EXO_INVALID_CAP);
            return true;
        }
        if (caller != 0) {
            if ((type == CAP_REPLY || type == CAP_ENDPOINT) && resource == 0) {
                resource = (uint64_t)caller;
            } else if (type != CAP_FRAME || resource != 0) {
                arch_syscall_return(tf, EXO_INVALID_CAP);
                return true;
            }
        }
        arch_syscall_return(tf, (uint64_t)exo_cap_mint(caller, type, resource, rights));
        return true;
    }

    case SYS_CAP_BIND: {
        cap_id_t id         = (cap_id_t)arch_syscall_arg(tf, 0);
        uint64_t vaddr      = arch_syscall_arg(tf, 1);
        uint16_t map_rights = (uint16_t)arch_syscall_arg(tf, 2);

        if (vaddr < USER_CODE_BASE || vaddr >= ARCH_USER_VADDR_MAX || (vaddr & 0xFFFULL) != 0) {
            arch_syscall_return(tf, (uint64_t)-1);
            return true;
        }
        arch_syscall_return(tf, exo_cap_bind_page(caller, id, caller_space, vaddr, map_rights)
                                ? 0 : (uint64_t)-1);
        return true;
    }

    case SYS_CAP_UNBIND: {
        arch_syscall_return(tf, exo_cap_unbind_page(caller, (cap_id_t)arch_syscall_arg(tf, 0))
                                ? 0 : (uint64_t)-1);
        return true;
    }

    case SYS_CAP_REVOKE: {
        cap_id_t id = (cap_id_t)arch_syscall_arg(tf, 0);
        const struct exo_cap *cap = exo_cap_lookup(caller, id, 0);
        if (cap && cap->type == CAP_SYNC_REPLY) {
            arch_syscall_return(tf, (uint64_t)(int64_t)exo_sync_ipc_cancel_reply(caller, id));
        } else {
            arch_syscall_return(tf, exo_cap_revoke(caller, id) ? 0 : (uint64_t)-1);
        }
        return true;
    }

    /* A capability becomes another task's without a message in two cases only: its
     * spawner gives it, as it gives a task its time; or it is a reply capability, which
     * stays on the count of the task it answers to and so fills nobody's room. Anything
     * else goes by a message, which the receiver takes out, or by a reply it asked for:
     * no task's room is filled for it from outside. */
    case SYS_CAP_GRANT: {
        cap_id_t id = (cap_id_t)arch_syscall_arg(tf, 0);
        exo_task_t new_owner = (exo_task_t)arch_syscall_arg(tf, 1);
        const struct exo_cap *cap = exo_cap_lookup(caller, id, 0);
        if (!cap || sched_get_task_slot(new_owner) < 0 ||
            (new_owner != caller && cap->type != CAP_REPLY && !sched_is_child(caller, new_owner))) {
            arch_syscall_return(tf, (uint64_t)-1);
            return true;
        }
        arch_syscall_return(tf, exo_cap_grant(caller, id, new_owner, (uint16_t)arch_syscall_arg(tf, 2))
                                ? 0 : (uint64_t)-1);
        return true;
    }

    /* A copy is the caller's own: one for another task is made here and then sent. */
    case SYS_CAP_DUP: {
        exo_task_t new_owner = (exo_task_t)arch_syscall_arg(tf, 1);
        if (new_owner != caller) {
            arch_syscall_return(tf, EXO_INVALID_CAP);
            return true;
        }
        arch_syscall_return(tf, (uint64_t)exo_cap_dup(caller, (cap_id_t)arch_syscall_arg(tf, 0),
                                                      new_owner, (uint16_t)arch_syscall_arg(tf, 2)));
        return true;
    }

    case SYS_CAP_SEND:
        arch_syscall_return(tf, exo_mailbox_send(caller, (exo_task_t)arch_syscall_arg(tf, 0),
                                                 (cap_id_t)arch_syscall_arg(tf, 1),
                                                 (uint16_t)arch_syscall_arg(tf, 2))
                                ? 0 : (uint64_t)-1);
        return true;

    case SYS_CAP_RECV:
    case SYS_CAP_RECV_FROM:
    case SYS_CAP_RECV_IDENTITY: {
        bool return_identity = number == SYS_CAP_RECV_IDENTITY;
        bool return_sender = number != SYS_CAP_RECV;
        cap_id_t want = (cap_id_t)arch_syscall_arg(tf, 0);
        if (return_sender) arch_syscall_return_extra(tf, 1, 0);
        if (return_identity) {
            arch_syscall_return_extra(tf, 2, UINT64_MAX);
            arch_syscall_return_extra(tf, 3, UINT64_MAX);
        }
        int slot = sched_get_task_slot(caller);
        if (slot < 0) {
            arch_syscall_return(tf, EXO_INVALID_CAP);
            return true;
        }
        for (int s = 0; s < MAILBOX_SLOTS; s++) {
            cap_id_t item = task_mailbox[slot][s].cap;
            if (item != EXO_INVALID_CAP && (want == EXO_INVALID_CAP || item == want)) {
                if (return_sender) arch_syscall_return_extra(tf, 1, task_mailbox[slot][s].sender);
                if (return_identity) {
                    arch_syscall_return_extra(tf, 2, task_mailbox[slot][s].uid);
                    arch_syscall_return_extra(tf, 3, task_mailbox[slot][s].gid);
                }
                for (int k = s; k + 1 < MAILBOX_SLOTS; k++) {
                    task_mailbox[slot][k] = task_mailbox[slot][k + 1];
                }
                task_mailbox[slot][MAILBOX_SLOTS - 1] = (struct mailbox_entry){0};
                exo_mailbox_space_available(slot);
                arch_syscall_return(tf, item);
                return true;
            }
        }
        arch_syscall_return(tf, EXO_INVALID_CAP);
        return true;
    }

    case SYS_CAP_REPLY_VALIDATE: {
        const struct exo_cap *cap = exo_cap_lookup(caller, (cap_id_t)arch_syscall_arg(tf, 0),
                                                   CAP_RIGHT_WRITE);
        arch_syscall_return(tf, cap && cap->type == CAP_REPLY &&
                                cap->resource == arch_syscall_arg(tf, 1) ? 0 : (uint64_t)-1);
        return true;
    }

    case SYS_CAP_REPLY: {
        cap_id_t reply_id   = (cap_id_t)arch_syscall_arg(tf, 0);
        cap_id_t payload_id = (cap_id_t)arch_syscall_arg(tf, 1);
        uint16_t new_rights = (uint16_t)arch_syscall_arg(tf, 2);
        uint64_t uid = 0, gid = 0;
        if (caller != 0 && !sched_get_identity(caller, &uid, &gid)) {
            arch_syscall_return(tf, (uint64_t)-1);
            return true;
        }

        const struct exo_cap *rcap = exo_cap_lookup(caller, reply_id, CAP_RIGHT_WRITE);
        if (!rcap || rcap->type != CAP_REPLY) {
            arch_syscall_return(tf, (uint64_t)-1);
            return true;
        }
        exo_task_t dest = (exo_task_t)rcap->resource;
        int dest_slot = sched_get_task_slot(dest);
        if (dest_slot < 0) {
            exo_cap_revoke(caller, reply_id);
            arch_syscall_return(tf, (uint64_t)-1);
            return true;
        }
        int free_slot = -1;
        for (int s = 0; s < MAILBOX_SLOTS; s++) {
            if (task_mailbox[dest_slot][s].cap == EXO_INVALID_CAP) {
                free_slot = s;
                break;
            }
        }
        if (free_slot < 0) {
            struct task *task = sched_get_task(caller);
            if (task) task->mailbox_space_watch |= 1U << dest_slot;
            arch_syscall_return(tf, (uint64_t)-11);
            return true;
        }
        if (!exo_cap_grant(caller, payload_id, dest, new_rights)) {
            arch_syscall_return(tf, (uint64_t)-1);
            return true;
        }
        task_mailbox[dest_slot][free_slot] = (struct mailbox_entry){payload_id, caller, uid, gid, true};
        exo_notification_mailbox_ready(dest, payload_id);
        exo_cap_revoke(caller, reply_id);
        arch_syscall_return(tf, 0);
        return true;
    }

    default:
        return false;
    }
}
