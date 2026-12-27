#include "exo_fs.h"
#include "exo_ns.h"
#include "exo_fs_bench.h"
#include "bench_common.h"

#define CLIENT_CPU 2U
#define MAX_QD 28U
#define MAX_SAMPLES 1024U
#define WRITE_BYTES 256U
/* 0 = reads only; N = every Nth request overwrites a small file instead. */
#ifndef BENCH_WRITE_EVERY
#define BENCH_WRITE_EVERY 0U
#endif

struct pending {
    cap_id_t frame;
    uint64_t started;
    uint32_t seq;
    bool active;
    bool is_write;
};

static struct pending pending[MAX_QD];
static uint64_t latencies[MAX_SAMPLES];       /* reads */
static uint64_t write_latencies[MAX_SAMPLES];
static exo_task_t router;
static exo_task_t probe;
static struct bench_ctl *ctl;
static const char *const files[] = {"fs_server.elf", "fs_router.elf", "hello.elf", "bench.elf"};
/* One per shard with two workers: bw0.txt routes to shard 0, bw1.txt to shard 1. */
static const char *const write_files[] = {"bw0.txt", "bw1.txt"};
static uint32_t writes_sent;

static __attribute__((noreturn)) void fail(const char *why) {
    sys_print("[BENCH] FAIL: ");
    sys_print(why);
    sys_print("\n");
    sys_exit(1);
}

static void append(char *out, uint32_t *len, const char *text) {
    while (*text) out[(*len)++] = *text++;
    out[*len] = '\0';
}

static void append_number(char *out, uint32_t *len, uint64_t value) {
    char digits[21];
    uint32_t count = 0;
    do { digits[count++] = (char)('0' + value % 10); value /= 10; } while (value);
    while (count) out[(*len)++] = digits[--count];
    out[*len] = '\0';
}

static bool is_write_seq(uint32_t seq) {
#if BENCH_WRITE_EVERY
    return seq % BENCH_WRITE_EVERY == BENCH_WRITE_EVERY - 1U;
#else
    (void)seq;
    return false;
#endif
}

