#ifndef _LIBOS_EXO_NS_H_
#define _LIBOS_EXO_NS_H_

#include "exo_util.h"
#include "exo_config.h"

#define NS_OP_REGISTER   1
#define NS_OP_LOOKUP     2
#define NS_OP_UNREGISTER 3

struct exo_ns_msg {
    cap_id_t   reply_cap;
    uint64_t   seq;
    uint32_t   op;
    int32_t    status;   /* 0 = OK, -1 = error / not found */
    exo_task_t tid;
    char       name[NS_MAX_NAME];
};

#define NS_REPLY_TIMEOUT_MS 2000U

static inline int exo_ns_call(exo_task_t ns_tid, uint64_t scratch_vaddr,
                              uint32_t op, const char *name, exo_task_t *io_tid) {
    if (ns_tid == 0 || !name) return -1;

    size_t nlen = exo_strlen(name);
    if (nlen == 0 || nlen >= NS_MAX_NAME) return -1;

    cap_id_t msg_cap   = sys_cap_mint_frame(CAP_RIGHT_ALL);
    cap_id_t reply_cap = sys_cap_mint_reply();
    if (msg_cap == EXO_INVALID_CAP || reply_cap == EXO_INVALID_CAP) {
        if (msg_cap != EXO_INVALID_CAP) sys_cap_revoke(msg_cap);
        if (reply_cap != EXO_INVALID_CAP) sys_cap_revoke(reply_cap);
        return -1;
    }

    if (sys_cap_bind(msg_cap, scratch_vaddr, CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0) {
        sys_cap_revoke(reply_cap);
        sys_cap_revoke(msg_cap);
        return -1;
    }

    if (sys_cap_grant(reply_cap, ns_tid, CAP_RIGHT_WRITE) != 0) {
        sys_cap_revoke(reply_cap);
        sys_cap_revoke(msg_cap);
        return -1;
    }

    struct exo_ns_msg *pkt = (struct exo_ns_msg *)(uintptr_t)scratch_vaddr;
    exo_memset(pkt, 0, sizeof(*pkt));
    pkt->reply_cap = reply_cap;
    pkt->seq       = 1;
    pkt->op        = op;
    pkt->status    = -1;
    pkt->tid       = io_tid ? *io_tid : 0;
    exo_memcpy(pkt->name, name, nlen);
    pkt->name[nlen] = '\0';

    sys_cap_unbind(msg_cap);

    if (sys_cap_transfer(ns_tid, msg_cap, CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_GRANT) != 0) {
        sys_cap_revoke(reply_cap);
        sys_cap_revoke(msg_cap);
        return -1;
    }

    bool got_reply = false;
    uint64_t deadline = exo_deadline_ms(NS_REPLY_TIMEOUT_MS);
    while (!exo_deadline_passed(deadline)) {
        if (sys_cap_recv_id(msg_cap) == msg_cap) {
            got_reply = true;
            break;
        }
        if (sys_task_alive(ns_tid) != 1) break;
        sys_yield();
    }

    if (!got_reply) {
        sys_cap_revoke(reply_cap);
        if (sys_cap_recv_id(msg_cap) == msg_cap) {
            got_reply = true;
        } else {
            return -1;
        }
    }

    int rc = -1;
    if (sys_cap_bind(msg_cap, scratch_vaddr, CAP_RIGHT_READ) == 0) {
        if (pkt->status == 0) {
            if (io_tid) *io_tid = pkt->tid;
            rc = 0;
        }
    }
    sys_cap_revoke(msg_cap);
    return rc;
}

static inline int exo_ns_register(exo_task_t ns_tid, uint64_t scratch_vaddr,
                                  const char *name, exo_task_t service_tid) {
    exo_task_t tid = service_tid;
    return exo_ns_call(ns_tid, scratch_vaddr, NS_OP_REGISTER, name, &tid);
}

static inline int exo_ns_unregister(exo_task_t ns_tid, uint64_t scratch_vaddr,
                                    const char *name, exo_task_t expected_tid) {
    exo_task_t tid = expected_tid;
    return exo_ns_call(ns_tid, scratch_vaddr, NS_OP_UNREGISTER, name, &tid);
}

static inline exo_task_t exo_ns_lookup(exo_task_t ns_tid, uint64_t scratch_vaddr,
                                       const char *name) {
    exo_task_t tid = 0;
    if (exo_ns_call(ns_tid, scratch_vaddr, NS_OP_LOOKUP, name, &tid) != 0) {
        return 0;
    }
    return tid;
}

#endif /* !_LIBOS_EXO_NS_H_ */
