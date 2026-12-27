/* Fuzz target for the ExoFS mount code (exofs_load_directory_shard() in the SDK, and the
 * validation in core/exofs/exofs.h it calls): any bytes at all as the metadata sectors of
 * a filesystem. Each input is mounted whole and shard by shard, first as it is and then
 * with every checksum made right, so that what lies behind a checksum is reached too. The
 * sanitizers report a read or write outside the scratch frame; the checks below report a
 * directory that a filesystem worker or the shell could not safely act on. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../ports/outbound/exo_config.h"
#include "../../adapters/user/sdk/exo_user.h"

static int64_t fake_disk_read(cap_id_t cap, uint32_t lba, uint8_t count, void *buf);
#define sys_disk_read fake_disk_read
#include "../../adapters/user/sdk/exo_fs.h"

/* The most sectors a mount reads: the superblock, then the table copies of a filesystem
 * with one inode sector per shard. An input is those sectors; the rest of the disk is zero. */
#define METADATA_SECTORS (EXOFS_V3_DATA_LBA(EXOFS_INODE_SECTORS) - EXOFS_BASE_LBA)
#define METADATA_BYTES   (METADATA_SECTORS * SECTOR_SIZE)

static uint8_t disk[EXOFS_SECTORS * SECTOR_SIZE];
static uint8_t *scratch; /* one frame, allocated so that the sanitizer sees where it ends */

static uint8_t *sector(uint64_t lba) { return disk + (lba - EXOFS_BASE_LBA) * SECTOR_SIZE; }

/* A mount reads whole sectors of the filesystem into its one scratch frame, nothing else. */
static int64_t fake_disk_read(cap_id_t cap, uint32_t lba, uint8_t count, void *buf) {
    (void)cap;
    assert(count && lba >= EXOFS_BASE_LBA && (uint64_t)lba + count <= EXOFS_END_LBA);
    assert(buf == scratch && (size_t)count * SECTOR_SIZE <= ARCH_PAGE_SIZE);
    memcpy(buf, sector(lba), (size_t)count * SECTOR_SIZE);
    return 0;
}

static bool is_v1(void) { return exofs_magic_is((const char *)disk, "EXOFS1\0"); }

/* Where file data may begin: worked out here from the format alone, not taken from the
 * superblock field the mount code is supposed to have checked. */
static uint64_t first_data_lba(uint32_t shards) {
    const struct exofs_superblock *sb = (const struct exofs_superblock *)disk;
    if (is_v1()) return EXOFS_BASE_LBA + 1;
    return sb->version == EXOFS_V3_VERSION ? EXOFS_V3_DATA_LBA(shards) : EXOFS_V2_DATA_LBA;
}

/* What every user of a mounted directory relies on. `shard` is the one that was loaded. */
static void check_mounted(const struct exofs_directory *dir, uint32_t shard) {
    assert(dir->file_count <= EXOFS_MAX_FILES);
    assert(dir->shard_count >= 1 && dir->shard_count <= EXOFS_MAX_SHARDS);
    assert(dir->readonly || ((const struct exofs_superblock *)disk)->version == EXOFS_V3_VERSION);
    bool one_shard = shard != EXOFS_ALL_SHARDS && !is_v1();

    for (uint32_t i = 0; i < dir->file_count; i++) {
        const struct exofs_entry *entry = &dir->entries[i];
        uint64_t end = (uint64_t)entry->start_lba + entry->sector_count;
        assert(entry->name[0] && memchr(entry->name, '\0', EXOFS_MAX_NAME));
        assert(entry->sector_count > 0 && entry->start_lba >= first_data_lba(dir->shard_count) &&
               end <= EXOFS_END_LBA);
        assert(entry->byte_size <= (uint64_t)entry->sector_count * SECTOR_SIZE);
        if (one_shard) {
            uint32_t routed;
            assert(entry->start_lba >= dir->bounds.data_lba_start && end <= dir->bounds.data_lba_end);
            assert(exofs_route_shard(entry->name, dir->shard_count, &routed) && routed == shard);
        }
        for (uint32_t j = 0; j < i; j++) {
            const struct exofs_entry *other = &dir->entries[j];
            assert(strcmp(entry->name, other->name) != 0);
            assert(end <= other->start_lba ||
                   (uint64_t)other->start_lba + other->sector_count <= entry->start_lba);
        }
    }
}

/* Mount the whole filesystem, then each shard a filesystem could have and one it could
 * not. The whole mounts exactly when every shard does, and holds the same files. */
