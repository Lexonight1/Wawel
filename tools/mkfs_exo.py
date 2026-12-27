#!/usr/bin/env python3
import argparse
import os
import re
import struct
import sys
import uuid
import zlib

SECTOR_SIZE = 512
INODE_SIZE = 128
INODES_PER_SECTOR = SECTOR_SIZE // INODE_SIZE
TABLE_COPIES = 2
TABLE_MAGIC = b"EXOTBL03"
VOLUME_ID_OFFSET = 72  # struct exofs_superblock.volume_id (core/exofs/exofs.h)
VOLUME_ID_SIZE = 16

def parse_layout(header_path):
    vals = {}
    with open(header_path, "r", encoding="utf-8") as f:
        for line in f:
            m = re.match(r"^\s*#define\s+(\w+)\s+(.+)$", line)
            if not m:
                continue
            name, expr = m.group(1), m.group(2).split("/*")[0].strip()
            try:
                vals[name] = int(eval(expr, {"__builtins__": None}, vals))
            except Exception:
                pass
    return (vals["EXOFS_BASE_LBA"], vals["EXOFS_SECTORS"], vals["EXOFS_MAX_FILES"],
            vals["EXOFS_MAX_NAME"], vals["EXOFS_MAX_SHARDS"])


def route_shard(name, shard_count):
    value = 2166136261
    for byte in name:
        value = ((value ^ byte) * 16777619) & 0xFFFFFFFF
    return value % shard_count

