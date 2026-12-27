#include "exo_fs.h"
#include "exo_ns.h"

static __attribute__((noreturn)) void fail(void) {
    sys_print("[FS CRASH TEST] FAIL\n");
    sys_exit(1);
}

__attribute__((section(".text.entry"), noreturn, no_stack_protector))
void _start(void) {
    exo_user_init_canary();
    cap_id_t boot;
    while ((boot = sys_cap_recv()) == EXO_INVALID_CAP) sys_yield();
    if (sys_cap_bind(boot, USER_SCRATCH_VADDR, CAP_RIGHT_READ) != 0) fail();
    exo_task_t ns = *(const exo_task_t *)USER_SCRATCH_VADDR;
    if (sys_cap_revoke(boot) != 0) fail();
    exo_task_t router = exo_ns_lookup(ns, USER_SCRATCH_VADDR, "exofs-router");
    cap_id_t frame = sys_cap_mint_frame(CAP_RIGHT_ALL);
    cap_id_t reply = sys_cap_mint_reply();
    if (!router || !frame || !reply ||
        sys_cap_bind(frame, USER_SCRATCH_VADDR, CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0 ||
        sys_cap_grant(reply, router, CAP_RIGHT_WRITE) != 0) fail();
    struct exo_fs_msg *msg = (struct exo_fs_msg *)USER_SCRATCH_VADDR;
    exo_memset(msg, 0, sizeof(*msg));
    msg->reply_cap = reply;
    msg->op = FS_OP_READ;
    exo_memcpy(msg->name, "readme.txt", sizeof("readme.txt"));
    if (sys_cap_unbind(frame) != 0 ||
        sys_cap_transfer(router, frame, CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_GRANT) != 0 ||
        exo_ns_register(ns, USER_SCRATCH_VADDR, "crash-ready", sys_getpid()) != 0) fail();
    while (sys_cap_recv_id(frame) != frame) {
        if (sys_cap_wait_for(frame, router) != 0) fail();
    }
    if (sys_cap_bind(frame, USER_SCRATCH_VADDR, CAP_RIGHT_READ) != 0 ||
        msg->status != FS_ERR_PIPE || sys_cap_revoke(frame) != 0) fail();
    sys_print("[FS CRASH TEST] PASS\n");
    sys_exit(0);
}
