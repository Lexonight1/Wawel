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
static struct exofs_directory mounted;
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
/* The shard directory every in-flight request was planned from. It is reloaded only
 * while nothing is in flight, and the write commits its new size through it. */
static struct exofs_directory snapshot;
static uint64_t router_generation;
static uint32_t async_count;
static uint32_t write_index;
static uint32_t write_lba;
static bool snapshot_valid;
static bool async_write_pending;
static bool deferred_slot_valid;
static uint32_t deferred_slot;
#ifdef EXO_FS_ASYNC_PIPELINE_TEST
static bool pipeline_test_waited;
#endif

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
    __atomic_store_n(&channel->req_doorbell_cap, shared_req, __ATOMIC_RELEASE);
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

static bool read_superblock(struct exofs_directory *out_sb) {
    cap_id_t scratch = sys_cap_mint_frame(CAP_RIGHT_ALL);
    if (scratch == EXO_INVALID_CAP) return false;
    if (sys_cap_bind(scratch, USER_FS_BUF_VADDR, CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0) {
        sys_cap_revoke(scratch);
        return false;
    }

    bool ok = exofs_load_directory_shard(disk_cap, USER_FS_BUF_VADDR, out_sb, my_shard_id);
    if (ok && out_sb->shard_count != my_shard_count) ok = false;
    sys_cap_revoke(scratch);
    return ok;
}

static int find_entry(const struct exofs_directory *sb, const char *name) {
    for (uint32_t i = 0; i < sb->file_count; i++)
        if (exo_streq(sb->entries[i].name, name)) return (int)i;
    return -1;
}

/* Make the directory durable as the shard's next table generation. The new table goes,
 * in one write, over the copy that is not live; the live one is untouched until that
 * write and its cache flush have finished, so a crash leaves one of the two in force. */
static bool commit_directory(struct exofs_directory *sb) {
    if (sb->readonly || sb->file_count > sb->bounds.inode_idx_count) return false;
    cap_id_t scratch = sys_cap_mint_frame(CAP_RIGHT_ALL);
    if (scratch == EXO_INVALID_CAP) return false;
    if (sys_cap_bind(scratch, USER_FS_BUF_VADDR, CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0) {
        sys_cap_revoke(scratch);
        return false;
    }

    uint32_t inode_sectors = (uint32_t)sb->bounds.inode_lba_count;
    void *copy = (void *)USER_FS_BUF_VADDR;
    exo_memset(copy, 0, (1 + inode_sectors) * SECTOR_SIZE);
    struct exofs_inode *inodes = (struct exofs_inode *)((uint8_t *)copy + SECTOR_SIZE);
    for (uint32_t i = 0; i < sb->file_count; i++) {
        const struct exofs_entry *entry = &sb->entries[i];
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
    uint64_t generation = sb->generation + 1;
    exofs_table_seal(copy, generation, sb->shard_id, inode_sectors);
    bool ok = sys_disk_write(disk_cap,
                            (uint32_t)sb->bounds.copy_lba[generation % EXOFS_TABLE_COPIES],
                            (uint8_t)(1 + inode_sectors), copy) == 0;
    sys_cap_revoke(scratch);
    if (ok) sb->generation = generation;
    return ok;
}

/* A data sector of the shard that no file uses, or 0. Data is never overwritten in
 * place: new bytes go to a free sector and the next table generation points at them,
 * so the live table and the bytes it describes always match. A sector freed by one
 * generation is free for the next, because the generation before it can only be in
 * force again if the commit after it never finished. */
static uint32_t free_data_sector(const struct exofs_directory *sb) {
    for (uint64_t lba = sb->bounds.data_lba_start; lba < sb->bounds.data_lba_end; lba++) {
        bool used = false;
        for (uint32_t i = 0; i < sb->file_count && !used; i++)
            used = lba >= sb->entries[i].start_lba &&
                   lba < (uint64_t)sb->entries[i].start_lba + sb->entries[i].sector_count;
        if (!used) return (uint32_t)lba;
    }
    return 0;
}

/* Point a one-sector file at the sector its new contents were written to. */
static void replace_contents(struct exofs_entry *file, uint32_t lba, uint32_t size) {
    file->start_lba = lba;
    file->sector_count = 1;
    file->byte_size = size;
}

static void handle_ls(struct fs_work *pkt, uint64_t uid, uint64_t gid) {
    struct exofs_directory sb;
    if (!read_superblock(&sb)) {
        pkt->status = -1;
        return;
    }
    /* The buffer is a page of the pool or a message's `data`, and both are aligned for an
     * entry (exo_fs.h asserts the second). */
    struct exo_fs_dir_entry *out = (void *)pkt->data;
    uint32_t count = 0;
    for (uint32_t i = 0; i < sb.file_count; i++) {
        if (!exofs_check_access(&sb.entries[i], uid, gid, 4))
            continue;
        exo_memcpy(out[count].name, sb.entries[i].name, EXOFS_MAX_NAME);
        out[count].start_lba = sb.entries[i].start_lba;
        out[count].byte_size = sb.entries[i].byte_size;
        count++;
    }
    pkt->size   = count * (uint32_t)sizeof(struct exo_fs_dir_entry);
    pkt->status = 0;
}

static bool prepare_read(struct fs_work *pkt, const struct exofs_directory *sb,
                         uint64_t uid, uint64_t gid, uint32_t *lba,
                         uint32_t *num_secs, uint32_t *sec_off, uint32_t *out_want) {
    int idx = find_entry(sb, pkt->name);
    if (idx < 0) {
        pkt->status = -1;
        return false;
    }
    if (!exofs_check_access(&sb->entries[idx], uid, gid, 4)) {
        pkt->status = FS_ERR_ACCESS;
        return false;
    }

    uint32_t total = sb->entries[idx].byte_size;
    pkt->total_size = total;
    if (pkt->offset >= total) {
        pkt->size   = 0;
        pkt->status = 0;
        return false;
    }

    uint32_t want = total - pkt->offset;
    if (want > FS_MAX_CHUNK) want = FS_MAX_CHUNK;

    *sec_off = pkt->offset % SECTOR_SIZE;
    *num_secs = (*sec_off + want + SECTOR_SIZE - 1) / SECTOR_SIZE;
    *lba = sb->entries[idx].start_lba + pkt->offset / SECTOR_SIZE;
    *out_want = want;
    return true;
}

static void handle_read(struct fs_work *pkt, uint64_t uid, uint64_t gid) {
    struct exofs_directory sb;
    if (!read_superblock(&sb)) {
        pkt->status = -1;
        return;
    }
    uint32_t lba, num_secs, sec_off, want;
    if (!prepare_read(pkt, &sb, uid, gid, &lba, &num_secs, &sec_off, &want)) return;

    if (pkt->pool_buffer) {
        bool ok = sys_disk_read(disk_cap, lba, (uint8_t)num_secs, pkt->data) == 0;
        if (ok) {
            for (uint32_t i = 0; i < want && sec_off; i++)
                pkt->data[i] = pkt->data[i + sec_off];
            pkt->size = want;
            pkt->status = 0;
        } else {
            pkt->status = -1;
        }
        return;
    }

    cap_id_t scratch[2] = { EXO_INVALID_CAP, EXO_INVALID_CAP };
    for (int i = 0; i < 2; i++) {
        scratch[i] = sys_cap_mint_frame(CAP_RIGHT_ALL);
        if (scratch[i] == EXO_INVALID_CAP ||
            sys_cap_bind(scratch[i], USER_FS_BUF_VADDR + (uint64_t)i * ARCH_PAGE_SIZE,
                         CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0) {
            for (int j = 0; j <= i; j++) {
                if (scratch[j] != EXO_INVALID_CAP) sys_cap_revoke(scratch[j]);
            }
            pkt->status = -1;
            return;
        }
    }

    bool ok = (sys_disk_read(disk_cap, lba, (uint8_t)num_secs, (void *)USER_FS_BUF_VADDR) == 0);
    if (ok) {
        exo_memcpy(pkt->data, (const uint8_t *)USER_FS_BUF_VADDR + sec_off, want);
        pkt->size   = want;
        pkt->status = 0;
    } else {
        pkt->status = -1;
    }

    sys_cap_revoke(scratch[0]);
    sys_cap_revoke(scratch[1]);
}

/* Add an empty file to a loaded directory and commit it. The caller's directory is the
 * one updated, so a write that has to create its file needs no second copy of it: a
 * directory is about a kilobyte and the worker's stack is one page. */
static void create_file(struct fs_work *pkt, struct exofs_directory *dir, uint64_t uid,
                        uint64_t gid) {
    size_t nlen = exo_strlen(pkt->name);
    if (nlen == 0 || nlen >= EXOFS_MAX_NAME) {
        pkt->status = -1;
        return;
    }
    if (dir->readonly) {
        pkt->status = FS_ERR_READONLY;
        return;
    }
    if (uid == EXOFS_NOBODY_PRINCIPAL) {
        pkt->status = FS_ERR_ACCESS;
        return;
    }
    if (find_entry(dir, pkt->name) >= 0 || dir->file_count >= dir->bounds.inode_idx_count) {
        pkt->status = -1;
        return;
    }

    uint32_t lba = free_data_sector(dir);
    if (!lba) {
        pkt->status = -1;
        return;
    }

    cap_id_t scratch = sys_cap_mint_frame(CAP_RIGHT_ALL);
    if (scratch == EXO_INVALID_CAP ||
        sys_cap_bind(scratch, USER_FS_BUF_VADDR, CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0) {
        if (scratch != EXO_INVALID_CAP) sys_cap_revoke(scratch);
        pkt->status = -1;
        return;
    }
    bool ok = (sys_disk_write(disk_cap, lba, 1, (const void *)USER_FS_BUF_VADDR) == 0);
    sys_cap_revoke(scratch);
    if (!ok) {
        pkt->status = -1;
        return;
    }

    struct exofs_entry *ent = &dir->entries[dir->file_count++];
    exo_memset(ent, 0, sizeof(*ent));
    exo_memcpy(ent->name, pkt->name, nlen);
    ent->start_lba = lba;
    ent->byte_size = 0;
    ent->sector_count = 1;
    ent->owner_principal = uid;
    ent->group_principal = gid;
    ent->mode = 0600;

    if (commit_directory(dir)) {
        pkt->status = 0;
    } else {
        dir->file_count--;
        pkt->status = -1;
    }
}

static void handle_touch(struct fs_work *pkt, uint64_t uid, uint64_t gid) {
    struct exofs_directory sb;
    if (!read_superblock(&sb)) {
        pkt->status = -1;
        return;
    }
    create_file(pkt, &sb, uid, gid);
}

/* What a write to an existing file must pass. */
static bool check_write(struct fs_work *pkt, const struct exofs_directory *sb, int idx,
                        uint64_t uid, uint64_t gid) {
    if (sb->readonly) {
        pkt->status = FS_ERR_READONLY;
        return false;
    }
    if (!exofs_check_access(&sb->entries[idx], uid, gid, 2)) {
        pkt->status = FS_ERR_ACCESS;
        return false;
    }
    if (sb->entries[idx].byte_size > SECTOR_SIZE || pkt->size > SECTOR_SIZE) {
        pkt->status = -1;
        return false;
    }
    return true;
}

/* Reloads the directory and creates the file if it is missing, so it does blocking
 * disk I/O and changes metadata: call it only while nothing is in flight. */
static bool prepare_write(struct fs_work *pkt, uint64_t uid, uint64_t gid,
                          struct exofs_directory *sb, int *index) {
    if (!read_superblock(sb)) {
        pkt->status = -1;
        return false;
    }
    if (sb->readonly) {
        pkt->status = FS_ERR_READONLY;
        return false;
    }

    int idx = find_entry(sb, pkt->name);
    if (idx < 0) {
        create_file(pkt, sb, uid, gid);
        if (pkt->status != 0) return false;
        pkt->status = -1; /* Created, not yet written. */
        idx = (int)sb->file_count - 1;
    }
    if (!check_write(pkt, sb, idx, uid, gid)) return false;
    *index = idx;
    return true;
}

static void handle_write(struct fs_work *pkt, uint64_t uid, uint64_t gid) {
    struct exofs_directory sb;
    int idx;
    if (!prepare_write(pkt, uid, gid, &sb, &idx)) return;

    uint32_t lba = free_data_sector(&sb);
    if (!lba) {
        pkt->status = -1;
        return;
    }
    if (pkt->pool_buffer) {
        exo_memset(pkt->data + pkt->size, 0, SECTOR_SIZE - pkt->size);
        if (sys_disk_write(disk_cap, lba, 1, pkt->data) != 0) {
            pkt->status = -1;
            return;
        }
        replace_contents(&sb.entries[idx], lba, pkt->size);
        pkt->status = commit_directory(&sb) ? 0 : -1;
        return;
    }

    cap_id_t scratch = sys_cap_mint_frame(CAP_RIGHT_ALL);
    if (scratch == EXO_INVALID_CAP ||
        sys_cap_bind(scratch, USER_FS_BUF_VADDR, CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0) {
        if (scratch != EXO_INVALID_CAP) sys_cap_revoke(scratch);
        pkt->status = -1;
        return;
    }

    exo_memcpy((void *)USER_FS_BUF_VADDR, pkt->data, pkt->size);
    bool ok = (sys_disk_write(disk_cap, lba, 1, (const void *)USER_FS_BUF_VADDR) == 0);
    sys_cap_revoke(scratch);
    if (!ok) {
        pkt->status = -1;
        return;
    }

    replace_contents(&sb.entries[idx], lba, pkt->size);
    pkt->status = commit_directory(&sb) ? 0 : -1;
}

static void handle_rm(struct fs_work *pkt, uint64_t uid, uint64_t gid) {
    struct exofs_directory sb;
    if (!read_superblock(&sb)) {
        pkt->status = -1;
        return;
    }
    if (sb.readonly) {
        pkt->status = FS_ERR_READONLY;
        return;
    }

    int found = -1;
    for (uint32_t i = 0; i < sb.file_count; i++) {
        if (exo_streq(sb.entries[i].name, pkt->name)) {
            found = (int)i;
            break;
        }
    }
    if (found < 0) {
        pkt->status = -1;
        return;
    }
    if (!exofs_check_access(&sb.entries[found], uid, gid, 2)) {
        pkt->status = FS_ERR_ACCESS;
        return;
    }

    for (uint32_t i = (uint32_t)found; i + 1 < sb.file_count; i++) {
        sb.entries[i] = sb.entries[i + 1];
    }
    sb.file_count--;
    exo_memset(&sb.entries[sb.file_count], 0, sizeof(struct exofs_entry));

    pkt->status = commit_directory(&sb) ? 0 : -1;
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

static void handle_operation(struct fs_work *pkt, uint64_t uid, uint64_t gid) {
    if (!check_route(pkt)) return;
    switch (pkt->op) {
    case FS_OP_LS:    handle_ls(pkt, uid, gid);    break;
    case FS_OP_READ:  handle_read(pkt, uid, gid);  break;
    case FS_OP_TOUCH: handle_touch(pkt, uid, gid); break;
    case FS_OP_WRITE: handle_write(pkt, uid, gid); break;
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
        .data = (uint8_t *)(USER_FS_POOL_VADDR + (uint64_t)slot * ARCH_PAGE_SIZE),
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
        if (other->active && (is_write || other->work.op == FS_OP_WRITE) &&
            exo_streq(other->work.name, name)) return true;
    }
    return false;
}

static enum routed_result process_async_slot(uint32_t slot) {
    if (slot >= EXO_FS_POOL_SLOTS || async_work[slot].active) return ROUTED_INVALID;
    struct exo_fs_desc desc;
    exo_memcpy(&desc, &router_channel->slots[slot], sizeof(desc));
    if (desc.op != FS_OP_READ && desc.op != FS_OP_WRITE) {
        /* Blocking operations that change or list metadata run alone. */
        if (async_count) return ROUTED_DEFER;
        snapshot_valid = false;
        return process_routed_slot(slot) ? ROUTED_DONE : ROUTED_INVALID;
    }

    struct fs_work work = {
        .op = desc.op, .status = -1, .size = desc.length,
        .offset = (uint32_t)desc.offset, .total_size = desc.total_size,
        .data = (uint8_t *)(USER_FS_POOL_VADDR + (uint64_t)slot * ARCH_PAGE_SIZE),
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
    bool is_write = desc.op == FS_OP_WRITE;
    if ((is_write && async_write_pending) || file_busy(work.name, is_write)) return ROUTED_DEFER;

    uint32_t lba, sectors, sector_offset = 0, wanted = 0;
    if (desc.op == FS_OP_READ) {
        if (!snapshot_valid) {
            if (async_count) return ROUTED_DEFER;
            if (!read_superblock(&snapshot))
                return reply_routed_slot(slot, &work) ? ROUTED_DONE : ROUTED_INVALID;
            snapshot_valid = true;
        }
        if (!prepare_read(&work, &snapshot, desc.trusted_principal, desc.trusted_group,
                          &lba, &sectors, &sector_offset, &wanted)) {
            if (!async_count) snapshot_valid = false;
            return reply_routed_slot(slot, &work) ? ROUTED_DONE : ROUTED_INVALID;
        }
    } else {
        int idx;
        if (async_count) {
            /* Reads are in flight: plan from their snapshot. A missing file has to be
             * created first, which waits until nothing is in flight. */
            if (!snapshot_valid || (idx = find_entry(&snapshot, work.name)) < 0)
                return ROUTED_DEFER;
            if (!check_write(&work, &snapshot, idx, desc.trusted_principal, desc.trusted_group))
                return reply_routed_slot(slot, &work) ? ROUTED_DONE : ROUTED_INVALID;
        } else {
            snapshot_valid = prepare_write(&work, desc.trusted_principal, desc.trusted_group,
                                           &snapshot, &idx);
            if (!snapshot_valid)
                return reply_routed_slot(slot, &work) ? ROUTED_DONE : ROUTED_INVALID;
        }
        write_index = (uint32_t)idx;
        lba = write_lba = free_data_sector(&snapshot);
        if (!lba) return reply_routed_slot(slot, &work) ? ROUTED_DONE : ROUTED_INVALID;
        sectors = 1;
        exo_memset(work.data + work.size, 0, SECTOR_SIZE - work.size);
    }

    struct user_block_req request = {
        .lba = lba, .buf_vaddr = (uint64_t)(uintptr_t)work.data,
        .sector_count = sectors, .caller_tag = slot,
        .flags = desc.op == FS_OP_WRITE ? BLOCK_REQ_WRITE : 0,
    };
    int64_t status = sys_block_submit(disk_cap, &request);
    if (status != 0 && !async_count) snapshot_valid = false;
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
    if (desc.op == FS_OP_WRITE) async_write_pending = true;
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
        if (work.op == FS_OP_WRITE) {
            if (entry.status == 0) {
                /* The new bytes and their cache flush are done: commit the table that
                 * points at them. */
                struct exofs_entry *file = &snapshot.entries[write_index];
                struct exofs_entry old = *file;
                replace_contents(file, write_lba, work.size);
                work.status = commit_directory(&snapshot) ? 0 : -1;
                if (work.status != 0) *file = old;
            }
            async_write_pending = false;
        } else if (entry.status == 0 && attached) {
            for (uint32_t i = 0; i < pending->wanted && pending->sector_offset; i++)
                work.data[i] = work.data[i + pending->sector_offset];
            work.size = pending->wanted;
            work.status = 0;
        }
        pending->active = false;
        async_count--;
        if (!async_count) snapshot_valid = false;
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

    if (!read_superblock(&mounted)) {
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
            snapshot_valid = false;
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