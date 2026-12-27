#include "exo_ns.h"
#include "exo_config.h"

static __attribute__((noreturn)) void fail(void) {
    sys_print("[NOTIFY CLIENT] FAIL\n");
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
    exo_task_t server = exo_ns_lookup(ns, USER_SCRATCH_VADDR, "notify-test");
    cap_id_t request = sys_cap_mint_frame(CAP_RIGHT_ALL);
    if (!server || request == EXO_INVALID_CAP ||
        sys_cap_transfer(server, request, CAP_RIGHT_READ) != 0) fail();
    cap_id_t event;
    while ((event = sys_cap_recv()) == EXO_INVALID_CAP) {
        if (sys_cap_wait_any(NULL, 0, true) != 0) fail();
    }
    if (sys_cap_notify(event) != 0 || sys_cap_revoke(event) != 0) fail();
    sys_exit(0);
}
