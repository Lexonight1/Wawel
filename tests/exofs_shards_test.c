/* Host test of the format itself (core/exofs/exofs.h): where each version has its tables
 * and its data, which superblocks, table copies, files and block maps are accepted, and
 * where a file's bytes are found.
 * Run: build/exofs_shards_test */
#include <assert.h>
#include <string.h>
#include "exofs/exofs.h"

static struct exofs_superblock v4_superblock(uint32_t shards) {
    struct exofs_superblock sb = {
        .magic = {'E', 'X', 'O', 'F', 'S', '0', '0', '4'},
        .version = EXOFS_V4_VERSION, .block_size = 4096,
        .total_sectors = EXOFS_DATA_END_LBA - EXOFS_BASE_LBA, .inode_table_start = EXOFS_BASE_LBA + 1,
        .inode_count = 64, .inode_size = sizeof(struct exofs_inode), .data_start_sector = 2048,
        .feature_flags = EXOFS_FEAT_OWNERSHIP | (shards > 1 ? EXOFS_FEAT_SHARDED : 0),
        .shard_count = shards > 1 ? shards : 0,
    };
    sb.checksum = exofs_compute_sb_checksum(&sb);
    return sb;
}

/* EXOFS004: per shard two copies of [header, inodes, map], all before the shell's place,
 * and the data in an area of its own, in equal parts of whole blocks. */
static void test_v4_geometry(void) {
    for (uint32_t shards = 1; shards <= 8; shards *= 2) {
        struct exofs_superblock sb = v4_superblock(shards), bad;
        struct exofs_shard_bounds bounds;
        assert(exofs_validate_superblock(&sb));
        uint64_t next = EXOFS_BASE_LBA + 1;
        for (uint32_t i = 0; i < shards; i++) {
            assert(exofs_compute_shard_bounds(&sb, i, &bounds));
            assert(bounds.inode_idx_start == i * 64 / shards && bounds.inode_idx_count == 64 / shards);
            assert(bounds.inode_lba_count == 16 / shards && bounds.table_sectors == 32 / shards);
            for (uint32_t copy = 0; copy < 2; copy++, next += 1 + 32 / shards)
                assert(bounds.copy_lba[copy] == next);
            assert(bounds.data_lba_start == 2048 + i * (32768 / shards));
            assert(bounds.data_lba_end == 2048 + (i + 1) * (32768 / shards));
        }
        assert(next <= EXOFS_END_LBA && !exofs_compute_shard_bounds(&sb, shards, &bounds));

        /* Each field is the format's or the superblock is refused, its checksum right or not. */
#define REFUSED(change) do { bad = sb; bad.change; assert(!exofs_validate_superblock(&bad)); \
            bad.checksum = exofs_compute_sb_checksum(&bad); assert(!exofs_validate_superblock(&bad)); } while (0)
        REFUSED(magic[7] = '3');
        REFUSED(version = EXOFS_V3_VERSION);
        REFUSED(block_size = SECTOR_SIZE);
        REFUSED(total_sectors = EXOFS_SECTORS);
        REFUSED(total_sectors += 8);
        REFUSED(inode_table_start++);
        REFUSED(inode_count = EXOFS_OLD_MAX_FILES);
        REFUSED(inode_size = 64);
        REFUSED(data_start_sector = EXOFS_V3_DATA_LBA(1));
        REFUSED(data_start_sector += 8);
        REFUSED(feature_flags |= 4);
        REFUSED(root_principal = 1);
        if (shards > 1) REFUSED(shard_count = 3);
        if (shards > 1) REFUSED(shard_count = 16);
#undef REFUSED
        bad = sb;
        bad.reserved[371] ^= 1;
        assert(!exofs_validate_superblock(&bad));
    }
}

static struct exofs_directory dir;

static bool add(const char *name, uint64_t start, uint64_t size, uint64_t sectors, uint32_t index,
                const struct exofs_superblock *sb) {
    struct exofs_inode inode = {.start_sector = start, .size = size, .sector_count = sectors,
                                .flags = EXOFS_INODE_IN_USE, .mode = 0600, .name_len = (uint16_t)strlen(name)};
    strcpy(inode.name, name);
    return exofs_add_inode(&dir, &inode, index, sb);
}

