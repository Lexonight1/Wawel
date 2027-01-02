#ifndef _CORE_EXOFS_H_
#define _CORE_EXOFS_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "exo_config.h"

#define EXOFS_NOBODY_PRINCIPAL 65534ULL
#define EXOFS_V2_VERSION 2U /* EXOFS002: one inode table, updated in place. Read-only. */
#define EXOFS_V3_VERSION 3U /* EXOFS003: two checksummed copies of each shard's table. Read-only. */
/* EXOFS004: as EXOFS003, and the files' bytes lie in blocks of a page in an area of their
 * own. A file need not lie in one piece: a map, which is part of the table copy, says for
 * each block which one follows it in its file. */
#define EXOFS_V4_VERSION 4U
#define EXOFS_FEAT_OWNERSHIP 1ULL
#define EXOFS_FEAT_SHARDED 2ULL
#define EXOFS_INODE_IN_USE 1U
#define EXOFS_INODES_PER_SECTOR (SECTOR_SIZE / 128U)
#define EXOFS_OLD_INODE_SECTORS ((EXOFS_OLD_MAX_FILES + EXOFS_INODES_PER_SECTOR - 1) / EXOFS_INODES_PER_SECTOR)
#define EXOFS_INODE_SECTORS (EXOFS_MAX_FILES / EXOFS_INODES_PER_SECTOR)
#define EXOFS_V2_DATA_LBA (EXOFS_BASE_LBA + 1 + EXOFS_OLD_INODE_SECTORS)
#define EXOFS_TABLE_COPIES 2U
/* v3 metadata: per shard, EXOFS_TABLE_COPIES copies of [header sector + inode sectors]. */
#define EXOFS_V3_DATA_LBA(shards) \
    (EXOFS_BASE_LBA + 1 + (shards) * EXOFS_TABLE_COPIES * (1U + EXOFS_OLD_INODE_SECTORS / (shards)))
#define EXOFS_ALL_SHARDS UINT32_MAX

/* v4 blocks. Block n is the n-th of the data area, whatever shard it is in. The map holds
 * 16 bits for each: the block that follows it in its file, or one of these. */
#define EXOFS_BLOCK_BYTES (EXOFS_BLOCK_SECTORS * SECTOR_SIZE)
#define EXOFS_BLOCK_LAST 0x7FFEU /* a file's last */
#define EXOFS_BLOCK_FREE 0x7FFFU /* no file's */
#define EXOFS_BLOCK_SEEN 0x8000U /* in memory only, while a map is checked */
#define EXOFS_MAP_SECTORS (EXOFS_BLOCKS * 2U / SECTOR_SIZE)
/* The longest table copy: a v4 filesystem's with one shard. */
#define EXOFS_TABLE_MAX_SECTORS (1U + EXOFS_INODE_SECTORS + EXOFS_MAP_SECTORS)
#define EXOFS_TABLE_MAX_BYTES (EXOFS_TABLE_MAX_SECTORS * SECTOR_SIZE)
_Static_assert(EXOFS_BLOCKS <= EXOFS_BLOCK_LAST, "a block's number does not fit the map");
_Static_assert(EXOFS_TABLE_MAX_SECTORS <= DISK_MAX_SECTORS_PER_IO, "a table is not committed in one write");
/* With the most shards: two copies of each one's header, and of everybody's inodes and map. */
_Static_assert(1U + EXOFS_TABLE_COPIES * (EXOFS_MAX_SHARDS + EXOFS_INODE_SECTORS + EXOFS_MAP_SECTORS) <=
               EXOFS_SECTORS, "the tables do not fit their area");

