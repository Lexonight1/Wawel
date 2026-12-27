/* Host harness for the fs worker (fs_server.c): an in-memory ExoFS disk, fake
 * syscalls, and helpers to hand the worker requests and complete its async I/O by
 * hand. Include it once in a test; it includes fs_server.c itself. */
#ifndef FS_SERVER_HOST_H
#define FS_SERVER_HOST_H

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../ports/outbound/exo_config.h"
#include "../adapters/user/sdk/exo_user.h"

/* The fakes replace these syscalls everywhere below, including inside the SDK's own
 * inline helpers (exofs_load_directory_shard reads the disk itself), so they are
 * declared and substituted before the rest of the SDK is included. */
static int64_t fake_disk_read(cap_id_t cap, uint32_t lba, uint8_t count, void *buf);
static int64_t fake_disk_write(cap_id_t cap, uint32_t lba, uint8_t count, const void *buf);
static int64_t fake_block_submit(cap_id_t cap, const struct user_block_req *request);
static cap_id_t fake_mint_frame(uint16_t rights);
static int64_t fake_bind(cap_id_t cap, uint64_t address, uint16_t rights);
static int64_t fake_revoke(cap_id_t cap);
static int64_t fake_ring(cap_id_t cap);
static int64_t fake_print(const char *text);
static int64_t fake_alive(exo_task_t tid);
static __attribute__((noreturn)) void fake_exit(uint64_t code);
#define sys_disk_read fake_disk_read
#define sys_disk_write fake_disk_write
#define sys_block_submit fake_block_submit
#define sys_cap_mint_frame fake_mint_frame
#define sys_cap_bind fake_bind
#define sys_cap_revoke fake_revoke
#define sys_mailbox_ring fake_ring
#define sys_print fake_print
#define sys_task_alive fake_alive
#define sys_exit fake_exit
#include "../adapters/user/sdk/exo_fs.h"
#include "../adapters/user/sdk/exo_fs_ring.h"

static uint8_t disk[EXOFS_SECTORS * SECTOR_SIZE];
static _Alignas(4096) uint8_t fs_buf[4 * ARCH_PAGE_SIZE];
static _Alignas(4096) uint8_t pool[EXO_FS_POOL_SLOTS][ARCH_PAGE_SIZE];
static struct user_block_req submitted[EXO_FS_POOL_SLOTS];
static bool outstanding[EXO_FS_POOL_SLOTS];
static bool fail_sync_write;
static uint32_t last_sync_write_lba; /* where the worker's last blocking write went: a table's, after a write's data */
static uint64_t power_budget = UINT64_MAX; /* sector writes left before power fails */
static bool power_lost;
static bool tear_on_power_loss;

static uint8_t *sectors(uint64_t lba, uint32_t count) {
    assert(lba >= EXOFS_BASE_LBA && count <= EXOFS_END_LBA - lba);
    return disk + (lba - EXOFS_BASE_LBA) * SECTOR_SIZE;
}

/* Every write to the fake disk goes through here, one sector at a time. Power fails
 * when the budget runs out: later sectors are not written, and with tear_on_power_loss
 * the sector being written keeps its second half (SQLite's model of a torn sector:
 * one end new, the other old). */
static bool disk_write(uint64_t lba, uint32_t count, const void *data) {
    for (uint32_t i = 0; i < count; i++) {
        if (power_lost) return false;
        uint8_t *target = sectors(lba + i, 1);
        const uint8_t *source = (const uint8_t *)data + (size_t)i * SECTOR_SIZE;
        if (power_budget == 0) {
            power_lost = true;
            if (tear_on_power_loss) memcpy(target, source, SECTOR_SIZE / 2);
            return false;
        }
        power_budget--;
        memcpy(target, source, SECTOR_SIZE);
    }
    return true;
}

static int64_t fake_disk_read(cap_id_t cap, uint32_t lba, uint8_t count, void *buf) {
    (void)cap;
    memcpy(buf, sectors(lba, count), (size_t)count * SECTOR_SIZE);
    return 0;
}
static int64_t fake_disk_write(cap_id_t cap, uint32_t lba, uint8_t count, const void *buf) {
    (void)cap;
    last_sync_write_lba = lba;
    return fail_sync_write || !disk_write(lba, count, buf) ? EXO_DISK_EIO : 0;
}
static int64_t fake_block_submit(cap_id_t cap, const struct user_block_req *request) {
    (void)cap;
    assert(request->caller_tag < EXO_FS_POOL_SLOTS && !outstanding[request->caller_tag]);
    submitted[request->caller_tag] = *request;
    outstanding[request->caller_tag] = true;
    return 0;
}
static cap_id_t fake_mint_frame(uint16_t rights) { (void)rights; return 100; }
static int64_t fake_bind(cap_id_t cap, uint64_t address, uint16_t rights) {
    (void)cap; (void)address; (void)rights; return 0;
}
static int64_t fake_revoke(cap_id_t cap) { (void)cap; return 0; }
static int64_t fake_ring(cap_id_t cap) { (void)cap; return 0; }
static int64_t fake_print(const char *text) { (void)text; return 0; }
static int64_t fake_alive(exo_task_t tid) { (void)tid; return 1; }
static __attribute__((noreturn)) void fake_exit(uint64_t code) { (void)code; abort(); }