static void test_v4_files(void) {
    struct exofs_superblock sb = v4_superblock(1);
    dir = (struct exofs_directory){.version = EXOFS_V4_VERSION};
    assert(add("empty", 0, 0, 0, 0, &sb) && add("one", 2048, 1, 8, 1, &sb));
    assert(add("whole", 2056, 4096, 8, 2, &sb) && add("two", 2064, 4097, 16, 63, &sb));
    assert(dir.file_count == 4 && dir.entries[3].start_lba == 2064 && dir.entries[3].byte_size == 4097 &&
           dir.entries[3].sector_count == 16);
    assert(!add("empty", 0, 0, 0, 4, &sb));       /* there already */
    assert(!add("a", 2048, 0, 0, 4, &sb));        /* an empty file has no first block, */
    assert(!add("a", 2048, 0, 8, 4, &sb));        /* and no blocks */
    assert(!add("a", 0, 1, 8, 4, &sb));           /* any other has one, */
    assert(!add("a", 2049, 1, 8, 4, &sb));        /* which starts where blocks do, */
    assert(!add("a", 2040, 1, 8, 4, &sb) && !add("a", EXOFS_DATA_END_LBA, 1, 8, 4, &sb));
    assert(!add("a", 2048, 4097, 8, 4, &sb));     /* and as many as its size needs */
    assert(!add("a", 2048, 4096, 16, 4, &sb));
    assert(!add("a", 2048, (1ULL << 32) + 1, 8, 4, &sb) && !add("a", 2048, UINT64_MAX, 0, 4, &sb));
    assert(!add("a", 2048, 1, (1ULL << 32) + 8, 4, &sb));
    assert(!add("a", 2048, 1, 8, 64, &sb));       /* no such place in the table */
    assert(dir.file_count == 4);
    assert(add("last", EXOFS_DATA_END_LBA - 8, 1, 8, 4, &sb));
    dir.file_count = EXOFS_MAX_FILES;
    assert(!add("a", 0, 0, 0, 5, &sb));

    /* A file's first block is in the part of the shard its name belongs to. */
    sb = v4_superblock(8);
    uint32_t shard;
    dir.file_count = 0;
    assert(exofs_route_shard("foo", 8, &shard));
    uint32_t start = 2048 + shard * 4096;
    assert(!add("foo", start - 8, 1, 8, shard * 8, &sb) && !add("foo", start + 4096, 1, 8, shard * 8, &sb));
    assert(!add("foo", start, 1, 8, (shard + 1) % 8 * 8, &sb));
    assert(!add("foo", start, 4096 * 512 + 1, 4096 + 8, shard * 8, &sb));
    assert(add("foo", start, 4096 * 512, 4096, shard * 8 + 7, &sb));
}

/* Blocks 10 to 19 and two files of them: 12, 13, 14, 18 and 11. */
static void make_map(void) {
    dir = (struct exofs_directory){.version = EXOFS_V4_VERSION, .file_count = 4};
    for (uint32_t b = 0; b < EXOFS_BLOCKS; b++) dir.map[b] = EXOFS_BLOCK_FREE;
    dir.entries[0] = (struct exofs_entry){.start_lba = exofs_block_lba(3), .sector_count = 8}; /* not asked about */
    dir.entries[1] = (struct exofs_entry){.start_lba = exofs_block_lba(12), .sector_count = 32, .byte_size = 13000};
    dir.entries[2] = (struct exofs_entry){0};
    dir.entries[3] = (struct exofs_entry){.start_lba = exofs_block_lba(11), .sector_count = 8, .byte_size = 1};
    dir.map[12] = 13; dir.map[13] = 14; dir.map[14] = 18; dir.map[18] = EXOFS_BLOCK_LAST;
    dir.map[11] = EXOFS_BLOCK_LAST;
}

