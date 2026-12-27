#include "exo_fs.h"
#include "exo_ns.h"

#define REQUESTS 28U

static cap_id_t frames[REQUESTS];
static bool received[REQUESTS];

static __attribute__((noreturn)) void fail(void) {
    sys_print("[FS POOL TEST] FAIL\n");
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
    if (!router) fail();

    for (uint32_t i = 0; i < REQUESTS; i++) {
        frames[i] = sys_cap_mint_frame(CAP_RIGHT_ALL);
        cap_id_t reply = sys_cap_mint_reply();
        if (!frames[i] || !reply ||
            sys_cap_bind(frames[i], USER_SCRATCH_VADDR, CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0 ||
            sys_cap_grant(reply, router, CAP_RIGHT_WRITE) != 0) fail();
        struct exo_fs_msg *msg = (struct exo_fs_msg *)USER_SCRATCH_VADDR;
        exo_memset(msg, 0, sizeof(*msg));
        msg->reply_cap = reply;
        msg->seq = i + 1;
        msg->op = FS_OP_READ;
        msg->offset = i % 10;
        exo_memcpy(msg->name, "readme.txt", sizeof("readme.txt"));
        if (sys_cap_unbind(frames[i]) != 0) fail();
        while (sys_cap_transfer(router, frames[i],
                                CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_GRANT) != 0) {
            if (sys_task_alive(router) != 1) fail();
            sys_yield();
        }
    }

    for (uint32_t count = 0; count < REQUESTS;) {
        cap_id_t cap = sys_cap_recv();
        if (!cap) {
            if (sys_mailbox_wait(true) != 0 || sys_task_alive(router) != 1) fail();
            sys_mailbox_take_doorbells();
            continue;
        }
        uint32_t i;
        for (i = 0; i < REQUESTS && frames[i] != cap; i++) {}
        if (i == REQUESTS || received[i] ||
            sys_cap_bind(cap, USER_SCRATCH_VADDR, CAP_RIGHT_READ) != 0) fail();
        const struct exo_fs_msg *msg = (const struct exo_fs_msg *)USER_SCRATCH_VADDR;
        const char prefix[] = "Welcome to ExoFS!";
        uint32_t offset = i % 10;
        if (msg->seq != i + 1 || msg->status != 0 || msg->size < 7 ||
            msg->total_size != msg->size + offset) fail();
        for (uint32_t j = 0; j < 7; j++)
            if (msg->data[j] != prefix[offset + j]) fail();
        received[i] = true;
        count++;
        if (sys_cap_revoke(cap) != 0) fail();
    }
    sys_print("[FS POOL TEST] PASS\n");
    sys_exit(0);
}