static void send_request(struct pending *slot, uint32_t seq) {
    slot->frame = sys_cap_mint_frame(CAP_RIGHT_ALL);
    cap_id_t reply = sys_cap_mint_reply();
    if (!slot->frame || !reply ||
        sys_cap_bind(slot->frame, USER_SCRATCH_VADDR, CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0 ||
        sys_cap_grant(reply, router, CAP_RIGHT_WRITE) != 0) fail("request setup");
    struct exo_fs_msg *msg = (struct exo_fs_msg *)USER_SCRATCH_VADDR;
    exo_memset(msg, 0, sizeof(*msg));
    msg->reply_cap = reply;
    msg->seq = seq;
    slot->is_write = is_write_seq(seq);
    const char *name = files[seq % (sizeof(files) / sizeof(files[0]))];
    msg->op = FS_OP_READ;
    if (slot->is_write) {
        name = write_files[writes_sent++ % 2U];
        msg->op = FS_OP_WRITE;
        msg->size = WRITE_BYTES;
        exo_memset(msg->data, (int)('a' + seq % 26U), WRITE_BYTES);
    }
    exo_memcpy(msg->name, name, exo_strlen(name) + 1);
    if (sys_cap_unbind(slot->frame) != 0) fail("request unbind");
    slot->active = true;
    slot->seq = seq;
    slot->started = exo_arch_cycles();
    while (sys_cap_transfer(router, slot->frame,
                            CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_GRANT) != 0) {
        if (sys_task_alive(router) != 1) fail("router exited");
        sys_yield();
    }
}

static uint32_t receive_reply(uint32_t qd, uint64_t *received_at) {
    for (;;) {
        cap_id_t cap = sys_cap_recv();
        if (cap && received_at) *received_at = exo_arch_cycles();
        if (!cap) {
            if (sys_mailbox_wait(true) != 0 || sys_task_alive(router) != 1) fail("reply wait");
            sys_mailbox_take_doorbells();
            continue;
        }
        uint32_t i;
        for (i = 0; i < qd && !(pending[i].active && pending[i].frame == cap); i++) {}
        if (i == qd || sys_cap_bind(cap, USER_SCRATCH_VADDR, CAP_RIGHT_READ) != 0) fail("bad reply");
        const struct exo_fs_msg *msg = (const struct exo_fs_msg *)USER_SCRATCH_VADDR;
        if (msg->seq != pending[i].seq || msg->status != 0 || msg->size == 0)
            fail("request failed");
        if (sys_cap_unbind(cap) != 0 || sys_cap_revoke(cap) != 0) fail("reply cleanup");
        pending[i].active = false;
        return i;
    }
}

static void run(uint32_t phase, uint32_t qd, uint32_t warmup, uint32_t measured) {
    uint32_t issued = 0;
    for (uint32_t i = 0; i < qd; i++) send_request(&pending[i], issued++);
    for (uint32_t completed = 0; completed < warmup; completed++) {
        uint32_t slot = receive_reply(qd, NULL);
        if (issued < warmup) send_request(&pending[slot], issued++);
    }
    if (exo_fs_rpc(router, USER_SCRATCH_VADDR, FS_OP_BENCH_RESET, NULL, 0, 0,
                   NULL, NULL, 0, NULL, NULL) != 0) fail("stats reset");
    __atomic_store_n(&ctl->phase, phase, __ATOMIC_RELEASE);
    while (__atomic_load_n(&ctl->started_phase, __ATOMIC_ACQUIRE) != phase) {
        if (sys_task_alive(probe) != 1) fail("probe exited");
        sys_yield();
    }
    uint64_t measure_start = exo_arch_cycles();
    for (uint32_t i = 0; i < qd; i++) send_request(&pending[i], issued++);
    uint32_t measure_issued = qd, reads = 0, writes = 0;
    for (uint32_t completed = 0; completed < measured; completed++) {
        uint64_t now;
        uint32_t slot = receive_reply(qd, &now);
        if (pending[slot].is_write) write_latencies[writes++] = now - pending[slot].started;
        else latencies[reads++] = now - pending[slot].started;
        if (measure_issued < measured) {
            send_request(&pending[slot], issued++);
            measure_issued++;
        }
    }
    uint64_t measure_end = exo_arch_cycles();
    __atomic_store_n(&ctl->phase, 0, __ATOMIC_RELEASE);
    while (__atomic_load_n(&ctl->completed_phase, __ATOMIC_ACQUIRE) != phase) {
        if (sys_task_alive(probe) != 1) fail("probe exited");
        sys_yield();
    }
    struct exo_fs_bench_stats stats;
    uint32_t stats_size = 0;
    if (exo_fs_rpc(router, USER_SCRATCH_VADDR, FS_OP_BENCH_SNAPSHOT, NULL, 0, 0,
                   NULL, &stats, sizeof(stats), &stats_size, NULL) != 0 ||
        stats_size != sizeof(stats) || stats.shards != 2) fail("stats snapshot");
    uint32_t submissions = 0;
    for (uint32_t i = 0; i < stats.shards; i++) submissions += stats.submissions[i];
    if (submissions != measured || ctl->samples[phase] == 0 ||
        ctl->probe_tsc_cycles[phase] == 0 || reads == 0) fail("invalid measurement");

    bench_sort(latencies, reads);
    bench_sort(write_latencies, writes);
    char line[512];
    uint32_t len = 0;
    append(line, &len, "[BENCH] qd=");
    append_number(line, &len, qd);
    append(line, &len, " getpid_max=");
    append_number(line, &len, ctl->max_cycles[phase]);
    append(line, &len, " getpid_samples=");
    append_number(line, &len, ctl->samples[phase]);
    append(line, &len, " probe_tsc_cycles=");
    append_number(line, &len, ctl->probe_tsc_cycles[phase]);
    append(line, &len, " lat_min=");
    append_number(line, &len, latencies[0]);
    append(line, &len, " lat_p50=");
    append_number(line, &len, latencies[reads / 2]);
    append(line, &len, " lat_p99=");
    append_number(line, &len, latencies[reads * 99 / 100]);
    append(line, &len, " cyc_per_op=");
    append_number(line, &len, (measure_end - measure_start) / measured);
    append(line, &len, " measure_tsc_cycles=");
    append_number(line, &len, measure_end - measure_start);
    append(line, &len, " completions=");
    append_number(line, &len, measured);
    append(line, &len, "\n");
    sys_print(line);
    if (writes) {
        len = 0;
        append(line, &len, "[BENCH] mixed qd=");
        append_number(line, &len, qd);
        append(line, &len, " reads=");
        append_number(line, &len, reads);
        append(line, &len, " read_max=");
        append_number(line, &len, latencies[reads - 1]);
        append(line, &len, " writes=");
        append_number(line, &len, writes);
        append(line, &len, " write_min=");
        append_number(line, &len, write_latencies[0]);
        append(line, &len, " write_p50=");
        append_number(line, &len, write_latencies[writes / 2]);
        append(line, &len, " write_p99=");
        append_number(line, &len, write_latencies[writes * 99 / 100]);
        append(line, &len, " write_max=");
        append_number(line, &len, write_latencies[writes - 1]);
        append(line, &len, "\n");
        sys_print(line);
    }
    len = 0;
    append(line, &len, "[BENCH] occupancy qd=");
    append_number(line, &len, qd);
    append(line, &len, " router_jobs_peak=");
    append_number(line, &len, stats.router_jobs_peak);
    append(line, &len, " router_queued_peak=");
    append_number(line, &len, stats.router_queued_peak);
    append(line, &len, " worker_slots_total_peak=");
    append_number(line, &len, stats.worker_slots_total_peak);
    append(line, &len, " occupancy_samples=");
    append_number(line, &len, stats.occupancy_samples);
    append(line, &len, " slots_total_sum=");
    append_number(line, &len, stats.worker_slots_total_sum);
    for (uint32_t i = 0; i < stats.shards; i++) {
        append(line, &len, " slots");
        append_number(line, &len, i);
        append(line, &len, "=");
        append_number(line, &len, stats.worker_slots_peak[i]);
        append(line, &len, " slots_sum");
        append_number(line, &len, i);
        append(line, &len, "=");
        append_number(line, &len, stats.worker_slots_sum[i]);
        append(line, &len, " ring_observed");
        append_number(line, &len, i);
        append(line, &len, "=");
        append_number(line, &len, stats.request_ring_observed_peak[i]);
        append(line, &len, " ring_sum");
        append_number(line, &len, i);
        append(line, &len, "=");
        append_number(line, &len, stats.request_ring_observed_sum[i]);
        append(line, &len, " submissions");
        append_number(line, &len, i);
        append(line, &len, "=");
        append_number(line, &len, stats.submissions[i]);
    }
    append(line, &len, "\n");
    sys_print(line);
}

__attribute__((section(".text.entry"), noreturn, no_stack_protector))
void _start(void) {
    exo_user_init_canary();
    cap_id_t boot;
    while ((boot = sys_cap_recv()) == EXO_INVALID_CAP) sys_yield();
    if (sys_cap_bind(boot, USER_SCRATCH_VADDR, CAP_RIGHT_READ) != 0) fail("boot frame");
    exo_task_t ns = *(const exo_task_t *)USER_SCRATCH_VADDR;
    sys_cap_revoke(boot);
    router = exo_ns_lookup(ns, USER_SCRATCH_VADDR, "exofs-router");
    probe = exo_ns_lookup(ns, USER_SCRATCH_VADDR, "bench-probe");
    if (!router || !probe) fail("service lookup");

    cap_id_t frame = sys_cap_mint_frame(CAP_RIGHT_ALL);
    if (!frame || sys_cap_bind(frame, USER_WORKER_VADDR, CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0)
        fail("control frame");
    ctl = (struct bench_ctl *)USER_WORKER_VADDR;
    exo_memset(ctl, 0, sizeof(*ctl));
    cap_id_t shared = sys_cap_dup(frame, sys_getpid(),
                                  CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_GRANT);
    if (!shared || sys_cap_transfer(probe, shared, CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0)
        fail("control transfer");
    while (!__atomic_load_n(&ctl->ready, __ATOMIC_ACQUIRE)) {
        if (sys_task_alive(probe) != 1) fail("probe exited");
        sys_yield();
    }
    if (!exo_bench_pin(CLIENT_CPU, true)) fail("client pin");

    /* The host's speed is read before and after the phases and the slower reading
     * reported, so a host CPU that slowed down part of the way through shows. */
    uint64_t host = bench_host_cycles(latencies, MAX_SAMPLES);
    run(1, 1, 112, 200);
    run(2, MAX_QD, 4 * MAX_QD, 600);
    uint64_t host_after = bench_host_cycles(latencies, MAX_SAMPLES);
    char line[64];
    uint32_t len = 0;
    append(line, &len, "[BENCH] host cycles=");
    append_number(line, &len, host > host_after ? host : host_after);
    append(line, &len, "\n");
    sys_print(line);
    __atomic_store_n(&ctl->stop, 1, __ATOMIC_RELEASE);
    while (sys_task_alive(probe) == 1) sys_yield();
    if (!exo_bench_pin(3, true)) fail("probe CPU reservation not released");
    sys_print("[BENCH] DONE\n");
    sys_exit(0);
}