static void test_map(void) {
    static uint16_t before[EXOFS_BLOCKS];
    make_map();
    memcpy(before, dir.map, sizeof(before));
    assert(exofs_check_map(&dir, 1, 10, 20));
    assert(memcmp(before, dir.map, sizeof(before)) == 0); /* and leaves no mark */
    assert(!exofs_check_map(&dir, 0, 10, 20)); /* a file whose block is elsewhere */
    static const struct { uint32_t block, value; } wrong[] = {
        {13, EXOFS_BLOCK_LAST}, /* ends early */
        {14, EXOFS_BLOCK_FREE}, /* leads to nothing */
        {18, 19},               /* goes on too long */
        {18, EXOFS_BLOCK_FREE}, /* and ends in nothing */
        {13, 12},               /* goes round */
        {14, 11},               /* another file's */
        {14, 20}, {14, 9},      /* outside */
        {14, 0x8012}, {16, 0x8000 | EXOFS_BLOCK_FREE}, /* the mark of the check itself */
        {16, 17}, {16, EXOFS_BLOCK_LAST}, /* taken, and no file's */
        {19, 0}, {10, 0},
    };
    for (uint32_t i = 0; i < sizeof(wrong) / sizeof(wrong[0]); i++) {
        make_map();
        dir.map[wrong[i].block] = (uint16_t)wrong[i].value;
        assert(!exofs_check_map(&dir, 1, 10, 20));
    }
    for (uint32_t outside = 9; outside <= 20; outside += 11) { /* another shard's, where it would end well */
        make_map();
        dir.map[14] = (uint16_t)outside;
        dir.map[18] = EXOFS_BLOCK_FREE;
        dir.map[outside] = EXOFS_BLOCK_LAST;
        assert(!exofs_check_map(&dir, 1, 10, 20));
    }
    make_map();
    dir.entries[3].start_lba = exofs_block_lba(13); /* into the middle of another */
    dir.map[11] = EXOFS_BLOCK_FREE;
    assert(!exofs_check_map(&dir, 1, 10, 20));
    dir.entries[3].start_lba = exofs_block_lba(18); /* or at its last, which ends there too */
    for (uint32_t b = 0; b < EXOFS_BLOCKS; b++) dir.map[b] &= (uint16_t)~EXOFS_BLOCK_SEEN;
    assert(!exofs_check_map(&dir, 1, 10, 20));
}

static void test_where_bytes_lie(void) {
    make_map();
    const struct exofs_entry *file = &dir.entries[1];
    static const uint32_t blocks[] = {12, 13, 14, 18};
    for (uint32_t i = 0; i < 4; i++) assert(exofs_file_block(&dir, file, i) == blocks[i]);
    uint32_t lba;
    assert(exofs_file_run(&dir, file, 0, 7, &lba) == 7 && lba == exofs_block_lba(12));
    assert(exofs_file_run(&dir, file, 0, 100, &lba) == 24 && lba == exofs_block_lba(12));
    assert(exofs_file_run(&dir, file, 4095, 7, &lba) == 7 && lba == exofs_block_lba(12) + 7);
    assert(exofs_file_run(&dir, file, 2 * 4096 + 1024, 7, &lba) == 6 && lba == exofs_block_lba(14) + 2);
    assert(exofs_file_run(&dir, file, 3 * 4096 + 512, 100, &lba) == 7 && lba == exofs_block_lba(18) + 1);
    /* In the older formats it is where it starts, and on. */
    struct exofs_directory old = {.version = EXOFS_V3_VERSION};
    struct exofs_entry piece = {.start_lba = 200, .sector_count = 9, .byte_size = 4600};
    assert(exofs_file_run(&old, &piece, 1024, 7, &lba) == 7 && lba == 202);
    assert(exofs_file_run(&old, &piece, 4599, 7, &lba) == 1 && lba == 208);
}

static void test_checksum(void) {
    _Alignas(8) uint8_t bytes[1024];
    for (uint32_t i = 0; i < sizeof(bytes); i++) bytes[i] = (uint8_t)(i * 31 + i / 7);
    assert(exofs_crc32("123456789", 9) == 0xCBF43926U); /* the published check value */
    for (uint32_t size = 0; size <= sizeof(bytes); size += 8)
        assert(exofs_crc32_words((const uint32_t *)bytes, size) == exofs_crc32(bytes, size));
}