struct __attribute__((packed)) exofs_superblock {
    char magic[8];
    uint32_t version;
    uint32_t block_size;
    uint64_t total_sectors;
    uint64_t inode_table_start;
    uint32_t inode_count;
    uint32_t inode_size;
    uint64_t data_start_sector;
    uint64_t feature_flags;
    uint64_t root_principal;
    uint32_t checksum;
    uint32_t shard_count;
    /* Optional identity of this filesystem: 16 bytes chosen when the image was made, all
     * zero for none. The checksum covers it from EXOFS003 on. Nothing in the system reads it yet: a
     * machine with no boot loader of its own to carry an identity can find its boot volume
     * by this one. Images made before it existed have none and stay valid. */
    uint8_t volume_id[16];
    /* Optional, and not in the formats before EXOFS003: the account of the machine's operator, as the image
     * was made with it. Not a password but what one is checked against: 16 bytes of salt,
     * a number of iterations, and the 32 bytes PBKDF2 with HMAC-SHA-256 makes of the
     * password with them. No iterations: no account, and nobody signs in. The checksum
     * covers it, and nothing a task is given by the filesystem's servers shows it: it is
     * read by whoever reads the disk itself. */
    uint8_t  account_salt[16];
    uint32_t account_iterations;
    uint8_t  account_verifier[32];
    uint8_t reserved[372];
};

/* First sector of a table copy (v3 and v4). A shard's table is committed by writing a whole new
 * copy, with the next generation, over the copy that is not live (copy = generation & 1).
 * At mount the valid copy with the highest generation is live, so a write interrupted at
 * any point leaves the previous table in force. */
struct __attribute__((packed)) exofs_table_header {
    char magic[8];
    uint64_t generation;
    uint32_t shard_id;
    uint32_t table_sectors; /* how many follow this one: the inodes, and in v4 then the map */
    uint32_t checksum; /* CRC32 of this sector with checksum zero, then of those */
    uint8_t reserved[484];
};

struct __attribute__((packed)) exofs_inode {
    uint64_t owner_principal;
    uint64_t group_principal;
    uint64_t size;
    uint64_t start_sector; /* v4: the first sector of the first block, 0 for a file without one */
    uint64_t sector_count; /* v4: of all its blocks */
    uint32_t flags;
    uint16_t mode;
    uint16_t name_len;
    char name[64];
    uint8_t reserved[16];
};

struct __attribute__((packed)) exofs_v1_entry {
    char name[EXOFS_MAX_NAME];
    uint32_t start_lba;
    uint32_t byte_size;
    uint32_t reserved;
};

struct __attribute__((packed)) exofs_v1_superblock {
    char magic[8];
    uint32_t file_count;
    uint32_t base_lba;
    uint8_t pad[16];
    struct exofs_v1_entry entries[EXOFS_OLD_MAX_FILES];
};

_Static_assert(sizeof(struct exofs_superblock) == SECTOR_SIZE, "ExoFS superblock must occupy one sector");
_Static_assert(sizeof(struct exofs_inode) == 128, "ExoFS inode must occupy 128 bytes");
_Static_assert(sizeof(struct exofs_table_header) == SECTOR_SIZE,
               "ExoFS table header must occupy one sector");
_Static_assert(sizeof(struct exofs_v1_superblock) == SECTOR_SIZE, "ExoFS v1 must occupy one sector");
_Static_assert(offsetof(struct exofs_superblock, shard_count) == 68, "invalid shard count offset");
_Static_assert(offsetof(struct exofs_superblock, volume_id) == 72, "invalid volume ID offset");
_Static_assert(offsetof(struct exofs_superblock, account_salt) == 88 &&
               offsetof(struct exofs_superblock, account_iterations) == 104 &&
               offsetof(struct exofs_superblock, account_verifier) == 108, "invalid account offsets");

struct exofs_shard_bounds {
    uint32_t inode_idx_start;
    uint32_t inode_idx_count;
    uint64_t inode_lba_start; /* v2: the shard's inode sectors. v3: unused. */
    uint64_t inode_lba_count; /* Inode sectors of the shard. */
    uint64_t table_sectors;   /* v3, v4: sectors of a table copy behind its header. */
    uint64_t copy_lba[EXOFS_TABLE_COPIES]; /* v3, v4: header sector of each table copy. */
    uint64_t data_lba_start;
    uint64_t data_lba_end;
};

struct exofs_entry {
    char name[EXOFS_MAX_NAME];
    uint32_t start_lba;
    uint32_t byte_size;
    uint32_t sector_count;
    uint64_t owner_principal;
    uint64_t group_principal;
    uint16_t mode;
};

