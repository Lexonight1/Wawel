#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include "../adapters/user/sdk/exo_fs.h"
#include "../adapters/user/sdk/exo_fs_ring.h"
#include "../adapters/user/sdk/exo_ns.h"

static struct exo_fs_msg client_frame;
static unsigned replies;
static unsigned doorbells;
static unsigned reply_backpressure;
static bool invalid_reply;
static bool refused_reply;
static unsigned revocations;
static int last_status;

static int64_t fake_alive(exo_task_t tid) { (void)tid; return 1; }
static int64_t fake_bind(cap_id_t cap, uint64_t address, uint16_t rights) {
    (void)cap; (void)address; (void)rights; return 0;
}
static int64_t fake_unbind(cap_id_t cap) { (void)cap; return 0; }
static int64_t fake_revoke(cap_id_t cap) { (void)cap; revocations++; return 0; }
static int64_t fake_validate(cap_id_t cap, exo_task_t target) {
    (void)cap; (void)target; return invalid_reply ? -1 : 0;
}
static int64_t fake_reply(cap_id_t reply, cap_id_t payload, uint16_t rights) {
    (void)reply; (void)payload; (void)rights;
    if (reply_backpressure) {
        reply_backpressure--;
        return -11;
    }
    if (refused_reply) return -1;
    replies++;
    last_status = client_frame.status;
    return 0;
}
static int64_t fake_ring(cap_id_t cap) { (void)cap; doorbells++; return 0; }
static int64_t fake_print(const char *text) { (void)text; return 0; }
static __attribute__((noreturn)) void fake_exit(uint64_t code) { (void)code; abort(); }

#undef USER_IPC_VADDR
#define USER_IPC_VADDR ((uint64_t)(uintptr_t)&client_frame)
#define sys_task_alive fake_alive
#define sys_cap_bind fake_bind
#define sys_cap_unbind fake_unbind
#define sys_cap_revoke fake_revoke
#define sys_cap_reply fake_reply
#define sys_cap_reply_validate fake_validate
#define sys_mailbox_ring fake_ring
#define sys_print fake_print
#define sys_exit fake_exit
#define _start router_test_start
#include "../adapters/user/apps/fs_router.c"

static struct exo_fs_pool_channel channels[2];
static uint8_t buffers[2][EXO_FS_POOL_SLOTS][ARCH_PAGE_SIZE];

static void reset_test(void) {
    memset(workers, 0, sizeof(workers));
    memset(jobs, 0, sizeof(jobs));
    memset(channels, 0, sizeof(channels));
    memset(buffers, 0, sizeof(buffers));
    memset(&client_frame, 0, sizeof(client_frame));
    waiting_input = NULL;
    worker_count = 2;
    replies = doorbells = reply_backpressure = revocations = 0;
    invalid_reply = refused_reply = false;
    for (uint32_t i = 0; i < worker_count; i++) {
        workers[i].channel = &channels[i];
        workers[i].buffers = (uint64_t)(uintptr_t)&buffers[i][0][0];
        workers[i].free_slots_mask = ALL_SLOTS_MASK;
        workers[i].next_sequence = 1;
    }
}

static struct router_job *new_job(uint32_t index, uint32_t op, uint32_t mask) {
    struct router_job *job = &jobs[index];
    *job = (struct router_job){
        .client_cap = index + 1, .reply_cap = index + 101, .client_tid = 1,
        .op = op, .needed_mask = mask, .remaining_mask = mask, .queued = true,
    };
    return job;
}

static void complete(struct router_worker *worker, uint32_t slot, uint32_t length) {
    worker->channel->slots[slot].status = 0;
    worker->channel->slots[slot].length = length;
    complete_slot(worker, slot);
}

