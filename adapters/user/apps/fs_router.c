#include "exo_fs.h"
#include "exo_fs_ring.h"
#include "exo_ns.h"
#ifdef EXO_BENCH
#include "exo_fs_bench.h"
#endif

#define ROUTER_MAX_JOBS (EXO_FS_POOL_SLOTS * EXOFS_MAX_SHARDS + 1U)
#define ALL_SLOTS_MASK ((1U << EXO_FS_POOL_SLOTS) - 1U)
#define ATTACH_TIMEOUT_MS 5000U

struct router_job {
    cap_id_t client_cap;
    cap_id_t reply_cap;
    exo_task_t client_tid;
    uint32_t op;
    uint32_t offset;
    uint32_t size;
    uint32_t shard;
    uint32_t listing_size;
    uint32_t needed_mask;
    uint32_t submitted_mask;
    uint32_t remaining_mask;
    uint64_t seq;
    uint64_t uid;
    uint64_t gid;
    char name[EXOFS_MAX_NAME];
    bool queued;
    bool reply_ready;
};

struct router_slot {
    struct router_job *job;
    uint32_t sequence;
};

struct router_worker {
    exo_task_t tid;
    struct exo_fs_pool_channel *channel;
    cap_id_t channel_cap;
    cap_id_t req_doorbell_cap;
    cap_id_t resp_doorbell_cap;
    cap_id_t frames[EXO_FS_POOL_SLOTS];
    uint64_t buffers;
    uint32_t free_slots_mask;
    uint32_t next_sequence;
    bool failed;
    struct router_slot slots[EXO_FS_POOL_SLOTS];
};

static struct router_worker workers[EXOFS_MAX_SHARDS];
static struct router_job jobs[ROUTER_MAX_JOBS];
static struct router_job *waiting_input;
static struct exo_fs_msg request;
static uint32_t worker_count;

#ifdef EXO_BENCH
static struct exo_fs_bench_stats bench_stats;
static exo_task_t bench_owner;
static bool bench_active;

static void bench_observe_jobs(void) {
    if (!bench_active) return;
    uint32_t active = 0, queued = 0;
    for (uint32_t i = 0; i < ROUTER_MAX_JOBS; i++) {
        if (jobs[i].client_cap) {
            active++;
            if (jobs[i].queued) queued++;
        }
    }
    if (active > bench_stats.router_jobs_peak) bench_stats.router_jobs_peak = active;
    if (queued > bench_stats.router_queued_peak) bench_stats.router_queued_peak = queued;
}

static void bench_observe_submission(struct router_worker *worker, uint32_t shard,
                                     const struct router_job *job) {
    if (!bench_active) return;
    uint32_t total = 0;
    for (uint32_t i = 0; i < worker_count; i++) {
        uint32_t mask = ALL_SLOTS_MASK & ~workers[i].free_slots_mask;
        uint32_t used = 0;
        while (mask) {
            mask &= mask - 1;
            used++;
        }
        total += used;
        if (used > bench_stats.worker_slots_peak[i]) bench_stats.worker_slots_peak[i] = used;
        if (job->client_tid == bench_owner) bench_stats.worker_slots_sum[i] += used;
    }
    if (total > bench_stats.worker_slots_total_peak) bench_stats.worker_slots_total_peak = total;
    uint32_t head = __atomic_load_n(&worker->channel->requests.head, __ATOMIC_ACQUIRE);
    uint32_t tail = __atomic_load_n(&worker->channel->requests.tail, __ATOMIC_ACQUIRE);
    uint32_t depth = (tail + 2 * EXO_FS_POOL_SLOTS - head) % (2 * EXO_FS_POOL_SLOTS);
    if (depth <= EXO_FS_POOL_SLOTS && depth > bench_stats.request_ring_observed_peak[shard])
        bench_stats.request_ring_observed_peak[shard] = depth;
    if (job->client_tid == bench_owner) {
        bench_stats.occupancy_samples++;
        bench_stats.worker_slots_total_sum += total;
        bench_stats.request_ring_observed_sum[shard] += depth;
        bench_stats.submissions[shard]++;
    }
}
#endif

