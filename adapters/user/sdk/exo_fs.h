#ifndef _ADAPTERS_USER_SDK_EXO_FS_H_
#define _ADAPTERS_USER_SDK_EXO_FS_H_

#include "exo_util.h"
#include "exo_config.h"
#include "exofs/exofs.h"

#define FS_OP_LS    1
#define FS_OP_READ  2
#define FS_OP_TOUCH 3
/* Put bytes at an offset, which is at most the file's size: nothing is ever left unwritten
 * between. One request writes within one block of the file and is cut short at its end, so
 * the answer's size says how much was written; the file is then either all as it was or
 * all as asked, whatever happens to the machine. A file that is not there is made. */
#define FS_OP_WRITE 4
#define FS_OP_RM    5
#define FS_OP_ATTACH_ROUTER 6
#define FS_OP_AUTHORIZE_ROUTER 7
/* The same, and the file ends behind those bytes: with offset 0 they replace the file,
 * with no bytes at all it is cut to `offset`. */
#define FS_OP_WRITE_END 8
#define FS_ERR_ACCESS (-13)
#define FS_ERR_READONLY (-30)
#define FS_ERR_PIPE (-32)

#define FS_MAX_CHUNK 3584  /* 7 sectors per 4 KiB RPC frame (leaves 512 B for header) */

static inline bool exo_fs_op_writes(uint32_t op) { return op == FS_OP_WRITE || op == FS_OP_WRITE_END; }

/* Read the live table copy of a shard into `scratch` (header sector, then its table)
 * and return its generation: the valid copy with the highest one. False if neither
 * copy is valid. */
static inline bool exofs_load_table(cap_id_t disk, void *scratch,
                                    const struct exofs_shard_bounds *bounds, uint32_t shard,
                                    uint64_t *generation) {
    uint32_t table_sectors = (uint32_t)bounds->table_sectors;
    uint8_t copy_sectors = (uint8_t)(1 + table_sectors);
    uint32_t live = EXOFS_TABLE_COPIES;
    *generation = 0;
    for (uint32_t copy = 0; copy < EXOFS_TABLE_COPIES; copy++) {
        if (sys_disk_read(disk, (uint32_t)bounds->copy_lba[copy], copy_sectors, scratch) != 0)
            return false;
        const struct exofs_table_header *header = (const struct exofs_table_header *)scratch;
        if (exofs_table_valid(scratch, shard, table_sectors) && header->generation > *generation) {
            *generation = header->generation;
            live = copy;
        }
    }
    if (live == EXOFS_TABLE_COPIES) return false;
    /* The scratch memory holds the last copy read; fetch the live one again if it differs. */
    return live == EXOFS_TABLE_COPIES - 1 ||
           sys_disk_read(disk, (uint32_t)bounds->copy_lba[live], copy_sectors, scratch) == 0;
}

/* Load the tables of one shard, or of all (EXOFS_ALL_SHARDS). `scratch` is
 * EXOFS_TABLE_MAX_BYTES of the caller's, aligned to a page. False, and a directory not to
 * be used, if the disk cannot be read or what it holds is not a whole filesystem. */