def main():
    parser = argparse.ArgumentParser(description="Build an ExoFS filesystem image")
    parser.add_argument("--shards", type=int, default=1)
    parser.add_argument("--format", type=int, choices=(2, 3), default=3,
                        help="3 (default): EXOFS003, two checksummed table copies per shard. "
                             "2: legacy EXOFS002, which the system mounts read-only")
    parser.add_argument("--volume-id", metavar="HEX|random",
                        help="give the filesystem an identity (EXOFS003 only): 32 hex digits, "
                             "or 'random'. Without it the image has none and the same "
                             "inputs always give the same bytes")
    parser.add_argument("out_path")
    parser.add_argument("config")
    parser.add_argument("inputs", nargs="+")
    args = parser.parse_args()
    volume_id = bytes(VOLUME_ID_SIZE)
    if args.volume_id is not None:
        if args.format != 3:
            parser.error("--volume-id needs EXOFS003: older formats have no field for it")
        try:
            volume_id = (uuid.uuid4().bytes if args.volume_id == "random"
                         else bytes.fromhex(args.volume_id))
        except ValueError:
            parser.error("--volume-id must be 32 hex digits or 'random'")
        if len(volume_id) != VOLUME_ID_SIZE or not any(volume_id):
            parser.error("--volume-id must be 16 bytes and not all zero")
    base_lba, total_sectors, max_files, max_name, max_shards = parse_layout(args.config)
    inputs = args.inputs
    inode_sectors = (max_files * INODE_SIZE + SECTOR_SIZE - 1) // SECTOR_SIZE
    disk_end = base_lba + total_sectors
    if args.shards < 1 or args.shards > max_shards or inode_sectors % args.shards != 0:
        parser.error("shard count must fit the inode and data sector geometry")
    inode_sectors_per_shard = inode_sectors // args.shards
    copy_sectors = 1 + inode_sectors_per_shard  # v3: header sector, then the shard's inodes
    metadata_sectors = (args.shards * TABLE_COPIES * copy_sectors if args.format == 3
                        else inode_sectors)
    data_start = base_lba + 1 + metadata_sectors
    if disk_end - data_start < args.shards:
        parser.error("shard count must fit the inode and data sector geometry")

    if len(inputs) > max_files:
        print(f"ERROR: Too many files ({len(inputs)} > {max_files})")
        sys.exit(1)

    data_sectors_per_shard = (disk_end - data_start) // args.shards
    inode_next = [s * inode_sectors_per_shard * INODES_PER_SECTOR for s in range(args.shards)]
    data_next = [data_start + s * data_sectors_per_shard for s in range(args.shards)]
    entries = []
    image = bytearray(total_sectors * SECTOR_SIZE)

    for path in inputs:
        name = os.path.basename(path).encode("ascii")
        if not name or len(name) > max_name - 1:
            print(f"ERROR: Filename '{name.decode()}' exceeds {max_name - 1} chars")
            sys.exit(1)
        if any(entry[1] == name for entry in entries):
            print(f"ERROR: Duplicate filename '{name.decode()}'")
            sys.exit(1)

        with open(path, "rb") as f:
            data = f.read()

        byte_size = len(data)
        sectors = (byte_size + SECTOR_SIZE - 1) // SECTOR_SIZE
        if sectors == 0:
            sectors = 1

        shard = route_shard(name, args.shards)
        inode_end = min((shard + 1) * inode_sectors_per_shard * INODES_PER_SECTOR, max_files)
        data_end = (disk_end if shard + 1 == args.shards else
                    data_start + (shard + 1) * data_sectors_per_shard)
        if inode_next[shard] >= inode_end or data_next[shard] + sectors > data_end:
            print(f"ERROR: Shard {shard} has insufficient space for {name.decode()}")
            sys.exit(1)

        owner, mode = (0, 0o644) if name.endswith(b".elf") else (1000, 0o600)
        entries.append((inode_next[shard], name, data_next[shard],
                        byte_size, sectors, owner, mode))
        offset = (data_next[shard] - base_lba) * SECTOR_SIZE
        image[offset:offset + byte_size] = data
        inode_next[shard] += 1
        data_next[shard] += sectors

    header = bytearray(SECTOR_SIZE)
    struct.pack_into("<8sIIQQIIQQQ", header, 0, b"EXOFS00%d" % args.format, args.format,
                     SECTOR_SIZE, total_sectors, base_lba + 1, max_files, INODE_SIZE,
                     data_start, 3 if args.shards > 1 else 1, 0)
    if args.shards > 1:
        struct.pack_into("<I", header, 68, args.shards)
    header[VOLUME_ID_OFFSET:VOLUME_ID_OFFSET + VOLUME_ID_SIZE] = volume_id
    # EXOFS002 without shards checksums only the fields before the checksum.
    whole_sector = args.format == 3 or args.shards > 1
    struct.pack_into("<I", header, 64, zlib.crc32(header if whole_sector else header[:64]))
    image[:SECTOR_SIZE] = header

    # One table per shard: its inodes, in slot order.
    table_bytes = inode_sectors_per_shard * SECTOR_SIZE
    tables = [bytearray(table_bytes) for _ in range(args.shards)]
    for idx, name, start_lba, byte_size, sectors, owner, mode in entries:
        shard, slot = divmod(idx, inode_sectors_per_shard * INODES_PER_SECTOR)
        struct.pack_into("<QQQQQIHH64s16s", tables[shard], slot * INODE_SIZE,
                         owner, 0, byte_size, start_lba, sectors, 1, mode,
                         len(name), name, b"")
    for shard, table in enumerate(tables):
        if args.format == 2:
            offset = SECTOR_SIZE + shard * table_bytes
            image[offset:offset + table_bytes] = table
            continue
        # Generation 1 lives in copy 1 (copy = generation % 2); copy 0 stays unwritten,
        # which a mount treats as not valid.
        generation = 1
        table_header = bytearray(SECTOR_SIZE)
        struct.pack_into("<8sQII", table_header, 0, TABLE_MAGIC, generation, shard,
                         inode_sectors_per_shard)
        struct.pack_into("<I", table_header, 24, zlib.crc32(table_header + table))
        offset = (1 + (shard * TABLE_COPIES + generation % TABLE_COPIES) * copy_sectors) * SECTOR_SIZE
        image[offset:offset + SECTOR_SIZE + table_bytes] = table_header + table

    with open(args.out_path, "wb") as out:
        out.write(image)

if __name__ == "__main__":
    main()
