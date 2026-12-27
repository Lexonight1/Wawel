#include "user/sdk/exo_util.h"

static void worker_main(void) {
    uint64_t tid = sys_getpid();
    uint64_t iter = 0;

    for (;;) {
        volatile uint64_t acc = tid;
        for (uint64_t i = 0; i < 8000000ULL; i++) {
            acc = (acc * 6364136223846793005ULL) + 1442695040888963407ULL;
        }

        cap_id_t frame = sys_cap_mint_frame(CAP_RIGHT_READ | CAP_RIGHT_WRITE);
        if (frame != EXO_INVALID_CAP) {
            if (sys_cap_bind(frame, 0x72000000ULL, CAP_RIGHT_READ | CAP_RIGHT_WRITE) == 0) {
                volatile uint64_t *p = (volatile uint64_t *)0x72000000ULL;
                *p = acc;
            }
            sys_cap_revoke(frame);
        }

        iter++;
        sys_print("[spinner TID=");
        exo_print_uint(tid);
        sys_print("] beat #");
        exo_print_uint(iter);
        sys_print("\n");
    }
}

__attribute__((section(".text.entry"), noreturn, no_stack_protector))
void _start(void) {
    exo_user_init_canary();
    worker_main();
    sys_exit(0);
}