/* A filesystem's tables, or one shard's, in memory. It is 13 KiB: never on a stack. */
struct exofs_directory {
    uint32_t version;
    uint32_t file_count;
    bool readonly;
    uint32_t shard_id;
    uint32_t shard_count;
    uint64_t generation; /* v3, v4, one shard loaded: generation of its live table copy. */
    struct exofs_shard_bounds bounds;
    struct exofs_entry entries[EXOFS_MAX_FILES];
    uint16_t map[EXOFS_BLOCKS]; /* v4: what was loaded of it, by a block's number */
};

static inline uint32_t exofs_block_lba(uint32_t block) { return EXOFS_DATA_LBA + block * EXOFS_BLOCK_SECTORS; }
static inline uint32_t exofs_lba_block(uint64_t lba) { return (uint32_t)((lba - EXOFS_DATA_LBA) / EXOFS_BLOCK_SECTORS); }
/* How many blocks a file of `size` bytes has. */
static inline uint32_t exofs_blocks_for(uint64_t size) {
    return (uint32_t)((size + EXOFS_BLOCK_BYTES - 1) / EXOFS_BLOCK_BYTES);
}

static inline uint32_t exofs_effective_shards(const struct exofs_superblock *sb) {
    return (sb->feature_flags & EXOFS_FEAT_SHARDED) ? sb->shard_count : 1;
}

static inline bool exofs_compute_shard_bounds(const struct exofs_superblock *sb,
                                               uint32_t shard_id,
                                               struct exofs_shard_bounds *out) {
    if (!sb || !out) return false;
    uint32_t shard_count = exofs_effective_shards(sb);
    if (shard_count == 0 || shard_count > EXOFS_MAX_SHARDS || shard_id >= shard_count ||
        sb->inode_size != sizeof(struct exofs_inode) ||
        sb->inode_count == 0 || sb->inode_table_start != EXOFS_BASE_LBA + 1 ||
        sb->total_sectors > UINT64_MAX - EXOFS_BASE_LBA) return false;

    uint64_t inode_sectors = ((uint64_t)sb->inode_count + 3) / 4;
    uint64_t disk_end = (uint64_t)EXOFS_BASE_LBA + sb->total_sectors;
    if (inode_sectors % shard_count != 0 || inode_sectors < shard_count ||
        inode_sectors > UINT32_MAX) return false;
    uint64_t inode_sectors_per_shard = inode_sectors / shard_count;
    bool copies = sb->version >= EXOFS_V3_VERSION;
    uint64_t table_sectors = inode_sectors_per_shard +
                             (sb->version == EXOFS_V4_VERSION ? EXOFS_MAP_SECTORS / shard_count : 0);
    uint64_t copy_sectors = 1 + table_sectors;
    uint64_t metadata_sectors = copies ? shard_count * EXOFS_TABLE_COPIES * copy_sectors
                                       : inode_sectors;
    if (metadata_sectors > UINT64_MAX - sb->inode_table_start ||
        sb->data_start_sector < sb->inode_table_start + metadata_sectors ||
        sb->data_start_sector >= disk_end ||
        disk_end - sb->data_start_sector < shard_count) return false;

    uint64_t index = (uint64_t)shard_id * inode_sectors_per_shard * 4;
    uint64_t index_end = index + inode_sectors_per_shard * 4;
    if (index >= sb->inode_count) return false;
    if (index_end > sb->inode_count) index_end = sb->inode_count;

    uint64_t data_per_shard = (disk_end - sb->data_start_sector) / shard_count;
    out->inode_idx_start = (uint32_t)index;
    out->inode_idx_count = (uint32_t)(index_end - index);
    out->inode_lba_start = copies ? 0 : sb->inode_table_start + shard_id * inode_sectors_per_shard;
    out->inode_lba_count = inode_sectors_per_shard;
    out->table_sectors = table_sectors;
    for (uint32_t copy = 0; copy < EXOFS_TABLE_COPIES; copy++)
        out->copy_lba[copy] = copies ? sb->inode_table_start +
                                   (shard_id * EXOFS_TABLE_COPIES + copy) * copy_sectors : 0;
    out->data_lba_start = sb->data_start_sector + shard_id * data_per_shard;
    out->data_lba_end = shard_id + 1 == shard_count
                        ? disk_end : out->data_lba_start + data_per_shard;
    return true;
}

