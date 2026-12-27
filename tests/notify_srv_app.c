#include "exo_ns.h"
#include "exo_config.h"

static __attribute__((noreturn)) void fail(void) {
    sys_print("[NOTIFY SERVER] FAIL\n");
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
    cap_id_t event = sys_cap_mint_notification();
    if (event == EXO_INVALID_CAP ||
        sys_cap_notify(event) != 0 ||
        sys_cap_wait_any(&event, 1, false) != 0 ||
        exo_ns_register(ns, USER_SCRATCH_VADDR, "notify-test", sys_getpid()) != 0) fail();
    sys_print("[NOTIFY SERVER] READY\n");

    struct exo_ipc_identity peer;
    cap_id_t request;
    while ((request = sys_cap_recv_identity(EXO_INVALID_CAP, &peer)) == EXO_INVALID_CAP) {
        if (sys_cap_wait_any(NULL, 0, true) != 0) fail();
    }
    if (peer.sender == 0 || peer.uid != 1000 || sys_cap_revoke(request) != 0) fail();
    cap_id_t signal = sys_cap_dup(event, peer.sender, CAP_RIGHT_WRITE);
    if (signal == EXO_INVALID_CAP || sys_cap_send(peer.sender, signal) != 0) fail();
    if (sys_cap_wait_any(&event, 1, true) != 0) fail();
    sys_print("[NOTIFICATION TEST] PASS\n");
    sys_exit(0);
}
