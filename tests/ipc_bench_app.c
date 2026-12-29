/* Syscall and IPC microbenchmark: guest cycles for one operation, no disk involved.
 *
 * The program is started twice. The first copy finds no "ipc-bench" service, registers
 * as it and answers; the second finds the first and measures. Each line reports one
 * operation, timed WARMUP + SAMPLES times with the first WARMUP thrown away:
 *
 *   empty          nothing: what the measurement itself costs
 *   getpid         a bare syscall
 *   wait_any       a syscall that copies 8 bytes in through the user-access window
 *   cap_send_recv  a capability into the caller's own mailbox and out again (2 syscalls)
 *   doorbell       ring the server's doorbell, sleep until it rings back
 *   sync_ipc       sendrec to the server, which receives and replies
 *
 * The last two include two task switches, and on more than one CPU the wake-up of a
 * sleeping CPU. Run it with tests/ipc_bench_qemu.py. */
#include "exo_ns.h"
#include "exo_config.h"
#include "bench_common.h"

#define WARMUP 256U
#define SAMPLES 2048U
#define ROUNDS (WARMUP + SAMPLES)
#define SERVICE "ipc-bench"

static uint64_t samples[SAMPLES];
static exo_task_t self;
static exo_task_t peer;
static cap_id_t event;         /* the client's own notification */
static cap_id_t peer_bell;     /* rings the other task */
static cap_id_t peer_endpoint; /* the server's endpoint, held by the client */
static struct exo_ipc_message message;

static __attribute__((noreturn)) void fail(const char *why) {
    sys_print("[IPC BENCH] FAIL: ");
    sys_print(why);
    sys_print("\n");
    sys_exit(1);
}

/* The next capability in the mailbox, which must come from the other task. */
static cap_id_t receive_from_peer(void) {
    cap_id_t cap;
    exo_task_t sender = 0;
    while ((cap = sys_cap_recv_from(EXO_INVALID_CAP, &sender)) == EXO_INVALID_CAP) {
        if (sys_mailbox_wait(true) != 0) fail("mailbox wait");
    }
    if (peer == 0) peer = sender;
    if (sender != peer) fail("capability from a stranger");
    return cap;
}

/* A capability of the caller's own, copied for the other task and put in its mailbox. A
 * sender has one message there at a time: the next goes in once the other task has taken
 * the last one out. */
static void hand_over(cap_id_t own) {
    uint64_t deadline = exo_deadline_ms(2000);
    while (exo_cap_share(peer, own, CAP_RIGHT_WRITE) == EXO_INVALID_CAP) {
        if (exo_deadline_passed(deadline)) fail("capability hand-over");
        sys_yield();
    }
}

static void await_ring(void) {
    uint64_t bells;
    while ((bells = sys_mailbox_take_doorbells()) == 0) {
        if (sys_mailbox_wait(false) != 0) fail("doorbell wait");
    }
    if (bells >> 32) fail("the other task exited");
}

static __attribute__((noreturn)) void serve(exo_task_t ns) {
    cap_id_t bell = sys_mailbox_create_doorbell();
    cap_id_t endpoint = sys_ipc_create_endpoint();
    if (bell == EXO_INVALID_CAP || endpoint == EXO_INVALID_CAP ||
        exo_ns_register(ns, USER_SCRATCH_VADDR, SERVICE, self) != 0) fail("server setup");
    sys_print("[IPC BENCH] server ready\n");

    peer_bell = receive_from_peer();
    hand_over(bell);
    hand_over(endpoint);
    for (uint32_t i = 0; i < ROUNDS; i++) {
        await_ring();
        if (sys_mailbox_ring(peer_bell) != 0) fail("ring back");
    }
    for (uint32_t i = 0; i < ROUNDS; i++) {
        if (sys_ipc_receive(peer, &message) != 0 ||
            sys_ipc_reply(message.reply, &message) != 0) fail("receive and reply");
    }
    if (exo_ns_unregister(ns, USER_SCRATCH_VADDR, SERVICE, self) != 0) fail("unregister");
    sys_exit(0);
}

static void op_empty(void) {}

static void op_getpid(void) {
    if (sys_getpid() != self) fail("getpid");
}