static inline bool exofs_route_shard(const char *name, uint32_t shard_count,
                                     uint32_t *out_shard) {
    if (!name || !out_shard || shard_count == 0) return false;
    uint32_t hash = 2166136261U;
    for (const unsigned char *p = (const unsigned char *)name; *p; p++) {
        hash ^= *p;
        hash *= 16777619U;
    }
    *out_shard = hash % shard_count;
    return true;
}

/* CRC32 over several buffers: start from 0 and feed each buffer in turn. */
static inline uint32_t exofs_crc32_update(uint32_t crc, const void *data, size_t size) {
    const uint8_t *p = (const uint8_t *)data;
    crc = ~crc;
    for (size_t i = 0; i < size; i++) {
        crc ^= p[i];
        for (int bit = 0; bit < 8; bit++)
            crc = (crc >> 1) ^ (0xedb88320U & (0U - (crc & 1U)));
    }
    return ~crc;
}

static inline uint32_t exofs_crc32(const void *data, size_t size) {
    return exofs_crc32_update(0, data, size);
}

/* CRC32 of a buffer that stores its own checksum in a 32-bit field at `field`, with
 * that field counted as zero. It does not copy the buffer: callers run on a one-page
 * user stack, and a sector is an eighth of it. */
static inline uint32_t exofs_crc32_zeroing(const void *data, size_t size, size_t field) {
    const uint8_t *bytes = (const uint8_t *)data;
    const uint32_t zero = 0;
    uint32_t crc = exofs_crc32_update(0, bytes, field);
    crc = exofs_crc32_update(crc, &zero, sizeof(zero));
    return exofs_crc32_update(crc, bytes + field + sizeof(zero), size - field - sizeof(zero));
}

static inline uint32_t exofs_compute_sb_checksum(const struct exofs_superblock *sb) {
    if (sb->version < EXOFS_V3_VERSION && !(sb->feature_flags & EXOFS_FEAT_SHARDED))
        return exofs_crc32(sb, offsetof(struct exofs_superblock, checksum));
    return exofs_crc32_zeroing(sb, sizeof(*sb), offsetof(struct exofs_superblock, checksum));
}

static inline bool exofs_magic_is(const char magic[8], const char expected[8]) {
    for (int i = 0; i < 8; i++) if (magic[i] != expected[i]) return false;
    return true;
}

static inline bool exofs_validate_superblock(const struct exofs_superblock *sb) {
    if (!sb) return false;
    bool v2 = exofs_magic_is(sb->magic, "EXOFS002") && sb->version == EXOFS_V2_VERSION;
    bool v3 = exofs_magic_is(sb->magic, "EXOFS003") && sb->version == EXOFS_V3_VERSION;
    bool v4 = exofs_magic_is(sb->magic, "EXOFS004") && sb->version == EXOFS_V4_VERSION;
    if ((!v2 && !v3 && !v4) ||
        sb->block_size != (v4 ? EXOFS_BLOCK_BYTES : SECTOR_SIZE) ||
        sb->total_sectors != (v4 ? EXOFS_DATA_END_LBA - EXOFS_BASE_LBA : EXOFS_SECTORS) ||
        sb->inode_table_start != EXOFS_BASE_LBA + 1 ||
        sb->inode_count != (v4 ? EXOFS_MAX_FILES : EXOFS_OLD_MAX_FILES) ||
        sb->inode_size != sizeof(struct exofs_inode) ||
        (sb->feature_flags != EXOFS_FEAT_OWNERSHIP &&
         sb->feature_flags != (EXOFS_FEAT_OWNERSHIP | EXOFS_FEAT_SHARDED)) ||
        sb->root_principal != 0 || sb->checksum != exofs_compute_sb_checksum(sb)) return false;
    uint32_t count = exofs_effective_shards(sb);
    uint32_t inode_sectors = v4 ? EXOFS_INODE_SECTORS : EXOFS_OLD_INODE_SECTORS;
    if (count == 0 || count > EXOFS_MAX_SHARDS || inode_sectors % count != 0 ||
        sb->data_start_sector != (v4 ? EXOFS_DATA_LBA :
                                  v3 ? EXOFS_V3_DATA_LBA(count) : EXOFS_V2_DATA_LBA))
        return false;
    struct exofs_shard_bounds bounds;
    for (uint32_t i = 0; i < count; i++) {
        if (!exofs_compute_shard_bounds(sb, i, &bounds)) return false;
    }
    return true;
}

