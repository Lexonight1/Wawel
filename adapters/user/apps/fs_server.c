#include "exo_fs.h"
#include "exo_fs_ring.h"
#include "exo_ns.h"
#include "exo_util.h"
#include "exo_config.h"

static cap_id_t disk_cap = EXO_INVALID_CAP;
static cap_id_t router_ring_cap = EXO_INVALID_CAP;
static struct exo_fs_pool_channel *router_channel;
static cap_id_t router_frames[EXO_FS_POOL_SLOTS];
static cap_id_t req_doorbell_cap;
static cap_id_t resp_doorbell_cap;
static exo_task_t authorized_router;
static cap_id_t pending_direct_cap;
static cap_id_t pending_direct_reply;
static exo_task_t pending_direct_peer;
static struct exo_fs_msg direct_request;
/* The shard's directory, read from the disk once and kept: nobody else writes the shard's
 * tables. It is read again after a table that could not be written, since nobody can say
 * which of the two copies the disk then holds. */
static struct exofs_directory directory;
static bool directory_loaded;
/* A table copy, as it is read and as it is written. */
static _Alignas(ARCH_PAGE_SIZE) uint8_t table[EXOFS_TABLE_MAX_BYTES];
/* A block being put together for the one write there is at a time; while there is none,
 * the sectors of a read that is answered in a message. */
static _Alignas(ARCH_PAGE_SIZE) uint8_t block_buffer[EXOFS_BLOCK_BYTES];
static uint32_t my_shard_id;
static uint32_t my_shard_count = 1;
#ifdef EXO_FS_CRASH_TEST
static exo_task_t crash_test_ns;
#endif

struct fs_work {
    uint32_t op;
    int32_t status;
    uint32_t offset;
    uint32_t size;
    uint32_t total_size;
    char name[EXOFS_MAX_NAME];
    uint8_t *data;
    bool pool_buffer;
};

struct fs_async_work {
    struct fs_work work;
    uint64_t router_generation;
    uint32_t sector_offset;
    uint32_t wanted;
    uint32_t bytes;
    bool active;
};

static struct block_cq *disk_cq;
static struct fs_async_work async_work[EXO_FS_POOL_SLOTS];
_Static_assert(EXO_FS_POOL_SLOTS <= BLOCK_PER_CQ_LIMIT, "worker pipeline exceeds its block quota");
static uint64_t router_generation;
static uint32_t async_count;
static bool async_write_pending;
static bool deferred_slot_valid;
static uint32_t deferred_slot;
#ifdef EXO_FS_ASYNC_PIPELINE_TEST
static bool pipeline_test_waited;
#endif

/* The write in progress: what becomes of the file once the new bytes are on the disk.
 * Until then nothing in the directory says so, but for the entry of a file it makes. */
static struct {
    uint32_t file;    /* its entry */
    bool     created; /* the entry, the directory's last, is new and on no disk yet */
    uint32_t place;   /* which of the file's blocks is written */
    uint32_t block;   /* that block from then on; EXOFS_BLOCK_FREE if the file is only cut */
    uint64_t lba;     /* where block_buffer goes, */
    uint32_t sectors; /* and how much of it */
    uint32_t size;    /* the file's from then on */
} writing;

static void work_from_msg(struct fs_work *work, struct exo_fs_msg *msg) {
    work->op = msg->op;
    work->status = msg->status;
    work->offset = msg->offset;
    work->size = msg->size;
    work->total_size = msg->total_size;
    exo_memcpy(work->name, msg->name, sizeof(work->name));
    work->data = msg->data;
    work->pool_buffer = false;
}

static void work_to_msg(struct exo_fs_msg *msg, const struct fs_work *work) {
    msg->status = work->status;
    msg->size = work->size;
    msg->total_size = work->total_size;
    exo_memcpy(msg->name, work->name, sizeof(work->name));
}

static void detach_router(void) {
    router_generation++;
    deferred_slot_valid = false;
    router_channel = NULL;
    for (uint32_t i = 0; i < EXO_FS_POOL_SLOTS; i++) {
        if (router_frames[i] != EXO_INVALID_CAP) {
            sys_cap_revoke(router_frames[i]);
            router_frames[i] = EXO_INVALID_CAP;
        }
    }
    if (req_doorbell_cap != EXO_INVALID_CAP) sys_cap_revoke(req_doorbell_cap);
    if (resp_doorbell_cap != EXO_INVALID_CAP) sys_cap_revoke(resp_doorbell_cap);
    req_doorbell_cap = resp_doorbell_cap = EXO_INVALID_CAP;
    if (router_ring_cap != EXO_INVALID_CAP) sys_cap_revoke(router_ring_cap);
    router_ring_cap = EXO_INVALID_CAP;
}

static bool receive_router_cap(cap_id_t cap) {
    struct exo_ipc_identity identity;
    for (;;) {
        if (sys_cap_recv_identity(cap, &identity) == cap) {
            if (identity.sender == authorized_router && identity.uid == 0) return true;
            sys_cap_revoke(cap);
            return false;
        }
        if (sys_cap_wait_for(cap, authorized_router) != 0) return false;
    }
}