static inline bool exofs_load_directory_shard(cap_id_t disk, void *scratch,
                                               struct exofs_directory *dir, uint32_t shard) {
    exo_memset(dir, 0, sizeof(*dir));
    if (sys_disk_read(disk, EXOFS_BASE_LBA, 1, scratch) != 0) return false;
    const struct exofs_v1_superblock *v1 = (const struct exofs_v1_superblock *)scratch;
    if (exofs_magic_is(v1->magic, "EXOFS1\0")) {
        if (shard != EXOFS_ALL_SHARDS && shard != 0) return false;
        if (!exofs_validate_v1_superblock(v1)) return false;
        dir->version = 1;
        dir->readonly = true;
        dir->shard_count = 1;
        for (uint32_t i = 0; i < v1->file_count; i++) {
            if (!exofs_add_v1_entry(dir, &v1->entries[i])) return false;
        }
        return true;
    }
    struct exofs_superblock sb = *(const struct exofs_superblock *)scratch;
    if (!exofs_validate_superblock(&sb)) return false;
    uint32_t count = exofs_effective_shards(&sb);
    if (shard != EXOFS_ALL_SHARDS && shard >= count) return false;
    dir->version = sb.version;
    dir->shard_count = count;
    dir->shard_id = shard;
    dir->readonly = sb.version != EXOFS_V4_VERSION; /* the one format that is written */

    uint32_t first = shard == EXOFS_ALL_SHARDS ? 0 : shard;
    uint32_t last = shard == EXOFS_ALL_SHARDS ? count - 1 : shard;
    for (uint32_t s = first; s <= last; s++) {
        struct exofs_shard_bounds bounds;
        if (!exofs_compute_shard_bounds(&sb, s, &bounds)) return false;
        const struct exofs_inode *inodes = (const struct exofs_inode *)scratch;
        if (sb.version >= EXOFS_V3_VERSION) {
            uint64_t generation;
            if (!exofs_load_table(disk, scratch, &bounds, s, &generation)) return false;
            inodes = (const struct exofs_inode *)((const uint8_t *)scratch + SECTOR_SIZE);
            if (shard != EXOFS_ALL_SHARDS) dir->generation = generation;
        } else if (sys_disk_read(disk, (uint32_t)bounds.inode_lba_start,
                                (uint8_t)bounds.inode_lba_count, scratch) != 0) {
            return false;
        }
        if (shard != EXOFS_ALL_SHARDS) dir->bounds = bounds;
        uint32_t first_file = dir->file_count;
        for (uint32_t i = 0; i < bounds.inode_idx_count; i++) {
            if (!exofs_add_inode(dir, &inodes[i], bounds.inode_idx_start + i, &sb)) return false;
        }
        if (sb.version != EXOFS_V4_VERSION) continue;
        uint32_t block = exofs_lba_block(bounds.data_lba_start), end = exofs_lba_block(bounds.data_lba_end);
        exo_memcpy(&dir->map[block], (const uint8_t *)scratch + (1 + bounds.inode_lba_count) * SECTOR_SIZE,
                   (end - block) * sizeof(dir->map[0]));
        if (!exofs_check_map(dir, first_file, block, end)) return false;
    }
    return true;
}

static inline bool exofs_load_directory(cap_id_t disk, void *scratch, struct exofs_directory *dir) {
    return exofs_load_directory_shard(disk, scratch, dir, EXOFS_ALL_SHARDS);
}

struct exo_fs_dir_entry {
    char     name[EXOFS_MAX_NAME];
    uint32_t start_lba;
    uint32_t byte_size;
};
_Static_assert(EXOFS_MAX_FILES * sizeof(struct exo_fs_dir_entry) <= FS_MAX_CHUNK, "a listing does not fit a message");

struct exo_fs_msg {
    cap_id_t reply_cap;
    uint64_t seq;
    uint32_t op;
    int32_t  status;      /* 0 = OK, < 0 = error */
    uint32_t offset;      /* Byte offset to read or write at */
    uint32_t size;        /* Bytes to write; bytes read or written, which may be fewer */
    uint32_t total_size;  /* The file's size, after a read or a write */
    uint64_t trusted_principal;
    uint64_t trusted_group;
    cap_id_t ring_cap;    /* FS_OP_ATTACH_ROUTER: the shared ring the router is sending */
    char     name[EXOFS_MAX_NAME];
    uint8_t  data[FS_MAX_CHUNK];
};
_Static_assert(sizeof(struct exo_fs_msg) <= ARCH_PAGE_SIZE, "filesystem message exceeds its frame");
/* A listing is written into `data` as directory entries, so `data` must begin where one
 * may: on a machine that insists on alignment a field put before it could otherwise make
 * every listing a fault. */
