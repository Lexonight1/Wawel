#include "exo_ipc.h"
#include "exo_ns.h"
#include "exo_util.h"
#include "exo_config.h"

static void pong_main(void) {
    uint64_t my_tid = sys_getpid();

    /* Wait for bootstrap frame carrying ns_tid (0 if Name Service is not running) */
    cap_id_t boot_cap = EXO_INVALID_CAP;
    while ((boot_cap = sys_cap_recv()) == EXO_INVALID_CAP) {
        sys_yield();
    }

    if (sys_cap_bind(boot_cap, USER_SCRATCH_VADDR, CAP_RIGHT_READ) == 0) {
        exo_task_t ns_tid = *(const exo_task_t *)USER_SCRATCH_VADDR;
        sys_cap_revoke(boot_cap);
        if (ns_tid != 0 &&
            exo_ns_register(ns_tid, USER_SCRATCH_VADDR, "pong", my_tid) == 0) {
            sys_print("[pong.elf] Registered service 'pong' with Name Service (TID=");
            exo_print_uint(ns_tid);
            sys_print(")\n");
        }
    } else {
        sys_cap_revoke(boot_cap);
    }

    sys_print("[pong.elf] IPC server ready on TID=");
    exo_print_uint(my_tid);
    sys_print("\n");

    for (;;) {
        cap_id_t msg_cap = EXO_INVALID_CAP;
        while ((msg_cap = sys_cap_recv()) == EXO_INVALID_CAP) {
            sys_yield();
        }

        if (sys_cap_bind(msg_cap, USER_IPC_VADDR, CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0) {
            sys_cap_revoke(msg_cap);
            continue;
        }

        struct exo_ipc_msg *pkt = (struct exo_ipc_msg *)USER_IPC_VADDR;
        cap_id_t reply_cap = pkt->reply_cap;
        pkt->reply_cap = EXO_INVALID_CAP;
        pkt->text[255] = '\0';

        char req[128];
        size_t rlen = exo_strlen(pkt->text);
        if (rlen > 127) rlen = 127;
        exo_memcpy(req, pkt->text, rlen);
        req[rlen] = '\0';

        const char *prefix = "[PONG reply] Echo: ";
        size_t plen = exo_strlen(prefix);
        exo_memcpy(pkt->text, prefix, plen);

        size_t copy_len = rlen;
        if (plen + copy_len > 254) copy_len = 254 - plen;
        exo_memcpy(pkt->text + plen, req, copy_len);
        pkt->text[plen + copy_len] = '\0';

        sys_cap_unbind(msg_cap);
        if (reply_cap == EXO_INVALID_CAP ||
            sys_cap_reply(reply_cap, msg_cap, CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0) {
            if (reply_cap != EXO_INVALID_CAP) sys_cap_revoke(reply_cap);
            sys_cap_revoke(msg_cap);
        }
    }
}

__attribute__((section(".text.entry"), noreturn, no_stack_protector))
void _start(void) {
    exo_user_init_canary();
    pong_main();
    sys_exit(0);
}