static bool attach_router(cap_id_t ring_cap) {
    if (ring_cap == EXO_INVALID_CAP || ring_cap == disk_cap || ring_cap == router_ring_cap)
        return false;
    if (!receive_router_cap(ring_cap)) return false;
    if (router_channel || async_count) {
        if (sys_cap_revoke(ring_cap) != 0)
            sys_print("[fs_server.elf] ERROR: Could not reject router channel capability.\n");
        return false;
    }
    if (sys_cap_bind(ring_cap, USER_FS_RING_VADDR, CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0) {
        sys_cap_revoke(ring_cap);
        return false;
    }
    router_ring_cap = ring_cap;
    struct exo_fs_pool_channel *channel = (struct exo_fs_pool_channel *)USER_FS_RING_VADDR;
    if (__atomic_load_n(&channel->requests.head, __ATOMIC_ACQUIRE) != 0 ||
        __atomic_load_n(&channel->requests.tail, __ATOMIC_ACQUIRE) != 0 ||
        __atomic_load_n(&channel->replies.head, __ATOMIC_ACQUIRE) != 0 ||
        __atomic_load_n(&channel->replies.tail, __ATOMIC_ACQUIRE) != 0) {
        goto failed;
    }
    router_channel = channel;
    resp_doorbell_cap = channel->resp_doorbell_cap;
    if (!resp_doorbell_cap || !receive_router_cap(resp_doorbell_cap)) goto failed;
    req_doorbell_cap = sys_mailbox_create_doorbell();
    cap_id_t shared_req = sys_cap_dup(req_doorbell_cap, sys_getpid(),
                                      CAP_RIGHT_WRITE | CAP_RIGHT_GRANT);
    if (!req_doorbell_cap || !shared_req) goto failed;
    exo_shared_cap_name(&channel->req_doorbell_cap, shared_req);
    if (sys_cap_transfer(authorized_router, shared_req, CAP_RIGHT_WRITE) != 0) {
        sys_cap_revoke(shared_req);
        goto failed;
    }
    if (sys_mailbox_ring(resp_doorbell_cap) != 0) goto failed;
    for (uint32_t i = 0; i < EXO_FS_POOL_SLOTS; i++) {
        cap_id_t frame = channel->frame_caps[i];
        if (!frame || frame == ring_cap || frame == resp_doorbell_cap) goto failed;
        for (uint32_t j = 0; j < i; j++) if (router_frames[j] == frame) goto failed;
        if (!receive_router_cap(frame)) goto failed;
        router_frames[i] = frame;
        if (sys_cap_bind(frame, USER_FS_POOL_VADDR + (uint64_t)i * ARCH_PAGE_SIZE,
                         CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0) goto failed;
        __atomic_store_n(&channel->attach_progress, i + 1, __ATOMIC_RELEASE);
        if (sys_mailbox_ring(resp_doorbell_cap) != 0) goto failed;
    }
    return true;
failed:
    if (router_channel) {
        __atomic_store_n(&router_channel->failed, 1, __ATOMIC_RELEASE);
        if (resp_doorbell_cap != EXO_INVALID_CAP) sys_mailbox_ring(resp_doorbell_cap);
    }
    detach_router();
    return false;
}

static bool setup_block_cq(void) {
    cap_id_t frame = sys_cap_mint_frame(CAP_RIGHT_READ | CAP_RIGHT_WRITE);
    cap_id_t doorbell = sys_mailbox_create_doorbell();
    if (!frame || !doorbell ||
        sys_cap_bind(frame, USER_BLOCK_CQ_VADDR, CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0) {
        if (frame) sys_cap_revoke(frame);
        if (doorbell) sys_cap_revoke(doorbell);
        return false;
    }
    int64_t status = sys_block_bind_cq(disk_cap, (void *)USER_BLOCK_CQ_VADDR, doorbell);
    if (status == BLOCK_ASYNC_ENOTSUP) {
        if (sys_cap_revoke(frame) != 0 || sys_cap_revoke(doorbell) != 0) return false;
        return true;
    }
    if (status != 0) {
        sys_cap_revoke(frame);
        sys_cap_revoke(doorbell);
        return false;
    }
    disk_cq = (struct block_cq *)USER_BLOCK_CQ_VADDR;
    return true;
}

static bool load_directory(void) {
    if (directory_loaded) return true;
    directory_loaded = exofs_load_directory_shard(disk_cap, table, &directory, my_shard_id) &&
                       directory.shard_count == my_shard_count;
    return directory_loaded;
}

static int find_entry(const char *name) {
    for (uint32_t i = 0; i < directory.file_count; i++)
        if (exo_streq(directory.entries[i].name, name)) return (int)i;
    return -1;
}

/* Make the directory durable as the shard's next table generation. The new table goes,
 * in one write, over the copy that is not live; the live one is untouched until that
 * write and its cache flush have finished, so a crash leaves one of the two in force. */
static bool commit_directory(void) {
    uint32_t inode_sectors = (uint32_t)directory.bounds.inode_lba_count;
    uint32_t table_sectors = (uint32_t)directory.bounds.table_sectors;
    exo_memset(table, 0, (1 + inode_sectors) * SECTOR_SIZE);
    struct exofs_inode *inodes = (struct exofs_inode *)(void *)(table + SECTOR_SIZE);
    for (uint32_t i = 0; i < directory.file_count; i++) {
        const struct exofs_entry *entry = &directory.entries[i];
        struct exofs_inode *inode = &inodes[i];
        inode->owner_principal = entry->owner_principal;
        inode->group_principal = entry->group_principal;
        inode->size = entry->byte_size;
        inode->start_sector = entry->start_lba;
        inode->sector_count = entry->sector_count;
        inode->flags = EXOFS_INODE_IN_USE;
        inode->mode = entry->mode;
        inode->name_len = (uint16_t)exo_strlen(entry->name);
        exo_memcpy(inode->name, entry->name, inode->name_len);
    }
    exo_memcpy(table + (1 + inode_sectors) * SECTOR_SIZE,
               &directory.map[exofs_lba_block(directory.bounds.data_lba_start)],
               (table_sectors - inode_sectors) * SECTOR_SIZE);
    uint64_t generation = directory.generation + 1;
    exofs_table_seal(table, generation, directory.shard_id, table_sectors);
    if (sys_disk_write(disk_cap, (uint32_t)directory.bounds.copy_lba[generation % EXOFS_TABLE_COPIES],
                       (uint8_t)(1 + table_sectors), table) != 0) {
        directory_loaded = false;
        return false;
    }
    directory.generation = generation;
    return true;
}

/* A block of the shard that no file uses, the first from `from` on and then from the
 * shard's first, so that a file that grows stays in one piece where it can; or
 * EXOFS_BLOCK_FREE. Data is never overwritten in place: new bytes go to a free block
 * (or behind the file's end, plan_write()) and
 * the next table generation points at them, so the live table and the bytes it describes
 * always match. A block freed by one generation is free for the next, because the
 * generation before it can only be in force again if the commit after it never finished. */
static uint32_t free_block(uint32_t from) {
    uint32_t first = exofs_lba_block(directory.bounds.data_lba_start);
    uint32_t end = exofs_lba_block(directory.bounds.data_lba_end);
    for (uint32_t i = first; i < end; i++, from++) {
        if (from < first || from >= end) from = first;
        if (directory.map[from] == EXOFS_BLOCK_FREE) return from;
    }
    return EXOFS_BLOCK_FREE;
}

/* Let go of a file's blocks from its `keep`-th on. */
static void free_blocks(struct exofs_entry *file, uint32_t keep) {
    if (file->sector_count <= keep * EXOFS_BLOCK_SECTORS) return;
    uint32_t block = exofs_file_block(&directory, file, keep);
    if (keep) directory.map[exofs_file_block(&directory, file, keep - 1)] = EXOFS_BLOCK_LAST;
    else file->start_lba = 0;
    while (block != EXOFS_BLOCK_LAST) {
        uint32_t next = directory.map[block];
        directory.map[block] = EXOFS_BLOCK_FREE;
        block = next;
    }
    file->sector_count = keep * EXOFS_BLOCK_SECTORS;
}

static void handle_ls(struct fs_work *pkt, uint64_t uid, uint64_t gid) {
    /* The buffer is a page of the pool or a message's `data`, and both are aligned for an
     * entry (exo_fs.h asserts the second). */
    struct exo_fs_dir_entry *out = (void *)pkt->data;
    uint32_t count = 0;
    for (uint32_t i = 0; i < directory.file_count; i++) {
        const struct exofs_entry *entry = &directory.entries[i];
        if (!exofs_check_access(entry, uid, gid, 4))
            continue;
        exo_memcpy(out[count].name, entry->name, EXOFS_MAX_NAME);
        out[count].start_lba = entry->start_lba;
        out[count].byte_size = entry->byte_size;
        count++;
    }
    pkt->size   = count * (uint32_t)sizeof(struct exo_fs_dir_entry);
    pkt->status = 0;
}

/* Where the bytes a read asks for lie. They are fewer than asked for if the file's next
 * ones lie elsewhere: one request is one piece of the disk. False if there is nothing to
 * read, with the status that says why. */
static bool plan_read(struct fs_work *pkt, uint64_t uid, uint64_t gid, uint32_t *lba,
                      uint32_t *num_secs, uint32_t *sec_off, uint32_t *out_want) {
    int idx = find_entry(pkt->name);
    if (idx < 0) {
        pkt->status = -1;
        return false;
    }
    const struct exofs_entry *file = &directory.entries[idx];
    if (!exofs_check_access(file, uid, gid, 4)) {
        pkt->status = FS_ERR_ACCESS;
        return false;
    }

    uint32_t total = file->byte_size;
    pkt->total_size = total;
    if (pkt->offset >= total) {
        pkt->size   = 0;
        pkt->status = 0;
        return false;
    }

    uint32_t want = total - pkt->offset;
    if (want > FS_MAX_CHUNK) want = FS_MAX_CHUNK;

    *sec_off = pkt->offset % SECTOR_SIZE;
    uint32_t sectors = (*sec_off + want + SECTOR_SIZE - 1) / SECTOR_SIZE;
    *num_secs = exofs_file_run(&directory, file, pkt->offset, sectors, lba);
    if (*num_secs < sectors) want = *num_secs * SECTOR_SIZE - *sec_off;
    *out_want = want;
    return true;
}

static void handle_read(struct fs_work *pkt, uint64_t uid, uint64_t gid) {
    uint32_t lba, num_secs, sec_off, want;
    if (!plan_read(pkt, uid, gid, &lba, &num_secs, &sec_off, &want)) return;
    /* A message has room for the bytes and not for the whole sectors they are in. */
    uint8_t *buffer = pkt->pool_buffer ? pkt->data : block_buffer;
    if (sys_disk_read(disk_cap, lba, (uint8_t)num_secs, buffer) != 0) {
        pkt->status = -1;
        return;
    }
    for (uint32_t i = 0; i < want && (sec_off || buffer != pkt->data); i++)
        pkt->data[i] = buffer[i + sec_off];
    pkt->size = want;
    pkt->status = 0;
}

/* Put an empty file into the directory in memory. False, with the status that says why,
 * if it may not be or there is no room for it. */
static bool add_file(struct fs_work *pkt, uint64_t uid, uint64_t gid) {
    if (uid == EXOFS_NOBODY_PRINCIPAL) {
        pkt->status = FS_ERR_ACCESS;
        return false;
    }
    struct exofs_entry *file = directory.file_count < directory.bounds.inode_idx_count
                               ? exofs_new_entry(&directory, pkt->name) : NULL;
    if (!file) {
        pkt->status = -1;
        return false;
    }
    file->owner_principal = uid;
    file->group_principal = gid;
    file->mode = 0600;
    return true;
}

static void handle_touch(struct fs_work *pkt, uint64_t uid, uint64_t gid) {
    if (directory.readonly) pkt->status = FS_ERR_READONLY;
    else if (add_file(pkt, uid, gid)) pkt->status = commit_directory() ? 0 : -1;
}

/* A write that came to nothing leaves the directory as it was. */
static void drop_write(void) {
    if (writing.created) directory.file_count--;
}

/* The bytes of a write are on the disk: make them the file's, in one commit. */
static bool finish_write(void) {
    struct exofs_entry *file = &directory.entries[writing.file];
    uint32_t blocks = file->sector_count / EXOFS_BLOCK_SECTORS;
    if (writing.block != EXOFS_BLOCK_FREE) {
        uint32_t next = EXOFS_BLOCK_LAST;
        if (writing.place < blocks) {
            uint32_t old = exofs_file_block(&directory, file, writing.place);
            next = directory.map[old];
            directory.map[old] = EXOFS_BLOCK_FREE;
        } else {
            file->sector_count += EXOFS_BLOCK_SECTORS;
        }
        directory.map[writing.block] = (uint16_t)next;
        if (writing.place)
            directory.map[exofs_file_block(&directory, file, writing.place - 1)] = (uint16_t)writing.block;
        else
            file->start_lba = exofs_block_lba(writing.block);
    }
    free_blocks(file, exofs_blocks_for(writing.size));
    file->byte_size = writing.size;
    return commit_directory();
}

/* Check a write, make its file if there is none, and put the block it changes together in
 * block_buffer: what stays of the old one, and the new bytes. False if there is nothing
 * left to do, with the status that says why. Call it only while no write is in flight. */
static bool plan_write(struct fs_work *pkt, uint64_t uid, uint64_t gid) {
    pkt->status = -1;
    if (directory.readonly) {
        pkt->status = FS_ERR_READONLY;
        return false;
    }
    int idx = find_entry(pkt->name);
    if (idx >= 0 && !exofs_check_access(&directory.entries[idx], uid, gid, 2)) {
        pkt->status = FS_ERR_ACCESS;
        return false;
    }
    uint32_t size = idx < 0 ? 0 : directory.entries[idx].byte_size;
    if (pkt->offset > size) return false; /* it would leave bytes nobody wrote */

    uint32_t within = pkt->offset % EXOFS_BLOCK_BYTES;
    uint32_t take = pkt->size < EXOFS_BLOCK_BYTES - within ? pkt->size : EXOFS_BLOCK_BYTES - within;
    bool ends = pkt->op == FS_OP_WRITE_END;
    writing.size = ends || pkt->offset + take > size ? pkt->offset + take : size;
    pkt->size = take;
    pkt->total_size = writing.size;
    if (!take && idx >= 0 && writing.size == size) {
        pkt->status = 0;
        return false;
    }

    writing.created = idx < 0;
    if (writing.created) {
        if (!add_file(pkt, uid, gid)) return false;
        idx = (int)directory.file_count - 1;
    }
    writing.file = (uint32_t)idx;
    writing.place = pkt->offset / EXOFS_BLOCK_BYTES;
    writing.block = EXOFS_BLOCK_FREE;
    writing.sectors = 0;
    if (!take) return true;

    const struct exofs_entry *file = &directory.entries[idx];
    uint32_t start = pkt->offset - within;
    if (within && pkt->offset == size && size % SECTOR_SIZE == 0) {
        /* The sectors behind the end hold nothing of the file, whatever the table on the
         * disk says of it, so they are written where they are. Without this a file written
         * from its beginning to its end, a message at a time, would lie in pieces: most
         * blocks are written twice, and the second time they would move. */
        writing.block = exofs_file_block(&directory, file, writing.place);
        start = pkt->offset;
        within = 0;
    } else {
        writing.block = free_block(writing.place ? exofs_file_block(&directory, file, writing.place - 1) + 1 : 0);
    }
    writing.lba = exofs_block_lba(writing.block) + start % EXOFS_BLOCK_BYTES / SECTOR_SIZE;
    /* What the file has from there to the block's end now, and will have. */
    uint32_t had = size - start < EXOFS_BLOCK_BYTES ? size - start : EXOFS_BLOCK_BYTES;
    uint32_t has = writing.size - start < EXOFS_BLOCK_BYTES ? writing.size - start : EXOFS_BLOCK_BYTES;
    uint32_t keep = has > within + take ? has : within; /* of the old bytes: none behind the new ones, or all */
    if (writing.block == EXOFS_BLOCK_FREE ||
        (keep && sys_disk_read(disk_cap, exofs_block_lba(exofs_file_block(&directory, file, writing.place)),
                               (uint8_t)((had + SECTOR_SIZE - 1) / SECTOR_SIZE), block_buffer) != 0)) {
        drop_write();
        return false;
    }
    exo_memset(block_buffer + keep, 0, EXOFS_BLOCK_BYTES - keep);
    exo_memcpy(block_buffer + within, pkt->data, take);
    writing.sectors = (has + SECTOR_SIZE - 1) / SECTOR_SIZE;
    return true;
}

static void handle_write(struct fs_work *pkt, uint64_t uid, uint64_t gid) {
    if (!plan_write(pkt, uid, gid)) return;
    if (writing.sectors && sys_disk_write(disk_cap, writing.lba, (uint8_t)writing.sectors, block_buffer) != 0) {
        drop_write();
        return;
    }
    pkt->status = finish_write() ? 0 : -1;
}

static void handle_rm(struct fs_work *pkt, uint64_t uid, uint64_t gid) {
    if (directory.readonly) {
        pkt->status = FS_ERR_READONLY;
        return;
    }
    int found = find_entry(pkt->name);
    if (found < 0) {
        pkt->status = -1;
        return;
    }
    if (!exofs_check_access(&directory.entries[found], uid, gid, 2)) {
        pkt->status = FS_ERR_ACCESS;
        return;
    }

    free_blocks(&directory.entries[found], 0);
    for (uint32_t i = (uint32_t)found; i + 1 < directory.file_count; i++)
        directory.entries[i] = directory.entries[i + 1];
    directory.file_count--;
    pkt->status = commit_directory() ? 0 : -1;
}

static bool check_route(struct fs_work *pkt) {
    pkt->name[EXOFS_MAX_NAME - 1] = '\0';
    uint32_t target;
    if (pkt->op != FS_OP_LS && my_shard_count > 1 &&
        (!exofs_route_shard(pkt->name, my_shard_count, &target) || target != my_shard_id)) {
        pkt->status = -22;
        return false;
    }
    return true;
}

/* One request from its beginning to its end, which may block: only while nothing is in flight. */
static void handle_operation(struct fs_work *pkt, uint64_t uid, uint64_t gid) {
    pkt->status = -1;
    if (!check_route(pkt) || !load_directory()) return;
    switch (pkt->op) {
    case FS_OP_LS:    handle_ls(pkt, uid, gid);    break;
    case FS_OP_READ:  handle_read(pkt, uid, gid);  break;
    case FS_OP_TOUCH: handle_touch(pkt, uid, gid); break;
    case FS_OP_WRITE:
    case FS_OP_WRITE_END: handle_write(pkt, uid, gid); break;
    case FS_OP_RM:    handle_rm(pkt, uid, gid);    break;
    default:          pkt->status = -1;  break;
    }
}

static void fail_router(void) {
    if (router_channel) __atomic_store_n(&router_channel->failed, 1, __ATOMIC_RELEASE);
    if (resp_doorbell_cap != EXO_INVALID_CAP) sys_mailbox_ring(resp_doorbell_cap);
    detach_router();
}

static bool reply_routed_slot(uint32_t slot, const struct fs_work *work) {
    router_channel->slots[slot].status = work->status;
    router_channel->slots[slot].length = work->size;
    router_channel->slots[slot].total_size = work->total_size;
    return exo_fs_pool_push(&router_channel->replies, slot) == EXO_FS_RING_OK &&
           sys_mailbox_ring(resp_doorbell_cap) == 0;
}

static void routed_crash_test(uint32_t op, const char *name) {
#ifdef EXO_FS_CRASH_TEST
    if (op == FS_OP_READ && exo_streq(name, "readme.txt")) {
        if (exo_ns_register(crash_test_ns, USER_SCRATCH_VADDR, "crash-inflight",
                            sys_getpid()) != 0) sys_exit(1);
        for (;;) sys_yield();
    }
#else
    (void)op;
    (void)name;
#endif
}

static bool process_routed_slot(uint32_t slot) {
    if (slot >= EXO_FS_POOL_SLOTS) return false;
    struct exo_fs_desc desc;
    exo_memcpy(&desc, &router_channel->slots[slot], sizeof(desc));
    struct fs_work work = {
        .op = desc.op, .status = -1, .size = desc.length,
        .offset = (uint32_t)desc.offset, .total_size = desc.total_size,
        .data = (uint8_t *)(uintptr_t)(USER_FS_POOL_VADDR + (uint64_t)slot * ARCH_PAGE_SIZE),
        .pool_buffer = true,
    };
    exo_memcpy(work.name, desc.name, sizeof(work.name));
    work.name[EXOFS_MAX_NAME - 1] = '\0';
    routed_crash_test(desc.op, work.name);
    if (desc.offset <= UINT32_MAX && desc.length <= FS_MAX_CHUNK)
        handle_operation(&work, desc.trusted_principal, desc.trusted_group);
    return reply_routed_slot(slot, &work);
}

enum routed_result {
    ROUTED_DONE,
    ROUTED_DEFER,
    ROUTED_INVALID,
};

/* True if an in-flight request conflicts on this file: any request conflicts with a
 * write, and a read conflicts only with the in-flight write. */
static bool file_busy(const char *name, bool is_write) {
    for (uint32_t i = 0; i < EXO_FS_POOL_SLOTS; i++) {
        const struct fs_async_work *other = &async_work[i];
        if (other->active && (is_write || exo_fs_op_writes(other->work.op)) &&
            exo_streq(other->work.name, name)) return true;
    }
    return false;
}

static enum routed_result process_async_slot(uint32_t slot) {
    if (slot >= EXO_FS_POOL_SLOTS || async_work[slot].active) return ROUTED_INVALID;
    struct exo_fs_desc desc;
    exo_memcpy(&desc, &router_channel->slots[slot], sizeof(desc));
    bool is_write = exo_fs_op_writes(desc.op);
    if (desc.op != FS_OP_READ && !is_write) {
        /* Blocking operations that change or list metadata run alone. */
        if (async_count) return ROUTED_DEFER;
        return process_routed_slot(slot) ? ROUTED_DONE : ROUTED_INVALID;
    }

    struct fs_work work = {
        .op = desc.op, .status = -1, .size = desc.length,
        .offset = (uint32_t)desc.offset, .total_size = desc.total_size,
        .data = (uint8_t *)(uintptr_t)(USER_FS_POOL_VADDR + (uint64_t)slot * ARCH_PAGE_SIZE),
        .pool_buffer = true,
    };
    exo_memcpy(work.name, desc.name, sizeof(work.name));
    work.name[EXOFS_MAX_NAME - 1] = '\0';
#ifdef EXO_FS_ASYNC_PIPELINE_TEST
    if (!pipeline_test_waited && desc.op == FS_OP_READ && exo_streq(work.name, "readme.txt")) {
        pipeline_test_waited = true;
        for (uint32_t tries = 0;; tries++) {
            uint32_t head = __atomic_load_n(&router_channel->requests.head, __ATOMIC_ACQUIRE);
            uint32_t tail = __atomic_load_n(&router_channel->requests.tail, __ATOMIC_ACQUIRE);
            if (head >= EXO_FS_POOL_SLOTS * 2 || tail >= EXO_FS_POOL_SLOTS * 2 ||
                tries == 100000 || sys_task_alive(authorized_router) != 1) return ROUTED_INVALID;
            if ((tail + EXO_FS_POOL_SLOTS * 2 - head) % (EXO_FS_POOL_SLOTS * 2) >=
                EXO_FS_POOL_SLOTS - 1) break;
            sys_yield();
        }
    }
#endif
    if (desc.offset > UINT32_MAX || desc.length > FS_MAX_CHUNK || !check_route(&work))
        return reply_routed_slot(slot, &work) ? ROUTED_DONE : ROUTED_INVALID;
    /* One write per worker, and a file is never read while it is written or written
     * while it is in use. Everything else overlaps. */
    if ((is_write && async_write_pending) || file_busy(work.name, is_write)) return ROUTED_DEFER;

    if (!directory_loaded && async_count) return ROUTED_DEFER;
    if (!load_directory()) return reply_routed_slot(slot, &work) ? ROUTED_DONE : ROUTED_INVALID;

    uint32_t lba, sectors, sector_offset = 0, wanted = 0;
    uint8_t *buffer = work.data;
    if (is_write) {
        bool planned = plan_write(&work, desc.trusted_principal, desc.trusted_group);
        if (planned && !writing.sectors) work.status = finish_write() ? 0 : -1; /* cut, or made empty */
        if (!planned || !writing.sectors) return reply_routed_slot(slot, &work) ? ROUTED_DONE : ROUTED_INVALID;
        lba = writing.lba;
        sectors = writing.sectors;
        buffer = block_buffer;
    } else if (!plan_read(&work, desc.trusted_principal, desc.trusted_group,
                          &lba, &sectors, &sector_offset, &wanted)) {
        return reply_routed_slot(slot, &work) ? ROUTED_DONE : ROUTED_INVALID;
    }

    struct user_block_req request = {
        .lba = lba, .buf_vaddr = (uint64_t)(uintptr_t)buffer,
        .sector_count = sectors, .caller_tag = slot,
        .flags = is_write ? BLOCK_REQ_WRITE : 0,
    };
    int64_t status = sys_block_submit(disk_cap, &request);
    if (status != 0 && is_write) drop_write();
    if (status == BLOCK_ASYNC_EAGAIN) return ROUTED_DEFER;
    if (status != 0)
        return reply_routed_slot(slot, &work) ? ROUTED_DONE : ROUTED_INVALID;
    async_work[slot] = (struct fs_async_work){
        .work = work, .router_generation = router_generation,
        .sector_offset = sector_offset, .wanted = wanted,
        .bytes = sectors * SECTOR_SIZE, .active = true,
    };
    async_count++;
#ifdef EXO_FS_ASYNC_PIPELINE_TEST
    if (async_count == EXO_FS_POOL_SLOTS) sys_print("[FS ASYNC TEST] 28 pending\n");
#endif
    if (is_write) async_write_pending = true;
#ifdef EXO_FS_CRASH_TEST
    routed_crash_test(desc.op, work.name);
#endif
    return ROUTED_DONE;
}

static bool drain_block_cq(void) {
    if (!disk_cq) return true;
    struct block_cqe entry;
    enum block_cq_result result;
    while ((result = block_cq_pop(disk_cq, &entry)) == BLOCK_CQ_OK) {
        if (entry.caller_tag >= EXO_FS_POOL_SLOTS || !async_work[entry.caller_tag].active ||
            entry.flags || (entry.status == 0 &&
                            entry.bytes != async_work[entry.caller_tag].bytes)) return false;
        struct fs_async_work *pending = &async_work[entry.caller_tag];
        struct fs_work work = pending->work;
        bool attached = router_channel && pending->router_generation == router_generation;
        if (exo_fs_op_writes(work.op)) {
            /* The new bytes and their cache flush are done: commit the table that points
             * at them. */
            if (entry.status == 0) work.status = finish_write() ? 0 : -1;
            else drop_write();
            async_write_pending = false;
        } else if (entry.status == 0 && attached) {
            for (uint32_t i = 0; i < pending->wanted && pending->sector_offset; i++)
                work.data[i] = work.data[i + pending->sector_offset];
            work.size = pending->wanted;
            work.status = 0;
        }
        pending->active = false;
        async_count--;
        if (attached && !reply_routed_slot(entry.caller_tag, &work)) fail_router();
    }
    return result == BLOCK_CQ_EMPTY &&
           __atomic_load_n(&disk_cq->dropped, __ATOMIC_ACQUIRE) == 0;
}

static bool flush_direct_reply(void) {
    if (!pending_direct_cap) return false;
    if (sys_task_alive(pending_direct_peer) != 1) {
        sys_cap_revoke(pending_direct_reply);
        sys_cap_revoke(pending_direct_cap);
    } else {
        int64_t rc = sys_cap_reply(pending_direct_reply, pending_direct_cap,
                                   CAP_RIGHT_READ | CAP_RIGHT_WRITE);
        if (rc == -11) return false;
        if (rc != 0) {
            /* The client's doing either way, and the client's loss: its reply capability
             * is gone, or it gave its frame without the right to pass it on. The worker
             * used to exit here, and any program could end it. */
            if (sys_cap_reply_validate(pending_direct_reply, pending_direct_peer) == 0) {
                sys_print("[fs_server.elf] ERROR: A client's frame cannot be handed back; request dropped.\n");
                sys_cap_revoke(pending_direct_reply);
            }
            sys_cap_revoke(pending_direct_cap);
        }
    }
    pending_direct_cap = pending_direct_reply = EXO_INVALID_CAP;
    pending_direct_peer = 0;
    return true;
}

static void fs_server_main(void) {
    uint64_t my_tid = sys_getpid();

    /* 1. Receive bootstrap frame { ns_tid, parent_tid, expected_disk_cap, shard, count } */
    cap_id_t boot_cap = EXO_INVALID_CAP;
    struct exo_ipc_identity bootstrap_identity;
    while ((boot_cap = sys_cap_recv_identity(EXO_INVALID_CAP, &bootstrap_identity)) == EXO_INVALID_CAP)
        sys_yield();

    exo_task_t ns_tid        = 0;
    exo_task_t parent_tid    = 0;
    cap_id_t   expected_disk = EXO_INVALID_CAP;
    if (sys_cap_bind(boot_cap, USER_SCRATCH_VADDR, CAP_RIGHT_READ) == 0) {
        const uint64_t *info = (const uint64_t *)USER_SCRATCH_VADDR;
        ns_tid        = (exo_task_t)info[0];
        parent_tid    = (exo_task_t)info[1];
        expected_disk = (cap_id_t)info[2];
        my_shard_id   = (uint32_t)info[3];
        my_shard_count = info[4] ? (uint32_t)info[4] : 1;
    }
    sys_cap_revoke(boot_cap);

    if (ns_tid == 0 || expected_disk == EXO_INVALID_CAP ||
        my_shard_count > EXOFS_MAX_SHARDS || my_shard_id >= my_shard_count ||
        bootstrap_identity.uid != 0 ||
        bootstrap_identity.sender != parent_tid) {
        sys_print("[fs_server.elf] ERROR: Invalid bootstrap parameters; exiting.\n");
        sys_exit(1);
    }
#ifdef EXO_FS_CRASH_TEST
    crash_test_ns = ns_tid;
#endif

    /* 2. Receive CAP_DISK BEFORE publishing 'exofs' (mailbox is guaranteed empty) */
    while (sys_cap_recv_id(expected_disk) != expected_disk) {
        sys_yield();
    }
    disk_cap = expected_disk;

    if (!load_directory()) {
        sys_print("[fs_server.elf] ERROR: Filesystem shard validation failed.\n");
        while (sys_cap_transfer(parent_tid, disk_cap,
                                CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_GRANT) != 0)
            sys_yield();
        sys_exit(1);
    }
    if (!setup_block_cq()) {
        sys_print("[fs_server.elf] ERROR: Could not initialize block completion queue.\n");
        sys_exit(1);
    }

#ifdef EXO_BENCH
    if (!exo_bench_pin(my_shard_id, false)) {
        sys_print("[fs_server.elf] ERROR: Benchmark CPU pin failed.\n");
        sys_exit(1);
    }
#endif
    char service[] = "fs_worker_0";
    service[10] = (char)('0' + my_shard_id);
    const char *service_name = my_shard_count > 1 ? service : "exofs";
    bool registered = exo_ns_register(ns_tid, USER_SCRATCH_VADDR, service_name, my_tid) == 0;
    bool alias_registered = my_shard_count == 1 || my_shard_id != 0 ||
                            (registered && exo_ns_register(ns_tid, USER_SCRATCH_VADDR,
                                                           "exofs", my_tid) == 0);
    if (!registered || !alias_registered) {
        sys_print("[fs_server.elf] ERROR: Failed to register 'exofs'; cleaning up & returning CAP_DISK.\n");
        bool cleaned_up = false;
        for (int tries = 0; tries < 50; tries++) {
            if (exo_ns_unregister(ns_tid, USER_SCRATCH_VADDR, service_name, my_tid) == 0) {
                cleaned_up = true;
                break;
            }
            sys_yield();
        }
        if (!cleaned_up) {
            sys_print("[fs_server.elf] WARNING: Name Service unregister failed after 50 retries.\n");
        }
        if (parent_tid != 0) {
            while (sys_cap_transfer(parent_tid, disk_cap,
                                    CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_GRANT) != 0) {
                sys_yield();
            }
        }
        sys_exit(1);
    }



    sys_print("[fs_server.elf] Registered 'exofs' with Name Service (TID=");
    exo_print_uint(ns_tid);
    sys_print(")\n");
    sys_print("[fs_server.elf] ExoFS server ready on TID=");
    exo_print_uint(my_tid);
    sys_print("\n");
    for (;;) {
        sys_mailbox_take_doorbells();
        if (!drain_block_cq()) {
            sys_print("[fs_server.elf] ERROR: Block completion queue invalid.\n");
            sys_exit(1);
        }
        bool did_work = false;
        while (router_channel) {
            if (sys_task_alive(authorized_router) != 1) {
                fail_router();
                break;
            }
            uint32_t slot;
            if (deferred_slot_valid) {
                slot = deferred_slot;
            } else {
                enum exo_fs_ring_result result = exo_fs_pool_pop(&router_channel->requests, &slot);
                if (result == EXO_FS_RING_EMPTY) break;
                if (result != EXO_FS_RING_OK) {
                    sys_print("[fs_server.elf] ERROR: Router ring invalid; detached.\n");
                    fail_router();
                    break;
                }
            }
            enum routed_result result = disk_cq ? process_async_slot(slot) :
                                        (process_routed_slot(slot) ? ROUTED_DONE : ROUTED_INVALID);
            if (result == ROUTED_DEFER) {
                deferred_slot = slot;
                deferred_slot_valid = true;
                break;
            }
            deferred_slot_valid = false;
            if (result == ROUTED_INVALID) {
                sys_print("[fs_server.elf] ERROR: Router ring invalid; detached.\n");
                fail_router();
                break;
            }
            did_work = true;
        }
        if (flush_direct_reply()) did_work = true;
        struct exo_ipc_identity identity;
        cap_id_t msg_cap = (pending_direct_cap || async_count) ? EXO_INVALID_CAP :
                           sys_cap_recv_identity(EXO_INVALID_CAP, &identity);
        if (msg_cap == EXO_INVALID_CAP) {
            if (!did_work) {
                if (deferred_slot_valid && !async_count) {
                    sys_yield();
                    continue;
                }
                if (router_channel && !deferred_slot_valid) {
                    /* The producer's matching exchange closes the empty-to-sleep race. */
                    __atomic_exchange_n(&router_channel->worker_armed, 1, __ATOMIC_SEQ_CST);
                    if (__atomic_load_n(&router_channel->requests.head, __ATOMIC_RELAXED) !=
                        __atomic_load_n(&router_channel->requests.tail, __ATOMIC_ACQUIRE)) {
                        __atomic_exchange_n(&router_channel->worker_armed, 0, __ATOMIC_ACQ_REL);
                        continue;
                    }
                }
                if (sys_mailbox_wait(!pending_direct_cap && !async_count) != 0) {
                    sys_print("[fs_server.elf] ERROR: Mailbox wait failed.\n");
                    sys_exit(1);
                }
                if (router_channel)
                    __atomic_exchange_n(&router_channel->worker_armed, 0, __ATOMIC_ACQ_REL);
            }
            continue;
        }

        if (sys_cap_bind(msg_cap, USER_IPC_VADDR, CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0) {
            sys_print("[fs_server.elf] ERROR: Invalid request capability.\n");
            sys_cap_revoke(msg_cap);
            continue;
        }

        struct exo_fs_msg *shared = (struct exo_fs_msg *)USER_IPC_VADDR;
        exo_memcpy(&direct_request, shared, sizeof(direct_request));
        struct exo_fs_msg *pkt = &direct_request;
        cap_id_t reply_cap = pkt->reply_cap;
        pkt->reply_cap = EXO_INVALID_CAP;
        if (sys_cap_reply_validate(reply_cap, identity.sender) != 0) {
            sys_print("[fs_server.elf] ERROR: Invalid direct reply capability.\n");
            sys_cap_revoke(msg_cap);
            continue;
        }
        bool attached = false;
        if (pkt->op == FS_OP_AUTHORIZE_ROUTER) {
            if (identity.uid == 0 && identity.sender == parent_tid && !router_channel && pkt->offset != 0) {
                authorized_router = (exo_task_t)pkt->offset;
                pkt->status = 0;
            } else {
                pkt->status = FS_ERR_ACCESS;
            }
        } else if (pkt->op == FS_OP_ATTACH_ROUTER) {
            attached = identity.uid == 0 && identity.sender == authorized_router &&
                       attach_router(pkt->ring_cap);
            pkt->status = attached ? 0 : -1;
        } else {
            struct fs_work work;
            work_from_msg(&work, pkt);
            handle_operation(&work, identity.uid, identity.gid);
            work_to_msg(pkt, &work);
        }

        exo_memcpy(shared, pkt, sizeof(*pkt));
        if (sys_cap_unbind(msg_cap) != 0) {
            sys_print("[fs_server.elf] ERROR: Could not unbind direct request.\n");
            sys_exit(1);
        }
        if (reply_cap == EXO_INVALID_CAP) {
            if (attached) detach_router();
            sys_cap_revoke(msg_cap);
        } else {
            pending_direct_cap = msg_cap;
            pending_direct_reply = reply_cap;
            pending_direct_peer = identity.sender;
            flush_direct_reply();
        }
    }
}

__attribute__((section(".text.entry"), noreturn, no_stack_protector))
void _start(void) {
    exo_user_init_canary();
    fs_server_main();
    sys_exit(0);
}