static void mount_every_way(void) {
    struct exofs_directory whole, part;
    uint64_t scratch_vaddr = (uint64_t)(uintptr_t)scratch;
    bool mounted = exofs_load_directory(1, scratch_vaddr, &whole);
    if (mounted) check_mounted(&whole, EXOFS_ALL_SHARDS);

    uint32_t files = 0;
    for (uint32_t shard = 0; shard <= EXOFS_MAX_SHARDS; shard++) {
        bool expected = mounted && shard < whole.shard_count;
        bool loaded = exofs_load_directory_shard(1, scratch_vaddr, &part, shard);
        if (!loaded) {
            assert(!expected);
            continue;
        }
        check_mounted(&part, shard);
        assert(part.shard_count > shard);
        if (mounted) {
            assert(expected && part.shard_count == whole.shard_count);
            files += part.file_count;
        }
    }
    if (mounted) assert(files == whole.file_count);
}

/* Give the superblock, and every table copy it then leads to, the checksum its bytes have. */
static void repair_checksums(void) {
    struct exofs_superblock *sb = (struct exofs_superblock *)disk;
    if (is_v1()) return;
    sb->checksum = exofs_compute_sb_checksum(sb);
    if (sb->version != EXOFS_V3_VERSION || !exofs_validate_superblock(sb)) return;
    for (uint32_t shard = 0; shard < exofs_effective_shards(sb); shard++) {
        struct exofs_shard_bounds bounds;
        assert(exofs_compute_shard_bounds(sb, shard, &bounds));
        for (uint32_t copy = 0; copy < EXOFS_TABLE_COPIES; copy++) {
            struct exofs_table_header *header =
                (struct exofs_table_header *)sector(bounds.copy_lba[copy]);
            header->checksum = exofs_table_checksum(header, (uint32_t)bounds.inode_lba_count);
        }
    }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    memset(disk, 0, METADATA_BYTES);
    memcpy(disk, data, size < METADATA_BYTES ? size : METADATA_BYTES);
    scratch = malloc(ARCH_PAGE_SIZE);
    assert(scratch);
    mount_every_way();
    repair_checksums();
    mount_every_way();
    free(scratch);
    return 0;
}

/* Half of all mutations are aimed. libFuzzer changes bytes anywhere in the input, and of
 * its 8,704 only a few dozen say where a file lies; left to itself it missed a file
 * outside its shard's sectors in 3 one-minute runs of 10. An aimed mutation takes one of
 * the places an inode or an EXOFS1 entry can be and gives it a new position, length or
 * size, from just before the filesystem to just past it, or gives an inode another one's
 * name. */
#ifndef FUZZ_SEED
size_t LLVMFuzzerMutate(uint8_t *data, size_t size, size_t max_size);

size_t LLVMFuzzerCustomMutator(uint8_t *data, size_t size, size_t max_size, unsigned int seed) {
    if (seed % 2 || max_size < METADATA_BYTES) return LLVMFuzzerMutate(data, size, max_size);
    if (size < METADATA_BYTES) memset(data + size, 0, METADATA_BYTES - size);

    enum { SLOTS = (METADATA_SECTORS - 1) * (SECTOR_SIZE / sizeof(struct exofs_inode)) };
    uint64_t random = seed * 0x9E3779B97F4A7C15ULL;
    uint8_t *inodes = data + SECTOR_SIZE;
    uint8_t *inode = inodes + (random >> 8) % SLOTS * sizeof(struct exofs_inode);
    uint8_t *v1_entry = data + offsetof(struct exofs_v1_superblock, entries) +
                        (random >> 8) % EXOFS_MAX_FILES * sizeof(struct exofs_v1_entry);
    enum { MARGIN = 4 }; /* sectors before the filesystem and past it that are tried too */
    uint64_t sectors = (random >> 24) % (EXOFS_SECTORS + 2 * MARGIN);
    uint64_t lba = EXOFS_BASE_LBA - MARGIN + sectors;
    uint64_t bytes = sectors * SECTOR_SIZE + (random >> 40) % 3 - 1;
    switch ((random >> 4) % 6) {
    case 0:
        memcpy(inode + offsetof(struct exofs_inode, start_sector), &lba, sizeof(lba));
        break;
    case 1:
        memcpy(inode + offsetof(struct exofs_inode, sector_count), &sectors, sizeof(sectors));
        break;
    case 2:
        memcpy(inode + offsetof(struct exofs_inode, size), &bytes, sizeof(bytes));
        break;
    case 3: {
        const uint8_t *other = inodes + (random >> 40) % SLOTS * sizeof(struct exofs_inode);
        size_t from = offsetof(struct exofs_inode, name_len);
        memmove(inode + from, other + from, sizeof(struct exofs_inode) - from);
        break;
    }
    case 4: /* the two fields of an EXOFS1 entry are 32 bits wide, low bytes first */
        memcpy(v1_entry + offsetof(struct exofs_v1_entry, start_lba), &lba, sizeof(uint32_t));
        break;
    default:
        memcpy(v1_entry + offsetof(struct exofs_v1_entry, byte_size), &bytes, sizeof(uint32_t));
    }
    return METADATA_BYTES;
}
#endif

#ifdef FUZZ_SEED
/* Built with -DFUZZ_SEED, this file is also the program that writes what the fuzzer
 * starts from:  <program> <seed directory>
 * One small filesystem of each kind a mount accepts, each mounted here first. */
