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

/* The disk from the superblock to the filesystem's end, and how much of it may be other
 * than zero: what an image brought and what was written since. */
static uint8_t disk[(EXOFS_DATA_END_LBA - EXOFS_BASE_LBA) * SECTOR_SIZE];
static size_t disk_used;
static _Alignas(4096) uint8_t pool[EXO_FS_POOL_SLOTS][ARCH_PAGE_SIZE];
static struct user_block_req submitted[EXO_FS_POOL_SLOTS];
static bool outstanding[EXO_FS_POOL_SLOTS];
static int64_t refuse_submit; /* what the kernel answers instead of taking a request */
static bool fail_sync_write, fail_sync_read;
static uint32_t last_sync_write_lba; /* where the worker's last blocking write went: a table's, after a write's data */
static uint64_t power_budget = UINT64_MAX; /* sector writes left before power fails */
static bool power_lost;
static bool tear_on_power_loss;

static uint8_t *sectors(uint64_t lba, uint32_t count) {
    assert(lba >= EXOFS_BASE_LBA && count && count <= EXOFS_DATA_END_LBA - lba);
    return disk + (lba - EXOFS_BASE_LBA) * SECTOR_SIZE;
}

/* Every write to the fake disk goes through here, one sector at a time. Power fails
 * when the budget runs out: later sectors are not written, and with tear_on_power_loss
 * the sector being written keeps its second half (SQLite's model of a torn sector:
 * one end new, the other old). */
static bool disk_write(uint64_t lba, uint32_t count, const void *data) {
    for (uint32_t i = 0; i < count; i++) {
        if (power_lost) return false;
        /* The kernel refuses any other (block_write_allowed()). */
        assert((lba + i < EXOFS_END_LBA) || lba + i >= EXOFS_DATA_LBA);
        uint8_t *target = sectors(lba + i, 1);
        const uint8_t *source = (const uint8_t *)data + (size_t)i * SECTOR_SIZE;
        if ((size_t)(target - disk) + SECTOR_SIZE > disk_used) disk_used = (size_t)(target - disk) + SECTOR_SIZE;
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
    if (fail_sync_read) return EXO_DISK_EIO;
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
    /* As the kernel has it: up to a page, in one page. */
    assert(request->sector_count && request->sector_count <= 8 &&
           request->buf_vaddr % 4096 + request->sector_count * SECTOR_SIZE <= 4096);
    if (refuse_submit) return refuse_submit;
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

#undef USER_FS_POOL_VADDR
#define USER_FS_POOL_VADDR ((uint64_t)(uintptr_t)pool)
#define _start fs_server_test_start
#include "../adapters/user/apps/fs_server.c"

static struct exo_fs_pool_channel channel;
static struct block_cq cq;
static struct block_cq_producer producer;

/* One routed request, as the router would put it into slot `slot`: by `uid`, with `length`
 * bytes of `data` in the slot's page. */
static void fill_slot(uint32_t slot, uint32_t op, const char *name, uint64_t uid, uint32_t offset,
                      const void *data, uint32_t length) {
    struct exo_fs_desc desc = {.sequence = 1, .op = op, .status = -1, .offset = offset, .length = length,
                               .trusted_principal = uid, .trusted_group = uid};
    strcpy(desc.name, name);
    if (length) memcpy(pool[slot], data, length);
    channel.slots[slot] = desc;
}

/* Hand the worker a request with a text, or none. */
static __attribute__((unused)) enum routed_result request(uint32_t slot, uint32_t op, const char *name,
                                                          const char *data) {
    fill_slot(slot, op, name, 0, 0, data, data ? (uint32_t)strlen(data) : 0);
    return process_async_slot(slot);
}

/* A freshly started worker on the disk as it is now. */
static void start_worker(void) {
    memset(async_work, 0, sizeof(async_work));
    memset(submitted, 0, sizeof(submitted));
    memset(outstanding, 0, sizeof(outstanding));
    memset(&channel, 0, sizeof(channel));
    directory_loaded = async_write_pending = deferred_slot_valid = false;
    async_count = 0;
    disk_cap = 1;
    resp_doorbell_cap = 2;
    router_channel = &channel;
    block_cq_init(&cq, &producer);
    disk_cq = &cq;
}

static void load_disk(const char *path) {
    FILE *image = fopen(path, "rb");
    memset(disk, 0, sizeof(disk));
    disk_used = image ? fread(disk, 1, sizeof(disk), image) : 0;
    assert(disk_used == sizeof(disk) || disk_used == EXOFS_SECTORS * SECTOR_SIZE);
    fclose(image);
    while (!disk[disk_used - 1]) disk_used--;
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

/* The filesystem as a fresh mount finds it, whatever the worker holds in memory. */
static struct exofs_directory on_disk;
static bool mount_disk(void) {
    static _Alignas(4096) uint8_t scratch[EXOFS_TABLE_MAX_BYTES];
    return exofs_load_directory_shard(1, scratch, &on_disk, my_shard_id);
}

static __attribute__((unused)) const struct exofs_entry *file_on_disk(const char *name) {
    for (uint32_t i = 0; i < on_disk.file_count; i++)
        if (strcmp(on_disk.entries[i].name, name) == 0) return &on_disk.entries[i];
    return NULL;
}

/* A file's size on the disk; -1 if it is not there. */
static __attribute__((unused)) int64_t size_on_disk(const char *name) {
    assert(mount_disk());
    const struct exofs_entry *file = file_on_disk(name);
    return file ? (int64_t)file->byte_size : -1;
}

/* A file's bytes on the disk, by following its blocks here and not with the format's own
 * functions. `bytes` has room for the whole file. */
static __attribute__((unused)) void read_on_disk(const struct exofs_entry *file, uint8_t *bytes) {
    uint32_t block = (file->start_lba - EXOFS_DATA_LBA) / EXOFS_BLOCK_SECTORS;
    for (uint32_t at = 0; at < file->byte_size; at += EXOFS_BLOCK_BYTES, block = on_disk.map[block]) {
        uint32_t piece = file->byte_size - at < EXOFS_BLOCK_BYTES ? file->byte_size - at : EXOFS_BLOCK_BYTES;
        memcpy(bytes + at, disk + (EXOFS_DATA_LBA - EXOFS_BASE_LBA + (size_t)block * EXOFS_BLOCK_SECTORS) * SECTOR_SIZE, piece);
    }
}

/* What the worker keeps in memory is what the disk holds. */
static __attribute__((unused)) void memory_is_disk(void) {
    assert(mount_disk() && directory_loaded && on_disk.file_count == directory.file_count &&
           on_disk.generation == directory.generation);
    assert(memcmp(on_disk.map, directory.map, sizeof(directory.map)) == 0);
    for (uint32_t i = 0; i < on_disk.file_count; i++) {
        const struct exofs_entry *a = &on_disk.entries[i], *b = &directory.entries[i];
        assert(strcmp(a->name, b->name) == 0 && a->start_lba == b->start_lba && a->byte_size == b->byte_size &&
               a->sector_count == b->sector_count && a->owner_principal == b->owner_principal &&
               a->group_principal == b->group_principal && a->mode == b->mode);
    }
}

#endif
