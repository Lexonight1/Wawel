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
#include "../../adapters/user/sdk/exo_util.h"

static int64_t fake_disk_read(cap_id_t cap, uint32_t lba, uint8_t count, void *buf);
#define sys_disk_read fake_disk_read
/* The same, and the sanitizer looks at a whole range at once: most of a run was this loop. */
#define exo_memset memset
#define exo_memcpy memcpy
#include "../../adapters/user/sdk/exo_fs.h"

/* The most sectors a mount reads: the superblock, then the table copies of a filesystem
 * with the most shards. An input is those sectors; the rest of the disk is zero. */
#define METADATA_SECTORS (1 + EXOFS_TABLE_COPIES * (EXOFS_MAX_SHARDS + EXOFS_INODE_SECTORS + EXOFS_MAP_SECTORS))
#define METADATA_BYTES   (METADATA_SECTORS * SECTOR_SIZE)

static uint8_t disk[EXOFS_SECTORS * SECTOR_SIZE];
static uint8_t *scratch; /* the caller's pages, allocated so that the sanitizer sees where they end */

static void make_scratch(void) {
    scratch = malloc(EXOFS_TABLE_MAX_BYTES);
    assert(scratch);
}

static uint8_t *sector(uint64_t lba) { return disk + (lba - EXOFS_BASE_LBA) * SECTOR_SIZE; }

/* A mount reads whole sectors of the filesystem into its scratch pages, nothing else. */
static int64_t fake_disk_read(cap_id_t cap, uint32_t lba, uint8_t count, void *buf) {
    (void)cap;
    assert(count && lba >= EXOFS_BASE_LBA && (uint64_t)lba + count <= EXOFS_END_LBA);
    assert(buf == scratch && (size_t)count * SECTOR_SIZE <= EXOFS_TABLE_MAX_BYTES);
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

/* The blocks of a mounted EXOFS004: every file has as many as its size needs, all in its
 * shard's part, none of them another's, and no other block of what was loaded is taken. */
static void check_blocks(const struct exofs_directory *dir, uint32_t shard) {
    static uint8_t taken[EXOFS_BLOCKS];
    memset(taken, 0, sizeof(taken));
    uint32_t part = EXOFS_BLOCKS / dir->shard_count;
    for (uint32_t i = 0; i < dir->file_count; i++) {
        const struct exofs_entry *entry = &dir->entries[i];
        uint32_t home, blocks = entry->byte_size / 4096 + (entry->byte_size % 4096 != 0);
        assert(exofs_route_shard(entry->name, dir->shard_count, &home));
        assert(shard == EXOFS_ALL_SHARDS || home == shard);
        assert(entry->sector_count == blocks * 8);
        if (!blocks) {
            assert(entry->start_lba == 0);
            continue;
        }
        assert(entry->start_lba >= 2048 && entry->start_lba % 8 == 0);
        uint32_t block = (entry->start_lba - 2048) / 8;
        for (uint32_t n = 0; n < blocks; n++) {
            assert(block < EXOFS_BLOCKS && block / part == home && !taken[block]++);
            block = dir->map[block];
        }
        assert(block == EXOFS_BLOCK_LAST);
    }
    uint32_t first = shard == EXOFS_ALL_SHARDS ? 0 : shard * part;
    uint32_t end = shard == EXOFS_ALL_SHARDS ? EXOFS_BLOCKS : first + part;
    for (uint32_t b = first; b < end; b++) assert(taken[b] || dir->map[b] == EXOFS_BLOCK_FREE);
}

/* What every user of a mounted directory relies on. `shard` is the one that was loaded. */
static void check_mounted(const struct exofs_directory *dir, uint32_t shard) {
    assert(dir->file_count <= EXOFS_MAX_FILES);
    assert(dir->shard_count >= 1 && dir->shard_count <= EXOFS_MAX_SHARDS);
    bool v4 = !is_v1() && ((const struct exofs_superblock *)disk)->version == EXOFS_V4_VERSION;
    assert(dir->readonly == !v4);
    if (v4) check_blocks(dir, shard);
    bool one_shard = shard != EXOFS_ALL_SHARDS && !is_v1();

    for (uint32_t i = 0; i < dir->file_count; i++) {
        const struct exofs_entry *entry = &dir->entries[i];
        uint64_t end = (uint64_t)entry->start_lba + entry->sector_count;
        assert(entry->name[0] && memchr(entry->name, '\0', EXOFS_MAX_NAME));
        for (uint32_t j = 0; j < i; j++) assert(strcmp(entry->name, dir->entries[j].name) != 0);
        if (v4) continue;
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
            assert(end <= other->start_lba ||
                   (uint64_t)other->start_lba + other->sector_count <= entry->start_lba);
        }
    }
}

