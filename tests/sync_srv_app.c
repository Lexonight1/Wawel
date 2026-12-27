#include "exo_ns.h"
#include "exo_config.h"

static __attribute__((noreturn)) void fail(void) {
    sys_print("[SYNC SERVER] FAIL\n");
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

    cap_id_t endpoint = sys_ipc_create_endpoint();
    if (endpoint == EXO_INVALID_CAP ||
        exo_ns_register(ns, USER_SCRATCH_VADDR, "sync-test", sys_getpid()) != 0) fail();
    sys_print("[SYNC SERVER] READY\n");

    struct exo_ipc_identity peer;
    cap_id_t client_endpoint;
    while ((client_endpoint = sys_cap_recv_identity(EXO_INVALID_CAP, &peer)) == EXO_INVALID_CAP)
        sys_yield();
    if (peer.sender == 0 || peer.uid != 1000) fail();
    cap_id_t client_copy = sys_cap_dup(endpoint, peer.sender, CAP_RIGHT_WRITE);
    if (client_copy == EXO_INVALID_CAP || sys_cap_send(peer.sender, client_copy) != 0) fail();

    for (unsigned i = 0; i < 9; i++) {
        struct exo_ipc_message msg;
        if (sys_ipc_receive(EXO_IPC_ANY, &msg) != 0 ||
            msg.sender != peer.sender || msg.uid != 1000 || msg.gid != 0 ||
            msg.data[0] != i || msg.reply == EXO_INVALID_CAP) fail();
        if (i == 0 && sys_ipc_sendrec(client_endpoint, &msg) != EXO_IPC_EDEADLK) fail();
        if (i == 8) sys_exit(0);
        cap_id_t reply = msg.reply;
        if (i == 1) {
            if (sys_cap_revoke(reply) != 0) fail();
            continue;
        }
        msg.data[0] = (uint8_t)(i + 1);
        if (sys_ipc_reply(reply, &msg) != 0 ||
            sys_ipc_reply(reply, &msg) != EXO_IPC_EPERM) fail();
    }
    fail();
}