/* The same CRC32 as exofs_crc32(), for the tables: 17 KiB with each commit, which bit by
 * bit would cost more than the write (365,000 cycles; this takes 17,000). Eight bytes at a
 * time, by eight tables made at the first call ("slicing by 8"); only a program that
 * mounts a filesystem has them. `words` is aligned and `bytes` a multiple of eight. */
static inline uint32_t exofs_crc32_words(const uint32_t *words, size_t bytes) {
    static uint32_t table[8][256];
    if (!table[0][1]) {
        for (uint32_t byte = 0; byte < 256; byte++) {
            uint32_t crc = byte;
            for (int bit = 0; bit < 8; bit++) crc = (crc >> 1) ^ (0xedb88320U & (0U - (crc & 1U)));
            table[0][byte] = crc;
        }
        for (uint32_t byte = 0; byte < 256; byte++)
            for (int i = 1; i < 8; i++)
                table[i][byte] = (table[i - 1][byte] >> 8) ^ table[0][table[i - 1][byte] & 255];
    }
    uint32_t crc = ~0U;
    for (size_t i = 0; i < bytes / sizeof(uint32_t); i += 2) {
        uint32_t low = crc ^ words[i], high = words[i + 1];
        crc = table[7][low & 255] ^ table[6][low >> 8 & 255] ^ table[5][low >> 16 & 255] ^ table[4][low >> 24] ^
              table[3][high & 255] ^ table[2][high >> 8 & 255] ^ table[1][high >> 16 & 255] ^ table[0][high >> 24];
    }
    return ~crc;
}

/* `copy` is a whole table copy in memory, aligned for its words: its header sector, then
 * `table_sectors` more. The checksum's own field counts as zero, and is left as it was. */
static inline uint32_t exofs_table_checksum(void *copy, uint32_t table_sectors) {
    struct exofs_table_header *header = (struct exofs_table_header *)copy;
    uint32_t stored = header->checksum;
    header->checksum = 0;
    uint32_t checksum = exofs_crc32_words((const uint32_t *)copy, ((size_t)table_sectors + 1) * SECTOR_SIZE);
    header->checksum = stored;
    return checksum;
}

/* Stamp the header of a table copy whose other sectors are already filled in. */
static inline void exofs_table_seal(void *copy, uint64_t generation, uint32_t shard_id,
                                    uint32_t table_sectors) {
    static const char magic[8] = {'E', 'X', 'O', 'T', 'B', 'L', '0', '3'};
    struct exofs_table_header *header = (struct exofs_table_header *)copy;
    for (size_t i = 0; i < sizeof(*header); i++) ((uint8_t *)copy)[i] = 0;
    for (size_t i = 0; i < sizeof(magic); i++) header->magic[i] = magic[i];
    header->generation = generation;
    header->shard_id = shard_id;
    header->table_sectors = table_sectors;
    header->checksum = exofs_table_checksum(copy, table_sectors);
}

/* A copy that was never written, was torn by a power loss, or belongs elsewhere is not valid. */
static inline bool exofs_table_valid(void *copy, uint32_t shard_id, uint32_t table_sectors) {
    const struct exofs_table_header *header = (const struct exofs_table_header *)copy;
    return exofs_magic_is(header->magic, "EXOTBL03") && header->generation != 0 &&
           header->shard_id == shard_id && header->table_sectors == table_sectors &&
           header->checksum == exofs_table_checksum(copy, table_sectors);
}

static inline bool exofs_validate_v1_superblock(const struct exofs_v1_superblock *sb) {
    return sb && exofs_magic_is(sb->magic, "EXOFS1\0") &&
           sb->base_lba == EXOFS_BASE_LBA && sb->file_count <= EXOFS_OLD_MAX_FILES;
}

static inline bool exofs_check_access(const struct exofs_entry *entry, uint64_t uid,
                                      uint64_t gid, uint16_t requested) {
    if (uid == 0) return true;
    uint16_t bits;
    if (uid == entry->owner_principal) bits = (entry->mode >> 6) & 7;
    else if (entry->group_principal != 0 && gid == entry->group_principal)
        bits = (entry->mode >> 3) & 7;
    else bits = entry->mode & 7;
    return (bits & requested) == requested;
}

