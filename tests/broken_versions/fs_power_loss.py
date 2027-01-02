"""Broken versions of how the filesystem worker makes a change durable: which copy a table goes
over, what it is sealed with, where new bytes go, and that a table is written after the bytes
it points at. What a client is told is not here: after a power cut no reply matters.

Run it: python3 tests/broken_versions.py tests/broken_versions/fs_power_loss.py"""
TARGET = "test-fs-power-loss"
SAYS = r"power-loss points, [1-9]|without any power loss"
BROKEN = [
    ('adapters/user/apps/fs_server.c', 'the new table goes over the live copy',
     'directory.bounds.copy_lba[generation % EXOFS_TABLE_COPIES]',
     'directory.bounds.copy_lba[(generation + 1) % EXOFS_TABLE_COPIES]'),
    ('adapters/user/apps/fs_server.c', "the table is sealed with the live generation's number",
     '    exofs_table_seal(table, generation, directory.shard_id, table_sectors);',
     '    exofs_table_seal(table, directory.generation, directory.shard_id, table_sectors);'),
    ('adapters/user/apps/fs_server.c', 'a block is overwritten in place',
     '    if (within && pkt->offset == size && size % SECTOR_SIZE == 0) {',
     '    if (writing.place < file->sector_count / EXOFS_BLOCK_SECTORS) {\n        writing.block = exofs_file_block(&directory, file, writing.place);\n    } else if (within && pkt->offset == size && size % SECTOR_SIZE == 0) {'),
    ('adapters/user/apps/fs_server.c', 'an append goes into the sector that holds the end',
     '    if (within && pkt->offset == size && size % SECTOR_SIZE == 0) {',
     '    if (within && pkt->offset == size) {'),
    ('adapters/user/apps/fs_server.c', "a write behind a sector's end but not the file's stays in its block",
     '    if (within && pkt->offset == size && size % SECTOR_SIZE == 0) {',
     '    if (within && pkt->offset % SECTOR_SIZE == 0) {'),
    ('adapters/user/apps/fs_server.c', 'new bytes go to a block that is in use',
     '        if (directory.map[from] == EXOFS_BLOCK_FREE) return from;',
     '        return from;'),
    ('adapters/user/apps/fs_server.c', 'removing a file does not close the gap it leaves',
     '        directory.entries[i] = directory.entries[i + 1];',
     '        directory.entries[i] = directory.entries[i];'),
    ('adapters/user/apps/fs_server.c', 'a blocking write commits its table before its data is written',
     '    if (writing.sectors && sys_disk_write(disk_cap, writing.lba, (uint8_t)writing.sectors, block_buffer) != 0) {\n        drop_write();\n        return;\n    }\n    pkt->status = finish_write() ? 0 : -1;',
     '    pkt->status = finish_write() ? 0 : -1;\n    if (writing.sectors && sys_disk_write(disk_cap, writing.lba, (uint8_t)writing.sectors, block_buffer) != 0) pkt->status = -1;'),
    ('adapters/user/apps/fs_server.c', 'the map is not committed with the files',
     '               (table_sectors - inode_sectors) * SECTOR_SIZE);\n    uint64_t',
     '               0);\n    uint64_t'),
]
