#include <assert.h>
#include "exofs/exofs.h"

int main(void) {
    struct exofs_superblock sb = {
        .block_size = SECTOR_SIZE,
        .total_sectors = EXOFS_SECTORS,
        .inode_table_start = EXOFS_BASE_LBA + 1,
        .inode_count = EXOFS_MAX_FILES,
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
    sb.inode_count = EXOFS_MAX_FILES;
    sb.data_start_sector = EXOFS_V2_DATA_LBA;
    sb.shard_count = 3;
    assert(!exofs_compute_shard_bounds(&sb, 0, &bounds));
    sb.shard_count = 4;
    sb.data_start_sector = EXOFS_END_LBA - 3;
    assert(!exofs_compute_shard_bounds(&sb, 0, &bounds));
    sb.feature_flags = EXOFS_FEAT_OWNERSHIP;
    assert(exofs_compute_shard_bounds(&sb, 0, &bounds));
    assert(bounds.inode_idx_count == EXOFS_MAX_FILES);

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
        .inode_count = EXOFS_MAX_FILES, .inode_size = sizeof(struct exofs_inode),
        .data_start_sector = EXOFS_V2_DATA_LBA,
        .feature_flags = EXOFS_FEAT_OWNERSHIP | EXOFS_FEAT_SHARDED, .shard_count = 2,
    };
    sb.checksum = exofs_compute_sb_checksum(&sb);
    assert(exofs_validate_superblock(&sb));
    struct exofs_directory dir = {0};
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
            .inode_count = EXOFS_MAX_FILES, .inode_size = sizeof(struct exofs_inode),
            .data_start_sector = EXOFS_V3_DATA_LBA(shards),
            .feature_flags = EXOFS_FEAT_OWNERSHIP | (shards > 1 ? EXOFS_FEAT_SHARDED : 0),
            .shard_count = shards > 1 ? shards : 0,
        };
        v3.checksum = exofs_compute_sb_checksum(&v3);
        assert(exofs_validate_superblock(&v3));
        uint64_t copy_sectors = 1 + EXOFS_INODE_SECTORS / shards, next = EXOFS_BASE_LBA + 1;
        for (uint32_t i = 0; i < shards; i++) {
            assert(exofs_compute_shard_bounds(&v3, i, &bounds));
            assert(bounds.inode_lba_count == EXOFS_INODE_SECTORS / shards);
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
    exofs_table_seal(copy, 0, 1, 2);
    assert(!exofs_table_valid(copy, 1, 2));
    return 0;
}