int main(void) {
    test_checksum();
    test_v4_geometry();
    test_v4_files();
    test_map();
    test_where_bytes_lie();

    struct exofs_superblock sb = {
        .block_size = SECTOR_SIZE,
        .total_sectors = EXOFS_SECTORS,
        .inode_table_start = EXOFS_BASE_LBA + 1,
        .inode_count = EXOFS_OLD_MAX_FILES,
        .inode_size = sizeof(struct exofs_inode),
        .data_start_sector = EXOFS_V2_DATA_LBA,
        .feature_flags = EXOFS_FEAT_OWNERSHIP | EXOFS_FEAT_SHARDED,
        .shard_count = 4,
    };
    struct exofs_shard_bounds bounds, previous = {0};
    for (uint32_t i = 0; i < sb.shard_count; i++) {
        assert(exofs_compute_shard_bounds(&sb, i, &bounds));
        assert(bounds.inode_lba_count == 1);
        assert(bounds.inode_idx_start == i * 4);
        assert(bounds.inode_idx_count == (i == 3 ? 3 : 4));
        if (i > 0) assert(bounds.data_lba_start == previous.data_lba_end);
        previous = bounds;
    }
    assert(previous.data_lba_end == EXOFS_END_LBA);
    assert(!exofs_compute_shard_bounds(&sb, 4, &bounds));
    sb.inode_count = 32;
    sb.data_start_sector = EXOFS_BASE_LBA + 9;
    assert(exofs_compute_shard_bounds(&sb, 3, &bounds));
    assert(bounds.inode_idx_start == 24 && bounds.inode_idx_count == 8);
    assert(bounds.inode_lba_count == 2 && bounds.data_lba_end == EXOFS_END_LBA);
    sb.inode_count = EXOFS_OLD_MAX_FILES;
    sb.data_start_sector = EXOFS_V2_DATA_LBA;
    sb.shard_count = 3;
    assert(!exofs_compute_shard_bounds(&sb, 0, &bounds));
    sb.shard_count = 4;
    sb.data_start_sector = EXOFS_END_LBA - 3;
    assert(!exofs_compute_shard_bounds(&sb, 0, &bounds));
    sb.feature_flags = EXOFS_FEAT_OWNERSHIP;
    assert(exofs_compute_shard_bounds(&sb, 0, &bounds));
    assert(bounds.inode_idx_count == EXOFS_OLD_MAX_FILES);

    sb.shard_count = 4;
    uint32_t legacy_checksum = exofs_compute_sb_checksum(&sb);
    sb.shard_count = 2;
    sb.reserved[0] = 1;
    assert(exofs_compute_sb_checksum(&sb) == legacy_checksum);
    sb.feature_flags |= EXOFS_FEAT_SHARDED;
    sb.checksum = exofs_compute_sb_checksum(&sb);
    assert(exofs_compute_sb_checksum(&sb) == sb.checksum);
    sb.shard_count = 4;
    assert(exofs_compute_sb_checksum(&sb) != sb.checksum);
    sb.shard_count = 2;
    sb.reserved[0] = 2;
    assert(exofs_compute_sb_checksum(&sb) != sb.checksum);

    uint32_t shard;
    assert(exofs_route_shard("foo", 4, &shard) && shard == 3);
    assert(!exofs_route_shard("foo", 0, &shard));
    assert(!exofs_route_shard(NULL, 4, &shard));

    struct exofs_entry entry = {.owner_principal = 42, .group_principal = 7, .mode = 0640};
    assert(exofs_check_access(&entry, 0, 0, 2));
    assert(exofs_check_access(&entry, 42, 0, 2));
    assert(exofs_check_access(&entry, 99, 7, 4));
    assert(!exofs_check_access(&entry, 99, 7, 2));
    assert(!exofs_check_access(&entry, 99, 0, 4));

    sb = (struct exofs_superblock){
        .magic = {'E', 'X', 'O', 'F', 'S', '0', '0', '2'},
        .version = EXOFS_V2_VERSION, .block_size = SECTOR_SIZE,
        .total_sectors = EXOFS_SECTORS, .inode_table_start = EXOFS_BASE_LBA + 1,
        .inode_count = EXOFS_OLD_MAX_FILES, .inode_size = sizeof(struct exofs_inode),
        .data_start_sector = EXOFS_V2_DATA_LBA,
        .feature_flags = EXOFS_FEAT_OWNERSHIP | EXOFS_FEAT_SHARDED, .shard_count = 2,
    };
    sb.checksum = exofs_compute_sb_checksum(&sb);
    assert(exofs_validate_superblock(&sb));
    dir = (struct exofs_directory){0};
    struct exofs_inode inode = {
        .name = "foo", .name_len = 3, .flags = EXOFS_INODE_IN_USE,
        .sector_count = 1, .size = 1,
    };
    assert(exofs_route_shard(inode.name, sb.shard_count, &shard));
    assert(exofs_compute_shard_bounds(&sb, shard, &bounds));
    inode.start_sector = bounds.data_lba_start;
    assert(exofs_add_inode(&dir, &inode, bounds.inode_idx_start, &sb));
    assert(!exofs_add_inode(&dir, &inode, bounds.inode_idx_start, &sb));
    dir.file_count = 0;
    assert(!exofs_add_inode(&dir, &inode, shard ? 0 : 8, &sb));
    inode.name_len = 4;
    assert(!exofs_add_inode(&dir, &inode, bounds.inode_idx_start, &sb));
    sb.reserved[0] = 1;
    assert(!exofs_validate_superblock(&sb));

    /* EXOFS003: per shard, two copies of [header sector + inode sectors]. */
    for (uint32_t shards = 1; shards <= 4; shards *= 2) {
        struct exofs_superblock v3 = {
            .magic = {'E', 'X', 'O', 'F', 'S', '0', '0', '3'},
            .version = EXOFS_V3_VERSION, .block_size = SECTOR_SIZE,
            .total_sectors = EXOFS_SECTORS, .inode_table_start = EXOFS_BASE_LBA + 1,
            .inode_count = EXOFS_OLD_MAX_FILES, .inode_size = sizeof(struct exofs_inode),
            .data_start_sector = EXOFS_V3_DATA_LBA(shards),
            .feature_flags = EXOFS_FEAT_OWNERSHIP | (shards > 1 ? EXOFS_FEAT_SHARDED : 0),
            .shard_count = shards > 1 ? shards : 0,
        };
        v3.checksum = exofs_compute_sb_checksum(&v3);
        assert(exofs_validate_superblock(&v3));
        uint64_t copy_sectors = 1 + EXOFS_OLD_INODE_SECTORS / shards, next = EXOFS_BASE_LBA + 1;
        for (uint32_t i = 0; i < shards; i++) {
            assert(exofs_compute_shard_bounds(&v3, i, &bounds));
            assert(bounds.inode_lba_count == EXOFS_OLD_INODE_SECTORS / shards);
            for (uint32_t copy = 0; copy < EXOFS_TABLE_COPIES; copy++, next += copy_sectors)
                assert(bounds.copy_lba[copy] == next);
            if (i == 0) assert(bounds.data_lba_start == EXOFS_V3_DATA_LBA(shards));
            else assert(bounds.data_lba_start == previous.data_lba_end);
            previous = bounds;
        }
        /* The copies end exactly where the data begins. */
        assert(next == EXOFS_V3_DATA_LBA(shards) && previous.data_lba_end == EXOFS_END_LBA);
        /* The whole sector is checksummed, shards or not, and the layout is not v2's. */
        v3.reserved[0] = 1;
        assert(!exofs_validate_superblock(&v3));
        v3.reserved[0] = 0;
        /* A volume ID is optional (the superblock above has none) and is under the
         * checksum: one changed afterwards is not accepted. */
        for (unsigned i = 0; i < sizeof(v3.volume_id); i++) v3.volume_id[i] = (uint8_t)(0xA0 + i);
        assert(!exofs_validate_superblock(&v3));
        v3.checksum = exofs_compute_sb_checksum(&v3);
        assert(exofs_validate_superblock(&v3));
        v3.volume_id[15] ^= 1;
        assert(!exofs_validate_superblock(&v3));
        v3.volume_id[15] ^= 1;
        v3.data_start_sector = EXOFS_V2_DATA_LBA;
        v3.checksum = exofs_compute_sb_checksum(&v3);
        assert(!exofs_validate_superblock(&v3));
    }

    /* A table copy is valid only whole, for its own shard, with a non-zero generation. */
    _Alignas(8) uint8_t copy[3 * SECTOR_SIZE] = {0};
    assert(!exofs_table_valid(copy, 1, 2));
    copy[SECTOR_SIZE + 7] = 0x5a;
    exofs_table_seal(copy, 9, 1, 2);
    assert(exofs_table_valid(copy, 1, 2));
    assert(((const struct exofs_table_header *)copy)->generation == 9);
    assert(!exofs_table_valid(copy, 0, 2) && !exofs_table_valid(copy, 1, 1));
    copy[3 * SECTOR_SIZE - 1] ^= 1; /* last byte of the last inode sector */
    assert(!exofs_table_valid(copy, 1, 2));
    copy[3 * SECTOR_SIZE - 1] ^= 1;
    copy[SECTOR_SIZE / 2] ^= 1; /* reserved byte of the header */
    assert(!exofs_table_valid(copy, 1, 2));
    copy[SECTOR_SIZE / 2] ^= 1;
    assert(exofs_table_valid(copy, 1, 2));
    struct exofs_table_header *header = (struct exofs_table_header *)copy;
    header->table_sectors = 3; /* says it is longer, under a checksum that is right */
    header->checksum = exofs_table_checksum(copy, 2);
    assert(!exofs_table_valid(copy, 1, 2));
    exofs_table_seal(copy, 0, 1, 2);
    assert(!exofs_table_valid(copy, 1, 2));
    return 0;
}
