#include "exo_fs.h"
#include "exo_ns.h"

__attribute__((section(".text.entry"), noreturn, no_stack_protector))
void _start(void) {
    exo_user_init_canary();
    cap_id_t boot = EXO_INVALID_CAP;
    while ((boot = sys_cap_recv()) == EXO_INVALID_CAP) sys_yield();
    if (sys_cap_bind(boot, USER_SCRATCH_VADDR, CAP_RIGHT_READ) != 0) sys_exit(1);
    exo_task_t ns = (exo_task_t)((const uint64_t *)USER_SCRATCH_VADDR)[0];
    if (sys_cap_revoke(boot) != 0) sys_exit(1);
    exo_task_t fs = exo_ns_lookup(ns, USER_SCRATCH_VADDR, "exofs");
    const char data[] = "changed";
    if (fs == 0 ||
        exo_fs_rpc(fs, USER_SCRATCH_VADDR, FS_OP_READ, "readme.txt",
                   0, 0, NULL, NULL, 0, NULL, NULL) != 0 ||
        exo_fs_rpc(fs, USER_SCRATCH_VADDR, FS_OP_TOUCH, "legacy.txt",
                   0, 0, NULL, NULL, 0, NULL, NULL) != FS_ERR_READONLY ||
        exo_fs_rpc(fs, USER_SCRATCH_VADDR, FS_OP_WRITE, "readme.txt",
                   0, sizeof(data), data, NULL, 0, NULL, NULL) != FS_ERR_READONLY ||
        exo_fs_rpc(fs, USER_SCRATCH_VADDR, FS_OP_RM, "readme.txt",
                   0, 0, NULL, NULL, 0, NULL, NULL) != FS_ERR_READONLY)
        sys_exit(1);
    sys_print("[LEGACY DIRECT TEST] PASS\n");
    sys_exit(0);
}