/* A new entry at the directory's end, all zero but its name; NULL if the name is none, is
 * too long or is there already, or if the directory is full. */
static inline struct exofs_entry *exofs_new_entry(struct exofs_directory *dir, const char *name) {
    size_t len = 0;
    while (len < EXOFS_MAX_NAME && name[len]) len++;
    if (len == 0 || len == EXOFS_MAX_NAME || dir->file_count >= EXOFS_MAX_FILES) return NULL;
    for (uint32_t i = 0; i < dir->file_count; i++) {
        size_t j = 0;
        while (j < len && dir->entries[i].name[j] == name[j]) j++;
        if (j == len && dir->entries[i].name[j] == '\0') return NULL;
    }
    struct exofs_entry *entry = &dir->entries[dir->file_count++];
    *entry = (struct exofs_entry){0};
    for (size_t i = 0; i < len; i++) entry->name[i] = name[i];
    return entry;
}

/* A file that lies in one piece, as every one does in the formats before EXOFS004. */
static inline bool exofs_add_entry(struct exofs_directory *dir, const char *name,
                                   uint64_t start, uint64_t size, uint64_t sectors,
                                   uint64_t owner, uint64_t group, uint16_t mode,
                                   uint32_t data_start) {
    if (start < data_start || start >= EXOFS_END_LBA || sectors == 0 ||
        sectors > EXOFS_END_LBA - start || size > sectors * SECTOR_SIZE) return false;
    for (uint32_t i = 0; i < dir->file_count; i++) {
        const struct exofs_entry *old = &dir->entries[i];
        if (start < (uint64_t)old->start_lba + old->sector_count &&
            old->start_lba < start + sectors) return false;
    }
    struct exofs_entry *entry = exofs_new_entry(dir, name);
    if (!entry) return false;
    entry->start_lba = (uint32_t)start;
    entry->byte_size = (uint32_t)size;
    entry->sector_count = (uint32_t)sectors;
    entry->owner_principal = owner;
    entry->group_principal = group;
    entry->mode = mode;
    return true;
}

/* A v4 file: where its first block is and how many it has must agree with its size. That
 * the map leads through so many is exofs_check_map()'s to see. */
static inline bool exofs_add_v4_entry(struct exofs_directory *dir, const struct exofs_inode *inode,
                                      const struct exofs_shard_bounds *bounds) {
    uint64_t room = bounds->data_lba_end - bounds->data_lba_start;
    if (inode->size > room * SECTOR_SIZE ||
        inode->sector_count != (uint64_t)exofs_blocks_for(inode->size) * EXOFS_BLOCK_SECTORS) return false;
    if (inode->sector_count == 0 ? inode->start_sector != 0 :
        inode->start_sector < bounds->data_lba_start || inode->start_sector >= bounds->data_lba_end ||
        (inode->start_sector - EXOFS_DATA_LBA) % EXOFS_BLOCK_SECTORS != 0) return false;
    struct exofs_entry *entry = exofs_new_entry(dir, inode->name);
    if (!entry) return false;
    entry->start_lba = (uint32_t)inode->start_sector;
    entry->byte_size = (uint32_t)inode->size;
    entry->sector_count = (uint32_t)inode->sector_count;
    entry->owner_principal = inode->owner_principal;
    entry->group_principal = inode->group_principal;
    entry->mode = inode->mode;
    return true;
}

static inline bool exofs_add_inode(struct exofs_directory *dir, const struct exofs_inode *inode,
                                   uint32_t index, const struct exofs_superblock *sb) {
    if (inode->flags == 0) return true;
    bool v4 = sb->version == EXOFS_V4_VERSION;
    uint32_t inode_sectors = v4 ? EXOFS_INODE_SECTORS : EXOFS_OLD_INODE_SECTORS;
    uint32_t count = exofs_effective_shards(sb);
    if (count == 0 || count > EXOFS_MAX_SHARDS || index >= sb->inode_count ||
        inode_sectors % count != 0) return false;
    uint32_t owner_shard = index / (inode_sectors / count * EXOFS_INODES_PER_SECTOR);
    uint32_t name_shard;
    struct exofs_shard_bounds bounds;
    if (inode->flags != EXOFS_INODE_IN_USE || inode->name_len == 0 ||
        inode->name_len >= EXOFS_MAX_NAME || inode->name[inode->name_len] != '\0') return false;
    for (uint32_t i = 0; i < inode->name_len; i++)
        if (inode->name[i] == '\0') return false;
    if (!exofs_compute_shard_bounds(sb, owner_shard, &bounds) ||
        !exofs_route_shard(inode->name, count, &name_shard) || name_shard != owner_shard) return false;
    if (v4) return exofs_add_v4_entry(dir, inode, &bounds);
    return inode->start_sector >= bounds.data_lba_start &&
           inode->start_sector < bounds.data_lba_end &&
           inode->sector_count <= bounds.data_lba_end - inode->start_sector &&
           exofs_add_entry(dir, inode->name, inode->start_sector, inode->size,
                           inode->sector_count, inode->owner_principal,
                           inode->group_principal, inode->mode,
                           (uint32_t)sb->data_start_sector);
}