/* Mount the whole filesystem, then each shard a filesystem could have and one it could
 * not. The whole mounts exactly when every shard does, and holds the same files. */
static void mount_every_way(void) {
    static struct exofs_directory whole, part;
    bool mounted = exofs_load_directory(1, scratch, &whole);
    if (mounted) check_mounted(&whole, EXOFS_ALL_SHARDS);

    uint32_t files = 0;
    for (uint32_t shard = 0; shard <= EXOFS_MAX_SHARDS; shard++) {
        bool expected = mounted && shard < whole.shard_count;
        bool loaded = exofs_load_directory_shard(1, scratch, &part, shard);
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
    if (sb->version < EXOFS_V3_VERSION || !exofs_validate_superblock(sb)) return;
    for (uint32_t shard = 0; shard < exofs_effective_shards(sb); shard++) {
        struct exofs_shard_bounds bounds;
        assert(exofs_compute_shard_bounds(sb, shard, &bounds));
        for (uint32_t copy = 0; copy < EXOFS_TABLE_COPIES; copy++) {
            struct exofs_table_header *header =
                (struct exofs_table_header *)sector(bounds.copy_lba[copy]);
            header->checksum = exofs_table_checksum(header, (uint32_t)bounds.table_sectors);
        }
    }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    memset(disk, 0, METADATA_BYTES);
    memcpy(disk, data, size < METADATA_BYTES ? size : METADATA_BYTES);
    make_scratch();
    mount_every_way();
    repair_checksums();
    mount_every_way();
    free(scratch);
    return 0;
}

/* Filesystems as they may be found on a disk: what the fuzzer starts from. */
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

/* EXOFS002 to EXOFS004 with `shards` shards; `shards` 1 is the unsharded layout. In
 * EXOFS004 the files of a shard have no block, one, two and three, and take turns. */
static void format(uint32_t version, uint32_t shards) {
    bool v4 = version == EXOFS_V4_VERSION;
    struct exofs_superblock *sb = (struct exofs_superblock *)disk;
    *sb = (struct exofs_superblock){
        .magic = {'E', 'X', 'O', 'F', 'S', '0', '0', (char)('0' + version)},
        .version = version, .block_size = v4 ? EXOFS_BLOCK_BYTES : SECTOR_SIZE,
        .total_sectors = v4 ? EXOFS_DATA_END_LBA - EXOFS_BASE_LBA : EXOFS_SECTORS,
        .inode_table_start = EXOFS_BASE_LBA + 1, .inode_count = v4 ? EXOFS_MAX_FILES : EXOFS_OLD_MAX_FILES,
        .inode_size = sizeof(struct exofs_inode),
        .data_start_sector = v4 ? EXOFS_DATA_LBA :
                             version == EXOFS_V3_VERSION ? EXOFS_V3_DATA_LBA(shards) : EXOFS_V2_DATA_LBA,
        .feature_flags = EXOFS_FEAT_OWNERSHIP | (shards > 1 ? EXOFS_FEAT_SHARDED : 0),
        .shard_count = shards > 1 ? shards : 0,
    };
    sb->checksum = exofs_compute_sb_checksum(sb);

    for (uint32_t shard = 0; shard < shards; shard++) {
        struct exofs_shard_bounds bounds;
        assert(exofs_compute_shard_bounds(sb, shard, &bounds));
        /* The shard's files, in the first table copy or in the one table of EXOFS002. */
        uint8_t *table = sector(version == EXOFS_V2_VERSION ? bounds.inode_lba_start : bounds.copy_lba[0] + 1);
        struct exofs_inode *inode = (struct exofs_inode *)table;
        uint16_t *map = (uint16_t *)(table + bounds.inode_lba_count * SECTOR_SIZE);
        for (uint32_t b = 0; v4 && b < EXOFS_BLOCKS / shards; b++) map[b] = EXOFS_BLOCK_FREE;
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
            if (v4) {
                inode->size = i * EXOFS_BLOCK_BYTES - (i ? i - 1 : 0);
                inode->sector_count = i * EXOFS_BLOCK_SECTORS;
                inode->start_sector = i ? bounds.data_lba_start + i * EXOFS_BLOCK_SECTORS : 0;
                uint32_t first = exofs_lba_block(bounds.data_lba_start);
                for (uint32_t n = 0; n < i; n++)
                    map[i + n * SEED_FILES] = (uint16_t)(n + 1 == i ? EXOFS_BLOCK_LAST
                                                                   : first + i + (n + 1) * SEED_FILES);
            }
            inode++;
        }
        if (version == EXOFS_V2_VERSION) continue;
        /* Two valid copies, the first the live one, as after an even number of commits. */
        memcpy(sector(bounds.copy_lba[1] + 1), table, (size_t)bounds.table_sectors * SECTOR_SIZE);
        exofs_table_seal(sector(bounds.copy_lba[0]), 2, shard, (uint32_t)bounds.table_sectors);
        exofs_table_seal(sector(bounds.copy_lba[1]), 1, shard, (uint32_t)bounds.table_sectors);
    }
}