static const char *const seed_files[] = {"readme.txt", "hello.elf", "a.txt", "notes"};
enum { SEED_FILES = sizeof(seed_files) / sizeof(seed_files[0]) };

static void format_v1(void) {
    struct exofs_v1_superblock *sb = (struct exofs_v1_superblock *)disk;
    *sb = (struct exofs_v1_superblock){.magic = "EXOFS1", .file_count = SEED_FILES,
                                       .base_lba = EXOFS_BASE_LBA};
    for (uint32_t i = 0; i < SEED_FILES; i++) {
        strcpy(sb->entries[i].name, seed_files[i]);
        sb->entries[i].start_lba = EXOFS_BASE_LBA + 1 + 2 * i;
        sb->entries[i].byte_size = SECTOR_SIZE + 1 + i;
    }
}

/* EXOFS002 or EXOFS003 with `shards` shards; `shards` 1 is the unsharded layout. */
static void format(uint32_t version, uint32_t shards) {
    struct exofs_superblock *sb = (struct exofs_superblock *)disk;
    *sb = (struct exofs_superblock){
        .magic = {'E', 'X', 'O', 'F', 'S', '0', '0', (char)('0' + version)},
        .version = version, .block_size = SECTOR_SIZE, .total_sectors = EXOFS_SECTORS,
        .inode_table_start = EXOFS_BASE_LBA + 1, .inode_count = EXOFS_MAX_FILES,
        .inode_size = sizeof(struct exofs_inode),
        .data_start_sector = version == EXOFS_V3_VERSION ? EXOFS_V3_DATA_LBA(shards)
                                                         : EXOFS_V2_DATA_LBA,
        .feature_flags = EXOFS_FEAT_OWNERSHIP | (shards > 1 ? EXOFS_FEAT_SHARDED : 0),
        .shard_count = shards > 1 ? shards : 0,
    };
    sb->checksum = exofs_compute_sb_checksum(sb);

    for (uint32_t shard = 0; shard < shards; shard++) {
        struct exofs_shard_bounds bounds;
        assert(exofs_compute_shard_bounds(sb, shard, &bounds));
        /* The shard's files, in the first table copy (v3) or in the one table (v2). */
        uint8_t *table = sector(version == EXOFS_V3_VERSION ? bounds.copy_lba[0] + 1
                                                            : bounds.inode_lba_start);
        struct exofs_inode *inode = (struct exofs_inode *)table;
        uint64_t next_lba = bounds.data_lba_start;
        for (uint32_t i = 0; i < SEED_FILES; i++) {
            uint32_t routed;
            assert(exofs_route_shard(seed_files[i], shards, &routed));
            if (routed != shard) continue;
            *inode = (struct exofs_inode){.owner_principal = 1000, .size = SECTOR_SIZE + 1 + i,
                .start_sector = next_lba, .sector_count = 2, .flags = EXOFS_INODE_IN_USE,
                .mode = 0644, .name_len = (uint16_t)strlen(seed_files[i])};
            strcpy(inode->name, seed_files[i]);
            next_lba += 2;
            inode++;
        }
        if (version != EXOFS_V3_VERSION) continue;
        /* Two valid copies, the first the live one, as after an even number of commits. */
        size_t inode_bytes = (size_t)bounds.inode_lba_count * SECTOR_SIZE;
        memcpy(sector(bounds.copy_lba[1] + 1), table, inode_bytes);
        exofs_table_seal(sector(bounds.copy_lba[0]), 2, shard, (uint32_t)bounds.inode_lba_count);
        exofs_table_seal(sector(bounds.copy_lba[1]), 1, shard, (uint32_t)bounds.inode_lba_count);
    }
}

static void write_seed(const char *directory, const char *name) {
    char path[512];
    struct exofs_directory dir;
    scratch = malloc(ARCH_PAGE_SIZE);
    assert(scratch && exofs_load_directory(1, (uint64_t)(uintptr_t)scratch, &dir) &&
           dir.file_count == SEED_FILES);
    mount_every_way();
    free(scratch);
    assert(snprintf(path, sizeof(path), "%s/%s", directory, name) < (int)sizeof(path));
    FILE *file = fopen(path, "wb");
    assert(file && fwrite(disk, METADATA_BYTES, 1, file) == 1 && fclose(file) == 0);
    memset(disk, 0, METADATA_BYTES);
}

int main(int argc, char **argv) {
    assert(argc == 2);
    format_v1();
    write_seed(argv[1], "exofs1");
    for (uint32_t version = EXOFS_V2_VERSION; version <= EXOFS_V3_VERSION; version++) {
        for (uint32_t shards = 1; shards <= EXOFS_INODE_SECTORS; shards *= 2) {
            char name[32];
            snprintf(name, sizeof(name), "exofs00%u-%u-shards", (unsigned)version, (unsigned)shards);
            format(version, shards);
            write_seed(argv[1], name);
        }
    }
    return 0;
}
#endif
