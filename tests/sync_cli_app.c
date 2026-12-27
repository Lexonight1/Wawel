#include "exo_ns.h"
#include "exo_config.h"

static __attribute__((noreturn)) void fail(void) {
    sys_print("[SYNC IPC TEST] FAIL\n");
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
    exo_task_t server = exo_ns_lookup(ns, USER_SCRATCH_VADDR, "sync-test");
    if (server == 0) fail();

    cap_id_t endpoint = sys_ipc_create_endpoint();
    cap_id_t server_copy = sys_cap_dup(endpoint, server, CAP_RIGHT_WRITE);
    if (endpoint == EXO_INVALID_CAP || server_copy == EXO_INVALID_CAP ||
        sys_cap_send(server, server_copy) != 0) fail();
    struct exo_ipc_identity peer;
    cap_id_t server_endpoint;
    while ((server_endpoint = sys_cap_recv_identity(EXO_INVALID_CAP, &peer)) == EXO_INVALID_CAP)
        sys_yield();
    if (peer.sender != server) fail();

    struct exo_ipc_message msg = {0};
    if (sys_ipc_reply(server_endpoint, &msg) != EXO_IPC_EPERM ||
        sys_ipc_sendrec(EXO_INVALID_CAP, &msg) != EXO_IPC_EPERM ||
        sys_ipc_sendrec(server_endpoint, (struct exo_ipc_message *)0) != EXO_IPC_EFAULT)
        fail();
    for (unsigned i = 0; i < 9; i++) {
        msg.sender = 0xabcdef;
        msg.uid = 0;
        msg.gid = 0;
        msg.data[0] = (uint8_t)i;
        int64_t rc = sys_ipc_sendrec(server_endpoint, &msg);
        if (i == 1 || i == 8) {
            if (rc != EXO_IPC_EPIPE) fail();
            continue;
        }
        if (rc != 0 || msg.sender != server || msg.uid != 1000 || msg.gid != 0 ||
            msg.reply != EXO_INVALID_CAP || msg.data[0] != i + 1) fail();
    }
    sys_print("[SYNC IPC TEST] PASS\n");
    sys_exit(0);
}