int main(void) {
    reset_test();
    channels[0].worker_armed = 1;
    for (uint32_t i = 0; i < EXO_FS_POOL_SLOTS; i++)
        assert(submit_job(new_job(i, FS_OP_READ, 1)));
    assert(doorbells == 1);
    assert(workers[0].free_slots_mask == 0);
    struct router_job *extra = new_job(EXO_FS_POOL_SLOTS, FS_OP_READ, 1);
    assert(!submit_job(extra));
    for (uint32_t i = 0; i < EXO_FS_POOL_SLOTS; i++) complete(&workers[0], i, 0);
    assert(replies == EXO_FS_POOL_SLOTS && workers[0].free_slots_mask == ALL_SLOTS_MASK);
    assert(submit_job(extra));
    complete(&workers[0], 0, 0);
    assert(replies == EXO_FS_POOL_SLOTS + 1);

    reset_test();
    struct router_job *listing = new_job(0, FS_OP_LS, 3);
    assert(submit_job(listing));
    assert(listing->submitted_mask == 3 && listing->remaining_mask == 3);
    struct exo_fs_dir_entry *first = (struct exo_fs_dir_entry *)buffers[0][0];
    struct exo_fs_dir_entry *second = (struct exo_fs_dir_entry *)buffers[1][0];
    memcpy(first->name, "one", 4);
    memcpy(second->name, "two", 4);
    complete(&workers[1], 0, sizeof(*second));
    assert(replies == 0 && listing->remaining_mask == 1);
    complete(&workers[0], 0, sizeof(*first));
    assert(replies == 1 && client_frame.size == 2 * sizeof(*first));
    struct exo_fs_dir_entry *entries = (struct exo_fs_dir_entry *)client_frame.data;
    assert(strcmp(entries[0].name, "two") == 0 && strcmp(entries[1].name, "one") == 0);

    reset_test();
    listing = new_job(0, FS_OP_LS, 3);
    assert(submit_job(listing));
    fail_worker(&workers[0]);
    assert(replies == 1 && last_status == FS_ERR_PIPE);
    assert(workers[1].slots[0].job == NULL && workers[1].slots[0].sequence != 0);
    complete(&workers[1], 0, 0);
    assert(replies == 1 && workers[1].free_slots_mask == ALL_SLOTS_MASK);

    reset_test();
    listing = new_job(0, FS_OP_LS, 3);
    workers[0].failed = true;
    reply_backpressure = 1;
    assert(submit_job(listing));
    assert(listing->reply_ready && !listing->queued);
    assert(workers[1].free_slots_mask == ALL_SLOTS_MASK);
    assert(reply_job(listing));
    assert(replies == 1 && last_status == FS_ERR_PIPE);

    struct exo_ipc_identity peer;
    reset_test();
    struct router_job *backpressured = new_job(0, FS_OP_READ, 1);
    assert(submit_job(backpressured));
    reply_backpressure = 1;
    complete(&workers[0], 0, 0);
    assert(replies == 0 && backpressured->reply_ready);
    assert(reply_job(backpressured));
    assert(replies == 1 && !backpressured->client_cap);

    reset_test();
    workers[0].free_slots_mask = 0;
    client_frame.op = FS_OP_READ;
    strcpy(client_frame.name, "a");
    workers[1].free_slots_mask = 0;
    peer = (struct exo_ipc_identity){.sender = 1, .uid = 1000, .gid = 0};
    accept_client(7, &peer);
    assert(jobs[0].queued && waiting_input == NULL);
    client_frame.op = FS_OP_WRITE;
    client_frame.size = 4;
    accept_client(8, &peer);
    assert(waiting_input == &jobs[1]);

    /* Both kinds of write bring their bytes with them; nothing else does, and what is no
     * operation of a file's is answered at once. */
    for (uint32_t op = 0; op <= FS_OP_WRITE_END + 1; op++) {
        bool writes = op == FS_OP_WRITE || op == FS_OP_WRITE_END;
        reset_test();
        worker_count = 1;
        client_frame.op = op;
        client_frame.reply_cap = 123;
        client_frame.offset = 4096;
        client_frame.size = 5;
        strcpy(client_frame.name, "a");
        memcpy(client_frame.data, "bytes", 5);
        accept_client(7, &peer);
        if ((op >= FS_OP_LS && op <= FS_OP_RM) || op == FS_OP_WRITE_END) {
            assert(replies == 0 && !waiting_input && channels[0].requests.tail == 1);
            assert(channels[0].slots[0].op == op && channels[0].slots[0].offset == 4096 &&
                   channels[0].slots[0].length == 5 && strcmp(channels[0].slots[0].name, "a") == 0);
            assert((memcmp(buffers[0][0], "bytes", 5) == 0) == writes);
        } else {
            assert(replies == 1 && last_status == -1 && channels[0].requests.tail == 0);
        }
    }

    reset_test();
    invalid_reply = true;
    client_frame.reply_cap = 123;
    client_frame.op = FS_OP_READ;
    accept_client(999, &peer);
    assert(revocations == 1 && replies == 0 && !jobs[0].client_cap);

    /* A client gave its frame without the right to pass it on: the answer cannot go
     * back, whatever the router does. The request is dropped, with the reply capability
     * and the frame, and the router goes on (sys_exit() aborts this test). */
    reset_test();
    struct router_job *unanswerable = new_job(0, FS_OP_READ, 1);
    cap_id_t its_reply = unanswerable->reply_cap;
    assert(its_reply && submit_job(unanswerable));
    refused_reply = true;
    complete(&workers[0], 0, 0);
    assert(replies == 0 && revocations == 2 && !unanswerable->client_cap);
    assert(workers[0].free_slots_mask == ALL_SLOTS_MASK);

    /* The same when the reply capability is gone as well: only the frame is left to drop. */
    reset_test();
    unanswerable = new_job(0, FS_OP_READ, 1);
    assert(submit_job(unanswerable));
    refused_reply = invalid_reply = true;
    complete(&workers[0], 0, 0);
    assert(replies == 0 && revocations == 1 && !unanswerable->client_cap);
    return 0;
}