static bool attach_drain(struct router_worker *worker, cap_id_t request_cap,
                         bool *returned, int *status) {
    struct exo_ipc_identity identity;
    cap_id_t cap;
    while ((cap = sys_cap_recv_identity(EXO_INVALID_CAP, &identity)) != EXO_INVALID_CAP) {
        cap_id_t req = exo_shared_cap_read(&worker->channel->req_doorbell_cap);
        if (identity.sender != worker->tid || identity.uid != 0) {
            sys_print("[fs_router.elf] ERROR: Unexpected attachment capability.\n");
            sys_cap_revoke(cap);
            return false;
        }
        if (cap == req && !worker->req_doorbell_cap) {
            worker->req_doorbell_cap = cap;
        } else if (cap == request_cap && !*returned) {
            if (sys_cap_bind(cap, USER_SCRATCH_VADDR, CAP_RIGHT_READ) != 0) return false;
            *status = ((const struct exo_fs_msg *)USER_SCRATCH_VADDR)->status;
            if (sys_cap_revoke(cap) != 0) return false;
            *returned = true;
        } else {
            sys_print("[fs_router.elf] ERROR: Invalid attachment capability.\n");
            sys_cap_revoke(cap);
            return false;
        }
    }
    return true;
}

static bool attach_wait(struct router_worker *worker, cap_id_t request_cap,
                        uint32_t progress, bool require_reply,
                        bool *returned, int *status) {
    for (;;) {
        sys_mailbox_take_doorbells();
        if (!attach_drain(worker, request_cap, returned, status) ||
            __atomic_load_n(&worker->channel->failed, __ATOMIC_ACQUIRE) ||
            (*returned && *status != 0) || sys_task_alive(worker->tid) != 1) return false;
        if (worker->req_doorbell_cap &&
            __atomic_load_n(&worker->channel->attach_progress, __ATOMIC_ACQUIRE) >= progress &&
            (!require_reply || *returned)) return true;
        if (sys_mailbox_wait(true) != 0) return false;
    }
}

/* Hand `cap` to the worker. A sender has one message in a mailbox at a time, so the next
 * goes in once the worker has taken the last out, which it does as it attaches. */
static bool hand_over(const struct router_worker *worker, cap_id_t cap, uint16_t rights) {
    uint64_t deadline = exo_deadline_ms(ATTACH_TIMEOUT_MS);
    while (sys_cap_transfer(worker->tid, cap, rights) != 0) {
        if (exo_deadline_passed(deadline) || sys_task_alive(worker->tid) != 1) return false;
        sys_yield();
    }
    return true;
}

