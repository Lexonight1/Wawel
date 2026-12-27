#include "exo_user.h"
#include "exo_config.h"

__attribute__((section(".text.entry"), noreturn, no_stack_protector))
void _start(void) {
    exo_user_init_canary();
    exo_task_t sender = 0;
    cap_id_t boot = EXO_INVALID_CAP;
    while ((boot = sys_cap_recv_from(EXO_INVALID_CAP, &sender)) == EXO_INVALID_CAP)
        sys_yield();
    if (sys_cap_bind(boot, USER_SCRATCH_VADDR, CAP_RIGHT_READ) != 0)
        sys_exit(1);
    exo_task_t parent = (exo_task_t)((const uint64_t *)USER_SCRATCH_VADDR)[1];
    if (sender == 0 || sender != parent || sys_cap_revoke(boot) != 0)
        sys_exit(1);

    cap_id_t cap = sys_cap_mint_frame(CAP_RIGHT_ALL);
    if (cap == EXO_INVALID_CAP ||
        sys_cap_transfer(sys_getpid(), cap, CAP_RIGHT_READ) != 0)
        sys_exit(1);
    sender = 0;
    if (sys_cap_recv_from(cap, &sender) != cap || sender != sys_getpid())
        sys_exit(1);
    if (sys_cap_revoke(cap) != 0) sys_exit(1);
    sys_print("[IPC SENDER TEST] PASS\n");
    sys_exit(0);
}