/* Half of all mutations are aimed. libFuzzer changes bytes anywhere in the input, and of
 * its 41,472 only a few hundred say where a file lies; left to itself it missed a file
 * outside its shard's sectors in 3 one-minute runs of 10. An aimed mutation takes a shard's
 * table (or an EXOFS1 entry) and gives one of its first files a new position, length or
 * size, from just before where data may lie to just past it, or another one's name, or
 * gives a block near those files, or near an edge of the shard, a new entry in the map, or
 * leads a file on into another. Half of them start from a filesystem that is whole: of the
 * inputs a run collects only one in thirty still mounts, and what a check misses shows
 * only in one that does. */
#ifndef FUZZ_SEED
size_t LLVMFuzzerMutate(uint8_t *data, size_t size, size_t max_size);

static uint64_t random_state;
static uint32_t pick(uint32_t below) {
    random_state ^= random_state << 13;
    random_state ^= random_state >> 7;
    random_state ^= random_state << 17;
    return (uint32_t)((random_state >> 20) % below);
}

enum { MARGIN = 4 }; /* sectors before the filesystem and past it that are tried too */

static void mutate_v1(uint8_t *data) {
    uint8_t *entry = data + offsetof(struct exofs_v1_superblock, entries) +
                     pick(EXOFS_OLD_MAX_FILES) * sizeof(struct exofs_v1_entry);
    uint32_t sectors = pick(EXOFS_SECTORS + 2 * MARGIN), lba = EXOFS_BASE_LBA - MARGIN + sectors;
    uint32_t bytes = sectors * SECTOR_SIZE + pick(3) - 1;
    if (pick(2)) memcpy(entry + offsetof(struct exofs_v1_entry, start_lba), &lba, sizeof(lba));
    else memcpy(entry + offsetof(struct exofs_v1_entry, byte_size), &bytes, sizeof(bytes));
}

static uint32_t near(uint32_t at) { return at - 2 + pick(5); }

/* A number for a block: one that is no block's, or one near the shard's files or edges. */
static uint32_t pick_block(uint32_t first, uint32_t end) {
    switch (pick(5)) {
    case 0: return pick(2) ? EXOFS_BLOCK_LAST : EXOFS_BLOCK_FREE;
    case 1: return near(first);
    case 2: return near(end);
    case 3: return (first + pick(16)) | EXOFS_BLOCK_SEEN;
    default: return first + pick(16);
    }
}

/* A shard's live map in an input, and in it the place of a block that some file has. */
static uint16_t *live_map(uint8_t *data, const struct exofs_superblock *sb, uint32_t shard, uint32_t *first) {
    struct exofs_shard_bounds bounds;
    assert(exofs_compute_shard_bounds(sb, shard, &bounds));
    *first = exofs_lba_block(bounds.data_lba_start);
    return (uint16_t *)(data + (bounds.copy_lba[0] + 1 + bounds.inode_lba_count - EXOFS_BASE_LBA) * SECTOR_SIZE);
}
static uint32_t pick_used(const uint16_t *map) {
    uint32_t which = pick(16);
    for (int tries = 0; tries < 32 && map[which] == EXOFS_BLOCK_FREE; tries++) which = pick(16);
    return which;
}

/* A file led on to where another one lies, in its shard or in one before it, and its own
 * block let go: two changes that mean nothing one without the other. */
static void lead_astray(uint8_t *data, const struct exofs_superblock *sb) {
    uint32_t shard = pick(exofs_effective_shards(sb)), first, other_first;
    uint16_t *map = live_map(data, sb, shard, &first);
    const uint16_t *other = live_map(data, sb, pick(2) ? shard : pick(shard + 1), &other_first);
    uint32_t which = pick_used(map), next = map[which];
    map[which] = (uint16_t)(other_first + pick_used(other));
    if (next >= first && next - first < EXOFS_BLOCKS / exofs_effective_shards(sb)) map[next - first] = EXOFS_BLOCK_FREE;
}