static bool attach_ring(struct router_worker *worker, uint32_t shard) {
    cap_id_t shared_ring = EXO_INVALID_CAP;
    cap_id_t shared_resp = EXO_INVALID_CAP;
    cap_id_t shared_frames[EXO_FS_POOL_SLOTS] = {0};
    cap_id_t request_cap = EXO_INVALID_CAP;
    cap_id_t reply_cap = EXO_INVALID_CAP;
    bool returned = false, ok = false;
    int status = -1;

    worker->buffers = USER_FS_POOL_VADDR + (uint64_t)shard * EXO_FS_POOL_SLOTS * ARCH_PAGE_SIZE;
    worker->channel_cap = sys_cap_mint_frame(CAP_RIGHT_ALL);
    worker->resp_doorbell_cap = sys_mailbox_create_doorbell();
    uint64_t channel_addr = USER_FS_RING_VADDR + (uint64_t)shard * ARCH_PAGE_SIZE;
    if (!worker->channel_cap || !worker->resp_doorbell_cap ||
        sys_cap_bind(worker->channel_cap, channel_addr, CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0)
        goto done;
    worker->channel = (struct exo_fs_pool_channel *)(uintptr_t)channel_addr;
    exo_memset(worker->channel, 0, sizeof(*worker->channel));
    shared_ring = sys_cap_dup(worker->channel_cap, sys_getpid(),
                              CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_GRANT);
    shared_resp = sys_cap_dup(worker->resp_doorbell_cap, sys_getpid(),
                              CAP_RIGHT_WRITE | CAP_RIGHT_GRANT);
    if (!shared_ring || !shared_resp) goto done;
    worker->channel->resp_doorbell_cap = shared_resp;
    for (uint32_t i = 0; i < EXO_FS_POOL_SLOTS; i++) {
        worker->frames[i] = sys_cap_mint_frame(CAP_RIGHT_ALL);
        if (!worker->frames[i] ||
            sys_cap_bind(worker->frames[i], worker->buffers + (uint64_t)i * ARCH_PAGE_SIZE,
                         CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0) goto done;
        shared_frames[i] = sys_cap_dup(worker->frames[i], sys_getpid(),
                                       CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_GRANT);
        if (!shared_frames[i]) goto done;
        worker->channel->frame_caps[i] = shared_frames[i];
    }
    request_cap = sys_cap_mint_frame(CAP_RIGHT_ALL);
    reply_cap = sys_cap_mint_reply();
    if (!request_cap || !reply_cap ||
        sys_cap_bind(request_cap, USER_SCRATCH_VADDR, CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0 ||
        sys_cap_grant(reply_cap, worker->tid, CAP_RIGHT_WRITE) != 0) goto done;
    struct exo_fs_msg *packet = (struct exo_fs_msg *)USER_SCRATCH_VADDR;
    exo_memset(packet, 0, sizeof(*packet));
    packet->reply_cap = reply_cap;
    packet->op = FS_OP_ATTACH_ROUTER;
    packet->ring_cap = shared_ring;
    packet->status = -1;
    if (sys_cap_unbind(request_cap) != 0 ||
        !hand_over(worker, request_cap, CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_GRANT))
        goto done;
    if (!hand_over(worker, shared_ring, CAP_RIGHT_READ | CAP_RIGHT_WRITE)) goto done;
    shared_ring = EXO_INVALID_CAP;
    if (!hand_over(worker, shared_resp, CAP_RIGHT_WRITE)) goto done;
    shared_resp = EXO_INVALID_CAP;
    if (!attach_wait(worker, request_cap, 0, false, &returned, &status)) goto done;
    for (uint32_t i = 0; i < EXO_FS_POOL_SLOTS; i++) {
        if (!hand_over(worker, shared_frames[i], CAP_RIGHT_READ | CAP_RIGHT_WRITE)) goto done;
        shared_frames[i] = EXO_INVALID_CAP;
        if (!attach_wait(worker, request_cap, i + 1, false, &returned, &status)) goto done;
    }
    if (!attach_wait(worker, request_cap, EXO_FS_POOL_SLOTS, true, &returned, &status)) goto done;
    worker->free_slots_mask = ALL_SLOTS_MASK;
    worker->next_sequence = 1;
    ok = true;
done:
    if (!returned && request_cap) sys_cap_revoke(request_cap);
    if (reply_cap) sys_cap_revoke(reply_cap);
    if (shared_ring) sys_cap_revoke(shared_ring);
    if (shared_resp) sys_cap_revoke(shared_resp);
    for (uint32_t i = 0; i < EXO_FS_POOL_SLOTS; i++)
        if (shared_frames[i]) sys_cap_revoke(shared_frames[i]);
    return ok;
}

static void discard_job(struct router_job *job) {
    for (uint32_t w = 0; w < worker_count; w++) {
        for (uint32_t i = 0; i < EXO_FS_POOL_SLOTS; i++) {
            if (workers[w].slots[i].job == job) workers[w].slots[i].job = NULL;
        }
    }
    if (waiting_input == job) waiting_input = NULL;
    if (job->reply_cap) sys_cap_revoke(job->reply_cap);
    if (job->client_cap) sys_cap_revoke(job->client_cap);
    *job = (struct router_job){0};
}

static bool reply_job(struct router_job *job) {
    if (sys_task_alive(job->client_tid) != 1) {
        discard_job(job);
        return true;
    }
    int64_t rc = sys_cap_reply(job->reply_cap, job->client_cap,
                               CAP_RIGHT_READ | CAP_RIGHT_WRITE);
    if (rc == -11) return false;
    if (rc != 0) {
        /* The client's doing either way, and the client's loss: its reply capability is
         * gone, or it gave its frame without the right to pass it on, so that the answer
         * cannot go back. The router used to exit here, and any program could end it. */
        if (sys_cap_reply_validate(job->reply_cap, job->client_tid) != 0)
            job->reply_cap = EXO_INVALID_CAP;
        else
            sys_print("[fs_router.elf] ERROR: A client's frame cannot be handed back; request dropped.\n");
        discard_job(job);
        return true;
    }
    *job = (struct router_job){0};
    return true;
}

static void finish_job(struct router_job *job, int status, uint32_t size, uint32_t total,
                       const uint8_t *data) {
    if (sys_task_alive(job->client_tid) != 1) {
        discard_job(job);
        return;
    }
    for (uint32_t w = 0; w < worker_count; w++) {
        for (uint32_t i = 0; i < EXO_FS_POOL_SLOTS; i++) {
            if (workers[w].slots[i].job == job) workers[w].slots[i].job = NULL;
        }
    }
    if (sys_cap_bind(job->client_cap, USER_IPC_VADDR, CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0) {
        sys_print("[fs_router.elf] ERROR: Could not map client reply.\n");
        sys_exit(1);
    }
    struct exo_fs_msg *client = (struct exo_fs_msg *)USER_IPC_VADDR;
    client->seq = job->seq;
    client->op = job->op;
    client->status = status;
    client->size = size;
    client->total_size = total;
    client->trusted_principal = job->uid;
    client->trusted_group = job->gid;
    exo_memcpy(client->name, job->name, sizeof(client->name));
    if (data && size) exo_memcpy(client->data, data, size);
    if (sys_cap_unbind(job->client_cap) != 0) {
        sys_print("[fs_router.elf] ERROR: Could not deliver client reply.\n");
        sys_exit(1);
    }
    if (waiting_input == job) waiting_input = NULL;
    job->queued = false;
    job->reply_ready = true;
    reply_job(job);
}

static void fail_worker(struct router_worker *worker) {
    if (worker->failed) return;
    worker->failed = true;
    sys_print("[fs_router.elf] ERROR: Filesystem worker unavailable.\n");
    for (uint32_t i = 0; i < EXO_FS_POOL_SLOTS; i++) {
        struct router_job *job = worker->slots[i].job;
        worker->slots[i].job = NULL;
        worker->slots[i].sequence = 0;
        if (job) finish_job(job, FS_ERR_PIPE, 0, 0, NULL);
    }
}

static bool submit_shard(struct router_job *job, uint32_t shard) {
    struct router_worker *worker = &workers[shard];
    if (worker->failed) {
        finish_job(job, FS_ERR_PIPE, 0, 0, NULL);
        return true;
    }
    if (!worker->free_slots_mask) return false;
    uint32_t slot = (uint32_t)__builtin_ctz(worker->free_slots_mask);
    worker->free_slots_mask &= ~(1U << slot);
    uint32_t sequence = worker->next_sequence++;
    if (!worker->next_sequence) worker->next_sequence = 1;
    worker->slots[slot] = (struct router_slot){job, sequence};
    struct exo_fs_desc desc = {
        .sequence = sequence, .op = job->op, .status = -1,
        .length = job->size, .offset = job->offset,
        .trusted_principal = job->uid, .trusted_group = job->gid,
    };
    exo_memcpy(desc.name, job->name, sizeof(job->name));
    if (exo_fs_op_writes(job->op) && job->size)
        exo_memcpy((void *)(uintptr_t)(worker->buffers + (uint64_t)slot * ARCH_PAGE_SIZE),
                   request.data, job->size);
    exo_memcpy(&worker->channel->slots[slot], &desc, sizeof(desc));
    job->submitted_mask |= 1U << shard;
    job->queued = job->submitted_mask != job->needed_mask;
    if (waiting_input == job) waiting_input = NULL;
    if (exo_fs_pool_push(&worker->channel->requests, slot) != EXO_FS_RING_OK) {
        fail_worker(worker);
    } else {
#ifdef EXO_BENCH
        bench_observe_submission(worker, shard, job);
#endif
        if (__atomic_exchange_n(&worker->channel->worker_armed, 0, __ATOMIC_SEQ_CST) &&
            sys_mailbox_ring(worker->req_doorbell_cap) != 0)
            fail_worker(worker);
    }
    return true;
}

static bool submit_job(struct router_job *job) {
    bool did_work = false;
    uint32_t outstanding = job->needed_mask & ~job->submitted_mask;
    for (uint32_t shard = 0; shard < worker_count; shard++) {
        if (!(outstanding & (1U << shard))) continue;
        if (submit_shard(job, shard)) {
            did_work = true;
            if (!job->client_cap || !job->queued) break;
        }
    }
    return did_work;
}

static void complete_slot(struct router_worker *worker, uint32_t slot) {
    if (slot >= EXO_FS_POOL_SLOTS || !worker->slots[slot].sequence) {
        fail_worker(worker);
        return;
    }
    struct exo_fs_desc desc;
    exo_memcpy(&desc, &worker->channel->slots[slot], sizeof(desc));
    struct router_job *job = worker->slots[slot].job;
    if (desc.sequence != worker->slots[slot].sequence || desc.length > FS_MAX_CHUNK) {
        fail_worker(worker);
        return;
    }
    worker->slots[slot].job = NULL;
    worker->slots[slot].sequence = 0;
    worker->free_slots_mask |= 1U << slot;
    if (!job) return;
    const uint8_t *data = (const uint8_t *)(uintptr_t)(worker->buffers + (uint64_t)slot * ARCH_PAGE_SIZE);
    if (job->op == FS_OP_LS && desc.status == 0) {
        if (desc.length > FS_MAX_CHUNK - job->listing_size ||
            desc.length % sizeof(struct exo_fs_dir_entry) != 0) {
            finish_job(job, -1, 0, 0, NULL);
            return;
        }
        if (sys_task_alive(job->client_tid) != 1) {
            discard_job(job);
            return;
        }
        if (sys_cap_bind(job->client_cap, USER_IPC_VADDR, CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0) {
            sys_print("[fs_router.elf] ERROR: Could not map listing.\n");
            sys_exit(1);
        }
        struct exo_fs_msg *client = (struct exo_fs_msg *)USER_IPC_VADDR;
        exo_memcpy(client->data + job->listing_size, data, desc.length);
        if (sys_cap_unbind(job->client_cap) != 0) sys_exit(1);
        job->listing_size += desc.length;
        uint32_t shard = (uint32_t)(worker - workers);
        job->remaining_mask &= ~(1U << shard);
        if (job->remaining_mask) return;
        finish_job(job, 0, job->listing_size, 0, NULL);
    } else {
        finish_job(job, desc.status, desc.length, desc.total_size,
                   desc.status == 0 && job->op == FS_OP_READ ? data : NULL);
    }
#ifdef EXO_ROUTER_TEST
    sys_print("[fs_router.elf] Routed request.\n");
#endif
}

static bool drain_worker(struct router_worker *worker) {
    if (worker->failed) return false;
    if (sys_task_alive(worker->tid) != 1 ||
        __atomic_load_n(&worker->channel->failed, __ATOMIC_ACQUIRE)) {
        fail_worker(worker);
        return true;
    }
    bool did_work = false;
    for (;;) {
        uint32_t slot;
        enum exo_fs_ring_result result = exo_fs_pool_pop(&worker->channel->replies, &slot);
        if (result == EXO_FS_RING_EMPTY) break;
        if (result != EXO_FS_RING_OK) {
            fail_worker(worker);
            return true;
        }
        complete_slot(worker, slot);
        did_work = true;
        if (worker->failed) break;
    }
    return did_work;
}

static void accept_client(cap_id_t cap, const struct exo_ipc_identity *identity) {
    if (sys_cap_bind(cap, USER_IPC_VADDR, CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0) {
        sys_print("[fs_router.elf] ERROR: Invalid client request capability.\n");
        sys_cap_revoke(cap);
        return;
    }
    exo_memcpy(&request, (const void *)USER_IPC_VADDR, sizeof(request));
    if (sys_cap_unbind(cap) != 0) sys_exit(1);
    if (sys_cap_reply_validate(request.reply_cap, identity->sender) != 0) {
        sys_print("[fs_router.elf] ERROR: Invalid client reply capability.\n");
        sys_cap_revoke(cap);
        return;
    }
    struct router_job *job = NULL;
    for (uint32_t i = 0; i < ROUTER_MAX_JOBS; i++) {
        if (!jobs[i].client_cap) {
            job = &jobs[i];
            break;
        }
    }
    if (!job) {
        sys_print("[fs_router.elf] ERROR: Request bookkeeping exhausted.\n");
        sys_exit(1);
    }
    *job = (struct router_job){
        .client_cap = cap, .reply_cap = request.reply_cap, .client_tid = identity->sender,
        .op = request.op, .offset = request.offset, .size = request.size,
        .seq = request.seq, .uid = identity->uid, .gid = identity->gid, .queued = true,
    };
    exo_memcpy(job->name, request.name, sizeof(job->name));
    job->name[EXOFS_MAX_NAME - 1] = '\0';
#ifdef EXO_BENCH
    if (job->op == FS_OP_BENCH_RESET) {
        bench_stats = (struct exo_fs_bench_stats){.shards = worker_count};
        bench_owner = identity->sender;
        bench_active = true;
        finish_job(job, 0, 0, 0, NULL);
        return;
    }
    if (job->op == FS_OP_BENCH_SNAPSHOT && bench_active && identity->sender == bench_owner) {
        bench_active = false;
        finish_job(job, 0, sizeof(bench_stats), 0, (const uint8_t *)&bench_stats);
        return;
    }
#endif
    if (((job->op < FS_OP_LS || job->op > FS_OP_RM) && job->op != FS_OP_WRITE_END) || job->size > FS_MAX_CHUNK ||
        (job->op != FS_OP_LS && !exofs_route_shard(job->name, worker_count, &job->shard))) {
        finish_job(job, -1, 0, 0, NULL);
        return;
    }
    job->needed_mask = job->op == FS_OP_LS ? (1U << worker_count) - 1U : 1U << job->shard;
    job->remaining_mask = job->needed_mask;
    waiting_input = exo_fs_op_writes(job->op) && job->size ? job : NULL;
    submit_job(job);
#ifdef EXO_BENCH
    bench_observe_jobs();
#endif
}

static void router_main(void) {
    cap_id_t boot_cap = EXO_INVALID_CAP;
    while ((boot_cap = sys_cap_recv()) == EXO_INVALID_CAP) sys_yield();
    if (sys_cap_bind(boot_cap, USER_SCRATCH_VADDR, CAP_RIGHT_READ) != 0) {
        sys_print("[fs_router.elf] ERROR: Invalid bootstrap frame.\n");
        sys_exit(1);
    }
    const uint64_t *boot_info = (const uint64_t *)USER_SCRATCH_VADDR;
    exo_task_t ns_tid = (exo_task_t)boot_info[0];
    worker_count = boot_info[4] ? (uint32_t)boot_info[4] : 1;
    sys_cap_revoke(boot_cap);
    if (!worker_count || worker_count > EXOFS_MAX_SHARDS) sys_exit(1);
    for (uint32_t i = 0; i < worker_count; i++) {
        char name[] = "fs_worker_0";
        name[10] = (char)('0' + i);
        workers[i].tid = exo_ns_lookup(ns_tid, USER_SCRATCH_VADDR,
                                       worker_count > 1 ? name : "exofs");
        if (!workers[i].tid || !attach_ring(&workers[i], i)) {
            sys_print("[fs_router.elf] ERROR: Could not attach filesystem ring.\n");
            sys_exit(1);
        }
    }
    if (exo_ns_register(ns_tid, USER_SCRATCH_VADDR, "exofs-router", sys_getpid()) != 0) {
        sys_print("[fs_router.elf] ERROR: Router registration failed.\n");
        sys_exit(1);
    }
    sys_print("[fs_router.elf] Router ready; filesystem ring attached.\n");

    for (;;) {
        sys_mailbox_take_doorbells();
        bool did_work = false;
        for (uint32_t i = 0; i < worker_count; i++)
            if (drain_worker(&workers[i])) did_work = true;
        for (uint32_t i = 0; i < ROUTER_MAX_JOBS; i++) {
            if (jobs[i].client_cap && jobs[i].queued && submit_job(&jobs[i])) did_work = true;
            if (jobs[i].client_cap && jobs[i].reply_ready && reply_job(&jobs[i])) did_work = true;
        }
        bool have_job = false;
        for (uint32_t i = 0; i < ROUTER_MAX_JOBS; i++) {
            if (!jobs[i].client_cap) {
                have_job = true;
                break;
            }
        }
        bool can_receive = !waiting_input && have_job;
        if (can_receive) {
            struct exo_ipc_identity identity;
            cap_id_t client_cap = sys_cap_recv_identity(EXO_INVALID_CAP, &identity);
            if (client_cap != EXO_INVALID_CAP) {
                accept_client(client_cap, &identity);
                did_work = true;
            }
        }
        if (!did_work && sys_mailbox_wait(can_receive) != 0) {
            sys_print("[fs_router.elf] ERROR: Mailbox wait failed.\n");
            sys_exit(1);
        }
    }
}

__attribute__((section(".text.entry"), noreturn, no_stack_protector))
void _start(void) {
    exo_user_init_canary();
#ifdef EXO_BENCH
    if (!exo_bench_pin(0, false)) {
        sys_print("[fs_router.elf] ERROR: Benchmark CPU pin failed.\n");
        sys_exit(1);
    }
#endif
    router_main();
    sys_exit(0);
}