/* The map of blocks first..end-1 and the files from `first_file` on, which are all that
 * have blocks there, agree: each file's blocks are as many as it has and lead to a last
 * one, no block is two files' or comes twice, and every other block is free. */
static inline bool exofs_check_map(struct exofs_directory *dir, uint32_t first_file,
                                   uint32_t first, uint32_t end) {
    for (uint32_t b = first; b < end; b++) if (dir->map[b] & EXOFS_BLOCK_SEEN) return false;
    for (uint32_t i = first_file; i < dir->file_count; i++) {
        uint32_t left = dir->entries[i].sector_count / EXOFS_BLOCK_SECTORS;
        if (!left) continue;
        uint32_t block = exofs_lba_block(dir->entries[i].start_lba);
        while (left--) {
            /* The end that comes too early is no number, nor is where a free block leads, or
             * one that was seen before, whose entry has the mark in it. */
            if (block < first || block >= end) return false;
            uint32_t next = dir->map[block];
            dir->map[block] |= EXOFS_BLOCK_SEEN;
            block = next;
        }
        if (block != EXOFS_BLOCK_LAST) return false;
    }
    for (uint32_t b = first; b < end; b++) {
        if (!(dir->map[b] & EXOFS_BLOCK_SEEN) && dir->map[b] != EXOFS_BLOCK_FREE) return false;
        dir->map[b] &= (uint16_t)~EXOFS_BLOCK_SEEN;
    }
    return true;
}

/* The `place`-th block of a v4 file, which has that many. */
static inline uint32_t exofs_file_block(const struct exofs_directory *dir, const struct exofs_entry *file,
                                        uint32_t place) {
    uint32_t block = exofs_lba_block(file->start_lba);
    while (place--) block = dir->map[block];
    return block;
}

/* Where byte `offset` of a file lies, which has it: its sector, in `lba`, and how many of
 * the file's sectors lie one behind the other from there, counted up to `wanted`. */
static inline uint32_t exofs_file_run(const struct exofs_directory *dir, const struct exofs_entry *file,
                                      uint32_t offset, uint32_t wanted, uint32_t *lba) {
    uint32_t sector = offset / SECTOR_SIZE;
    if (dir->version != EXOFS_V4_VERSION) {
        *lba = file->start_lba + sector;
        uint32_t left = file->sector_count - sector;
        return left < wanted ? left : wanted;
    }
    uint32_t block = exofs_file_block(dir, file, sector / EXOFS_BLOCK_SECTORS);
    *lba = exofs_block_lba(block) + sector % EXOFS_BLOCK_SECTORS;
    uint32_t run = EXOFS_BLOCK_SECTORS - sector % EXOFS_BLOCK_SECTORS;
    for (; run < wanted && dir->map[block] == block + 1; block++) run += EXOFS_BLOCK_SECTORS;
    return run < wanted ? run : wanted;
}

static inline bool exofs_add_v1_entry(struct exofs_directory *dir,
                                      const struct exofs_v1_entry *entry) {
    uint64_t sectors = ((uint64_t)entry->byte_size + SECTOR_SIZE - 1) / SECTOR_SIZE;
    if (sectors == 0) sectors = 1;
    return exofs_add_entry(dir, entry->name, entry->start_lba, entry->byte_size,
                           sectors, 0, 0, 0444, EXOFS_BASE_LBA + 1);
}

#endif