_Static_assert(offsetof(struct exo_fs_msg, data) % _Alignof(struct exo_fs_dir_entry) == 0,
               "a filesystem message's data is not aligned for the entries of a listing");

static inline int exo_fs_rpc(exo_task_t fs_tid, uint64_t scratch_vaddr,
                             uint32_t op, const char *name,
                             uint32_t offset, uint32_t in_size, const void *in_data,
                             void *out_data, uint32_t out_cap,
                             uint32_t *out_size, uint32_t *out_total) {
    if (fs_tid == 0) return -1;

    size_t nlen = 0;
    if (name) {
        nlen = exo_strlen(name);
        if (nlen >= EXOFS_MAX_NAME) {
            return -1; /* Reject overlong filenames instead of truncating */
        }
    }

    cap_id_t msg_cap   = sys_cap_mint_frame(CAP_RIGHT_ALL);
    cap_id_t reply_cap = sys_cap_mint_reply();
    if (msg_cap == EXO_INVALID_CAP || reply_cap == EXO_INVALID_CAP) {
        if (msg_cap != EXO_INVALID_CAP) sys_cap_revoke(msg_cap);
        if (reply_cap != EXO_INVALID_CAP) sys_cap_revoke(reply_cap);
        return -1;
    }

    if (sys_cap_bind(msg_cap, scratch_vaddr, CAP_RIGHT_READ | CAP_RIGHT_WRITE) != 0) {
        sys_cap_revoke(reply_cap);
        sys_cap_revoke(msg_cap);
        return -1;
    }

    if (sys_cap_grant(reply_cap, fs_tid, CAP_RIGHT_WRITE) != 0) {
        sys_cap_revoke(reply_cap);
        sys_cap_revoke(msg_cap);
        return -1;
    }

    struct exo_fs_msg *pkt = (struct exo_fs_msg *)(uintptr_t)scratch_vaddr;
    exo_memset(pkt, 0, sizeof(struct exo_fs_msg) - FS_MAX_CHUNK);
    pkt->reply_cap = reply_cap;
    pkt->seq       = 1;
    pkt->op        = op;
    pkt->status    = -1;
    pkt->offset    = offset;
    pkt->size      = in_size;

    if (name && nlen > 0) {
        exo_memcpy(pkt->name, name, nlen);
        pkt->name[nlen] = '\0';
    }
    if (in_data && in_size > 0) {
        if (in_size > FS_MAX_CHUNK) in_size = FS_MAX_CHUNK;
        exo_memcpy(pkt->data, in_data, in_size);
    }

    sys_cap_unbind(msg_cap);

    if (sys_cap_transfer(fs_tid, msg_cap, CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_GRANT) != 0) {
        sys_cap_revoke(reply_cap);
        sys_cap_revoke(msg_cap);
        return -1;
    }

    while (sys_cap_recv_id(msg_cap) != msg_cap) {
        if (sys_cap_wait_for(msg_cap, fs_tid) != 0) {
            sys_cap_revoke(reply_cap);
            return -1;
        }
    }

    int rc = -1;
    if (sys_cap_bind(msg_cap, scratch_vaddr, CAP_RIGHT_READ) == 0) {
        if (pkt->status < 0) {
            rc = pkt->status;
        } else if (pkt->status == 0) {
            uint32_t rsize = pkt->size;
            if (!out_data) {
                if (out_size) *out_size = rsize;
                if (out_total) *out_total = pkt->total_size;
                rc = 0;
            } else if (rsize <= FS_MAX_CHUNK && rsize <= out_cap) {
                if (rsize > 0) {
                    exo_memcpy(out_data, pkt->data, rsize);
                }
                if (out_size) *out_size = rsize;
                if (out_total) *out_total = pkt->total_size;
                rc = 0;
            }
        }
    }
    sys_cap_revoke(msg_cap);
    return rc;
}

#endif /* !_ADAPTERS_USER_SDK_EXO_FS_H_ */