static void prepare_wait_any(void) {
    if (sys_cap_notify(event) != 0) fail("notify");
}

/* The notification is pending, so the call copies the ID in and returns at once. */
static void op_wait_any(void) {
    if (sys_cap_wait_any(&event, 1, false) != 0) fail("wait_any");
}

static void op_cap_send_recv(void) {
    if (sys_cap_send(self, event) != 0 || sys_cap_recv() != event) fail("cap_send_recv");
}

static void op_doorbell(void) {
    if (sys_mailbox_ring(peer_bell) != 0) fail("ring");
    await_ring();
}

static void op_sync_ipc(void) {
    if (sys_ipc_sendrec(peer_endpoint, &message) != 0) fail("sendrec");
}

static void append(char *line, uint32_t *len, const char *text) {
    while (*text) line[(*len)++] = *text++;
    line[*len] = '\0';
}

static void append_field(char *line, uint32_t *len, const char *name, uint64_t value) {
    char digits[24];
    exo_format_uint(value, digits);
    append(line, len, name);
    append(line, len, digits);
}

/* One line per operation, built whole so another task's output cannot split it. */
static void measure(const char *name, void (*prepare)(void), void (*operation)(void)) {
    for (uint32_t i = 0; i < ROUNDS; i++) {
        if (prepare) prepare();
        uint64_t begin = exo_arch_cycles();
        operation();
        uint64_t cycles = exo_arch_cycles() - begin;
        if (i >= WARMUP) samples[i - WARMUP] = cycles;
    }
    bench_sort(samples, SAMPLES);
    char line[160];
    uint32_t len = 0;
    append(line, &len, "[IPC BENCH] op=");
    append(line, &len, name);
    append_field(line, &len, " samples=", SAMPLES);
    append_field(line, &len, " min=", samples[0]);
    append_field(line, &len, " p50=", samples[SAMPLES / 2]);
    append_field(line, &len, " p99=", samples[SAMPLES * 99 / 100]);
    append_field(line, &len, " max=", samples[SAMPLES - 1]);
    append(line, &len, "\n");
    sys_print(line);
}

static __attribute__((noreturn)) void measure_all(void) {
    cap_id_t bell = sys_mailbox_create_doorbell();
    event = sys_cap_mint_notification();
    if (bell == EXO_INVALID_CAP || event == EXO_INVALID_CAP) fail("client setup");
    hand_over(bell);
    peer_bell = receive_from_peer();
    peer_endpoint = receive_from_peer();

    /* Keep this CPU busy before the first measurement. The task may have just been put
     * on a CPU that was idle, and under a hypervisor an idle virtual CPU's host core is
     * asleep: for the first millisecond or two it runs below its normal speed, and each
     * operation here is measured in less than one. */
    for (uint64_t settled = exo_deadline_ms(BENCH_SETTLE_MS); !exo_deadline_passed(settled);) {}

    measure("empty", NULL, op_empty);
    measure("getpid", NULL, op_getpid);
    measure("wait_any", prepare_wait_any, op_wait_any);
    measure("cap_send_recv", NULL, op_cap_send_recv);
    /* The server answers ROUNDS doorbells, then ROUNDS messages: keep this order. */
    measure("doorbell", NULL, op_doorbell);
    measure("sync_ipc", NULL, op_sync_ipc);
    sys_print("[IPC BENCH] DONE\n");
    sys_exit(0);
}

__attribute__((section(".text.entry"), noreturn, no_stack_protector))
void _start(void) {
    exo_user_init_canary();
    cap_id_t boot;
    while ((boot = sys_cap_recv()) == EXO_INVALID_CAP) sys_yield();
    if (sys_cap_bind(boot, USER_SCRATCH_VADDR, CAP_RIGHT_READ) != 0) fail("boot frame");
    exo_task_t ns = *(const exo_task_t *)USER_SCRATCH_VADDR;
    if (sys_cap_revoke(boot) != 0) fail("boot frame revoke");
    self = sys_getpid();
    peer = exo_ns_lookup(ns, USER_SCRATCH_VADDR, SERVICE);
    if (peer == 0) serve(ns);
    measure_all();
}
