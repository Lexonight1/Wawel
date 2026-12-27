#include "exo_ns.h"
#include "exo_config.h"

struct ns_entry {
    bool       used;
    char       name[NS_MAX_NAME];
    exo_task_t tid;
};

static struct ns_entry registry[NS_MAX_ENTRIES];

static int ns_handle_register(const char *name, exo_task_t tid, int *out_slot, struct ns_entry *out_prev) {
    if (name[0] == '\0' || tid == 0) return -1;

    int free_idx = -1;
    for (int i = 0; i < NS_MAX_ENTRIES; i++) {
        if (registry[i].used && exo_streq(registry[i].name, name)) {
            if (registry[i].tid != tid) return -1;
            if (out_slot) *out_slot = i;
            if (out_prev) *out_prev = registry[i];
            registry[i].tid = tid;
            return 0;
        }
        if (!registry[i].used && free_idx < 0) {
            free_idx = i;
        }
    }
    if (free_idx < 0) return -1;

    if (out_slot) *out_slot = free_idx;
    if (out_prev) *out_prev = registry[free_idx];

    registry[free_idx].used = true;
    registry[free_idx].tid  = tid;
    exo_memset(registry[free_idx].name, 0, NS_MAX_NAME);
    size_t len = exo_strlen(name);
    if (len >= NS_MAX_NAME) len = NS_MAX_NAME - 1;
    exo_memcpy(registry[free_idx].name, name, len);
    return 0;
}

static int ns_handle_unregister(const char *name, exo_task_t expected_tid, exo_task_t sender) {
    for (int i = 0; i < NS_MAX_ENTRIES; i++) {
        if (registry[i].used && exo_streq(registry[i].name, name)) {
            if (registry[i].tid == sender && (expected_tid == 0 || registry[i].tid == expected_tid)) {
                registry[i] = (struct ns_entry){0};
                return 0;
            }
            return -1; /* Owned by a different task */
        }
    }
    return 0; /* Already absent: idempotent success */
}


static exo_task_t ns_handle_lookup(const char *name) {
    for (int i = 0; i < NS_MAX_ENTRIES; i++) {
        if (registry[i].used && exo_streq(registry[i].name, name)) {
            return registry[i].tid;
        }
    }
    return 0;
}

static void ns_main(void) {
    sys_print("[ns.elf] Name Service ready on TID=");
    exo_print_uint(sys_getpid());
    sys_print("\n");

    for (;;) {
        cap_id_t msg_cap = EXO_INVALID_CAP;
        struct exo_ipc_identity identity;
        while ((msg_cap = sys_cap_recv_identity(EXO_INVALID_CAP, &identity)) == EXO_INVALID_CAP) {
            /* Sleep until a request arrives. One that arrives between the receive and
             * the wait makes the wait return at once. */
            if (sys_mailbox_wait(true) != 0) sys_exit(1);
        }

        if (sys_cap_bind(msg_cap, USER_IPC_VADDR, CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0) {
            sys_cap_revoke(msg_cap);
            continue;
        }

        struct exo_ns_msg *pkt = (struct exo_ns_msg *)USER_IPC_VADDR;
        cap_id_t reply_cap = pkt->reply_cap;
        uint32_t op = pkt->op;
        exo_task_t requested_tid = pkt->tid;
        char name[NS_MAX_NAME];
        exo_memcpy(name, pkt->name, sizeof(name));
        name[NS_MAX_NAME - 1] = '\0';
        pkt->reply_cap = EXO_INVALID_CAP;

        int reg_slot = -1;
        struct ns_entry prev_entry = {0};
        bool did_register = false;

        if (op == NS_OP_REGISTER) {
            pkt->status = requested_tid == identity.sender
                ? ns_handle_register(name, requested_tid, &reg_slot, &prev_entry) : -1;
            did_register = (pkt->status == 0);
        } else if (op == NS_OP_UNREGISTER) {
            pkt->status = ns_handle_unregister(name, requested_tid, identity.sender);
        } else if (op == NS_OP_LOOKUP) {
            exo_task_t found = ns_handle_lookup(name);
            pkt->tid    = found;
            pkt->status = (found != 0) ? 0 : -1;
        } else {
            pkt->status = -1;
        }

        sys_cap_unbind(msg_cap);
        if (reply_cap == EXO_INVALID_CAP ||
            sys_cap_reply(reply_cap, msg_cap, CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0) {
            if (did_register && reg_slot >= 0) {
                registry[reg_slot] = prev_entry;
            }
            if (reply_cap != EXO_INVALID_CAP) sys_cap_revoke(reply_cap);
            sys_cap_revoke(msg_cap);
        }
    }
}

__attribute__((section(".text.entry"), noreturn, no_stack_protector))
void _start(void) {
    exo_user_init_canary();
    ns_main();
    sys_exit(0);
}
