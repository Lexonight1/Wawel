"""Broken versions of how the filesystem worker makes a change durable: which copy a table goes
over, what it is sealed with, where new bytes go, and that a table is written after the bytes
it points at. What a client is told is not here: after a power cut no reply matters.

Run it: python3 tests/broken_versions.py tests/broken_versions/fs_power_loss.py"""
TARGET = "test-fs-power-loss"
SAYS = r"power-loss points, [1-9]|without any power loss"
BROKEN = [
    ('adapters/user/apps/fs_server.c', 'the new table goes over the live copy',
     '                            (uint32_t)sb->bounds.copy_lba[generation % EXOFS_TABLE_COPIES],',
     '                            (uint32_t)sb->bounds.copy_lba[(generation + 1) % EXOFS_TABLE_COPIES],'),
    ('adapters/user/apps/fs_server.c', "the table is sealed with the live generation's number",
     '    exofs_table_seal(copy, generation, sb->shard_id, inode_sectors);',
     '    exofs_table_seal(copy, sb->generation, sb->shard_id, inode_sectors);'),
    ('adapters/user/apps/fs_server.c', "a file's new contents overwrite its old ones in place",
     '    file->start_lba = lba;\n    file->sector_count = 1;',
     '    (void)lba;\n    file->sector_count = 1;'),
    ('adapters/user/apps/fs_server.c', 'a new file takes a sector that is in use',
     '        if (!used) return (uint32_t)lba;',
     '        return (uint32_t)lba;'),
    ('adapters/user/apps/fs_server.c', 'removing a file does not close the gap it leaves',
     '        sb.entries[i] = sb.entries[i + 1];',
     '        sb.entries[i] = sb.entries[i];'),
    ('adapters/user/apps/fs_server.c', 'a blocking write commits its table before its data is written',
     '        if (sys_disk_write(disk_cap, lba, 1, pkt->data) != 0) {\n            pkt->status = -1;\n            return;\n        }\n        replace_contents(&sb.entries[idx], lba, pkt->size);\n        pkt->status = commit_directory(&sb) ? 0 : -1;\n        return;',
     '        struct exofs_entry before = sb.entries[idx];\n        replace_contents(&sb.entries[idx], lba, pkt->size);\n        pkt->status = commit_directory(&sb) ? 0 : -1;\n        (void)before;\n        if (sys_disk_write(disk_cap, lba, 1, pkt->data) != 0) pkt->status = -1;\n        return;'),
]