static void mutate_table(uint8_t *data, const struct exofs_superblock *sb) {
    struct exofs_shard_bounds bounds;
    bool v4 = sb->version == EXOFS_V4_VERSION;
    if (!exofs_compute_shard_bounds(sb, pick(exofs_effective_shards(sb)), &bounds)) return;
    uint64_t lba_of_table = sb->version == EXOFS_V2_VERSION ? bounds.inode_lba_start
                                                            : bounds.copy_lba[pick(8) == 0] + 1;
    uint8_t *table = data + (lba_of_table - EXOFS_BASE_LBA) * SECTOR_SIZE;
    uint32_t slots = (uint32_t)bounds.inode_lba_count * EXOFS_INODES_PER_SECTOR;
    struct exofs_inode inode, other;
    uint8_t *place = table + pick(slots < 8 ? slots : 8) * sizeof(inode);
    memcpy(&inode, place, sizeof(inode));
    memcpy(&other, table + pick(slots) * sizeof(other), sizeof(other));
    uint32_t first = exofs_lba_block(bounds.data_lba_start), end = exofs_lba_block(bounds.data_lba_end);
    uint32_t sectors = v4 ? pick(8) * 8 : pick(EXOFS_SECTORS + 2 * MARGIN);
    uint16_t *map = (uint16_t *)(table + bounds.inode_lba_count * SECTOR_SIZE);
    switch (pick(v4 ? 7 : 4)) {
    case 0:
        inode.start_sector = !v4 ? EXOFS_BASE_LBA - MARGIN + sectors :
                             pick(2) ? exofs_block_lba(pick_block(first, end)) : near((uint32_t)inode.start_sector);
        break;
    case 1:
        inode.sector_count = sectors;
        break;
    case 2:
        inode.size = (uint64_t)sectors * SECTOR_SIZE + pick(3) - 1;
        break;
    case 3: /* another file's name */
        inode.name_len = other.name_len;
        memcpy(inode.name, other.name, sizeof(inode.name));
        break;
    case 4: /* a length and the size that goes with it */
        inode.sector_count = sectors;
        inode.size = sectors ? (uint64_t)sectors * SECTOR_SIZE - pick(EXOFS_BLOCK_BYTES) : 0;
        if (!sectors) inode.start_sector = 0;
        break;
    default:
        map[pick(4) ? pick(16) : end - first - 1 - pick(2)] = (uint16_t)pick_block(first, end);
    }
    memcpy(place, &inode, sizeof(inode));
}

size_t LLVMFuzzerCustomMutator(uint8_t *data, size_t size, size_t max_size, unsigned int seed) {
    if (seed % 2 || max_size < METADATA_BYTES) return LLVMFuzzerMutate(data, size, max_size);
    if (size < METADATA_BYTES) memset(data + size, 0, METADATA_BYTES - size);
    random_state = (seed + 1ULL) * 0x9E3779B97F4A7C15ULL;
    if (pick(2)) {
        uint32_t version = EXOFS_V2_VERSION + pick(5); /* mostly the one that is written */
        if (version > EXOFS_V4_VERSION) version = EXOFS_V4_VERSION;
        memset(disk, 0, METADATA_BYTES);
        format(version, 1U << pick(version == EXOFS_V4_VERSION ? 4 : 3));
        memcpy(data, disk, METADATA_BYTES);
    }
    struct exofs_superblock sb;
    memcpy(&sb, data, sizeof(sb));
    sb.checksum = exofs_compute_sb_checksum(&sb);
    for (uint32_t times = pick(3) ? 1 : 2 + pick(2); times; times--) {
        if (!exofs_validate_superblock(&sb)) mutate_v1(data);
        else if (sb.version == EXOFS_V4_VERSION && pick(4) == 0) lead_astray(data, &sb);
        else mutate_table(data, &sb);
    }
    return METADATA_BYTES;
}
#endif

#ifdef FUZZ_SEED
/* Built with -DFUZZ_SEED, this file is also the program that writes what the fuzzer
 * starts from:  <program> <seed directory>
 * One small filesystem of each kind a mount accepts, each mounted here first. */
static void write_seed(const char *directory, const char *name) {
    char path[512];
    static struct exofs_directory dir;
    make_scratch();
    assert(exofs_load_directory(1, scratch, &dir) && dir.file_count == SEED_FILES);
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
    for (uint32_t version = EXOFS_V2_VERSION; version <= EXOFS_V4_VERSION; version++) {
        uint32_t most = version == EXOFS_V4_VERSION ? EXOFS_MAX_SHARDS : EXOFS_OLD_INODE_SECTORS;
        for (uint32_t shards = 1; shards <= most; shards *= 2) {
            char name[32];
            snprintf(name, sizeof(name), "exofs00%u-%u-shards", (unsigned)version, (unsigned)shards);
            format(version, shards);
            write_seed(argv[1], name);
        }
    }
    return 0;
}
#endif