#undef USER_FS_BUF_VADDR
#define USER_FS_BUF_VADDR ((uint64_t)(uintptr_t)fs_buf)
#undef USER_FS_POOL_VADDR
#define USER_FS_POOL_VADDR ((uint64_t)(uintptr_t)pool)
#define _start fs_server_test_start
#include "../adapters/user/apps/fs_server.c"

static struct exo_fs_pool_channel channel;
static struct block_cq cq;
static struct block_cq_producer producer;

/* Hand the worker one routed request, as the router would through slot `slot`. */
static enum routed_result request(uint32_t slot, uint32_t op, const char *name,
                                  const char *data) {
    struct exo_fs_desc desc = {.sequence = 1, .op = op, .status = -1,
                               .length = data ? (uint32_t)strlen(data) : 0};
    strcpy(desc.name, name);
    if (data) memcpy(pool[slot], data, desc.length);
    channel.slots[slot] = desc;
    return process_async_slot(slot);
}

/* The same request on a backend without async block I/O: the worker blocks on each write. */
static __attribute__((unused)) bool request_sync(uint32_t slot, uint32_t op, const char *name, const char *data) {
    struct exo_fs_desc desc = {.sequence = 1, .op = op, .status = -1,
                               .length = data ? (uint32_t)strlen(data) : 0};
    strcpy(desc.name, name);
    if (data) memcpy(pool[slot], data, desc.length);
    channel.slots[slot] = desc;
    return process_routed_slot(slot);
}

/* A freshly started worker on the disk as it is now. */
static void start_worker(void) {
    memset(async_work, 0, sizeof(async_work));
    memset(submitted, 0, sizeof(submitted));
    memset(outstanding, 0, sizeof(outstanding));
    memset(&channel, 0, sizeof(channel));
    snapshot_valid = async_write_pending = deferred_slot_valid = false;
    async_count = 0;
    disk_cap = 1;
    resp_doorbell_cap = 2;
    router_channel = &channel;
    block_cq_init(&cq, &producer);
    disk_cq = &cq;
}

static void load_disk(const char *path) {
    FILE *image = fopen(path, "rb");
    assert(image && fread(disk, 1, sizeof(disk), image) == sizeof(disk));
    fclose(image);
}

/* The disk finishes the request in `slot`; the worker then drains its completion queue. */
static void complete(uint32_t slot, int32_t status) {
    assert(outstanding[slot]);
    outstanding[slot] = false;
    const struct user_block_req *req = &submitted[slot];
    uint32_t bytes = req->sector_count * SECTOR_SIZE;
    void *buffer = (void *)(uintptr_t)req->buf_vaddr;
    if (status == 0 && (req->flags & BLOCK_REQ_WRITE)) {
        if (!disk_write(req->lba, req->sector_count, buffer)) status = BLOCK_ASYNC_EIO;
    } else if (status == 0) {
        memcpy(buffer, sectors(req->lba, req->sector_count), bytes);
    }
    assert(block_cq_reserve(&cq, &producer) == BLOCK_CQ_OK);
    assert(block_cq_publish(&cq, &producer, (struct block_cqe){
        .caller_tag = slot, .status = status, .bytes = status == 0 ? bytes : 0,
    }) == BLOCK_CQ_OK);
    assert(drain_block_cq());
}

/* The reply the worker pushed for `slot`; fails if it replied for another slot or not at all. */
static const struct exo_fs_desc *reply(uint32_t slot) {
    uint32_t replied;
    assert(exo_fs_pool_pop(&channel.replies, &replied) == EXO_FS_RING_OK && replied == slot);
    return &channel.slots[slot];
}

static __attribute__((unused)) void no_reply(void) {
    uint32_t replied;
    assert(exo_fs_pool_pop(&channel.replies, &replied) == EXO_FS_RING_EMPTY);
}

/* A file's size as a fresh mount would see it. */
static __attribute__((unused)) uint32_t size_on_disk(const char *name) {
    struct exofs_directory dir;
    assert(read_superblock(&dir));
    int index = find_entry(&dir, name);
    assert(index >= 0);
    return dir.entries[index].byte_size;
}

#endif
