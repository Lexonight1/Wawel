#!/usr/bin/env python3
import argparse
import hashlib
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
BLOCK_LAST, BLOCK_FREE = 0x7FFE, 0x7FFF  # EXOFS_BLOCK_LAST, EXOFS_BLOCK_FREE
VOLUME_ID_OFFSET = 72  # struct exofs_superblock.volume_id (core/exofs/exofs.h)
VOLUME_ID_SIZE = 16
# The operator's account (struct exofs_superblock.account_..., adapters/user/sdk/exo_account.h):
# 16 bytes of salt, the iterations, and PBKDF2-HMAC-SHA-256 of the password with them.
ACCOUNT_OFFSET = 88
ACCOUNT_SALT_SIZE = 16
ACCOUNT_MIN_ITERATIONS = 10000
ACCOUNT_MAX_ITERATIONS = 1000000


def account_bytes(password, salt, iterations):
    """The 52 bytes of an account, as they lie in the superblock."""
    verifier = hashlib.pbkdf2_hmac("sha256", password.encode("ascii"), salt, iterations, 32)
    return salt + struct.pack("<I", iterations) + verifier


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
    return vals


def filesystem_sizes(layout):
    """How many sectors a filesystem image has: one of EXOFS004, which is the disk from the
    superblock to the last block, the gap between its two areas empty; and one of an
    older format, which has the first area alone."""
    return (layout["EXOFS_DATA_END_LBA"] - layout["EXOFS_BASE_LBA"], layout["EXOFS_SECTORS"])


def place_filesystem(image, filesystem, layout):
    """Put a filesystem image where it lies on a disk, and nothing between its areas."""
    base = layout["EXOFS_BASE_LBA"] * SECTOR_SIZE
    table_bytes = layout["EXOFS_SECTORS"] * SECTOR_SIZE
    data = (layout["EXOFS_DATA_LBA"] - layout["EXOFS_BASE_LBA"]) * SECTOR_SIZE
    if len(filesystem) not in [sectors * SECTOR_SIZE for sectors in filesystem_sizes(layout)]:
        raise ValueError("the filesystem image has the size of no format's")
    if any(filesystem[table_bytes:data]):
        raise ValueError("the filesystem image has something between its two areas")
    image[base:base + table_bytes] = filesystem[:table_bytes]
    image[base + data:base + len(filesystem)] = filesystem[data:]


def write_sparse(path, image):
    """Write a disk image, leaving holes where it is all zero: most of one is."""
    step = 64 * 1024
    empty = bytes(step)
    with open(path, "wb") as out:
        for at in range(0, len(image), step):
            piece = image[at:at + step]
            if piece != empty:
                out.seek(at)
                out.write(piece)
        out.truncate(len(image))


def route_shard(name, shard_count):
    value = 2166136261
    for byte in name:
        value = ((value ^ byte) * 16777619) & 0xFFFFFFFF
    return value % shard_count

def main():
    parser = argparse.ArgumentParser(description="Build an ExoFS filesystem image")
    parser.add_argument("--shards", type=int, default=1)
    parser.add_argument("--format", type=int, choices=(2, 3, 4), default=4,
                        help="4 (default): EXOFS004, two checksummed table copies per shard and "
                             "the files in blocks of 4 KiB. 2 and 3: EXOFS002 and EXOFS003, "
                             "which the system only reads")
    parser.add_argument("--volume-id", metavar="HEX|random",
                        help="give the filesystem an identity (not with format 2): 32 hex digits, "
                             "or 'random'. Without it the image has none and the same "
                             "inputs always give the same bytes")
    parser.add_argument("--root-password", metavar="TEXT",
                        help="give the image the operator's account (not with format 2): what this "
                             "password is checked against at the sign-in console. Printable "
                             "ASCII, 1 to 63 characters. Without it nobody signs in")
    parser.add_argument("--root-salt", metavar="HEX|random", default="random",
                        help="the account's 16 bytes of salt, as 32 hex digits; 'random' "
                             "(default) draws them, and the image is then not reproducible")
    parser.add_argument("--root-iterations", type=int, default=ACCOUNT_MIN_ITERATIONS,
                        help="how many iterations of PBKDF2 a guess costs (default and least: "
                             "%(default)s)")
    parser.add_argument("out_path")
    parser.add_argument("config")
    parser.add_argument("inputs", nargs="+")
    args = parser.parse_args()
    volume_id = bytes(VOLUME_ID_SIZE)
    if args.volume_id is not None:
        if args.format == 2:
            parser.error("--volume-id: EXOFS002 has no field for it")
        try:
            volume_id = (uuid.uuid4().bytes if args.volume_id == "random"
                         else bytes.fromhex(args.volume_id))
        except ValueError:
            parser.error("--volume-id must be 32 hex digits or 'random'")
        if len(volume_id) != VOLUME_ID_SIZE or not any(volume_id):
            parser.error("--volume-id must be 16 bytes and not all zero")
    account = b""
    if args.root_password is not None:
        if args.format == 2:
            parser.error("--root-password: EXOFS002 has no field for it")
        if not 1 <= len(args.root_password) <= 63 or any(not 0x20 <= ord(c) <= 0x7E for c in args.root_password):
            parser.error("--root-password must be 1 to 63 printable ASCII characters")
        if not ACCOUNT_MIN_ITERATIONS <= args.root_iterations <= ACCOUNT_MAX_ITERATIONS:
            parser.error(f"--root-iterations must be {ACCOUNT_MIN_ITERATIONS} to {ACCOUNT_MAX_ITERATIONS}")
        try:
            salt = os.urandom(ACCOUNT_SALT_SIZE) if args.root_salt == "random" else bytes.fromhex(args.root_salt)
        except ValueError:
            parser.error("--root-salt must be 32 hex digits or 'random'")
        if len(salt) != ACCOUNT_SALT_SIZE:
            parser.error("--root-salt must be 16 bytes")
        account = account_bytes(args.root_password, salt, args.root_iterations)
    layout = parse_layout(args.config)
    v4 = args.format == 4
    base_lba, max_name = layout["EXOFS_BASE_LBA"], layout["EXOFS_MAX_NAME"]
    max_files = layout["EXOFS_MAX_FILES" if v4 else "EXOFS_OLD_MAX_FILES"]
    total_sectors = filesystem_sizes(layout)[0 if v4 else 1]
    # A file begins where a block does, and takes whole ones: of a sector in the older formats.
    block_sectors = layout["EXOFS_BLOCK_SECTORS"] if v4 else 1
    block_bytes = block_sectors * SECTOR_SIZE
    inputs = args.inputs
    inode_sectors = (max_files * INODE_SIZE + SECTOR_SIZE - 1) // SECTOR_SIZE
    map_sectors = layout["EXOFS_BLOCKS"] * 2 // SECTOR_SIZE if v4 else 0
    disk_end = base_lba + total_sectors
    if args.shards < 1 or args.shards > layout["EXOFS_MAX_SHARDS"] or inode_sectors % args.shards != 0:
        parser.error("shard count must fit the inode and data sector geometry")
    inode_sectors_per_shard = inode_sectors // args.shards
    # A table copy: its header sector, the shard's inodes, and in EXOFS004 its part of the map.
    copy_sectors = 1 + inode_sectors_per_shard + map_sectors // args.shards
    metadata_sectors = (inode_sectors if args.format == 2 else args.shards * TABLE_COPIES * copy_sectors)
    data_start = layout["EXOFS_DATA_LBA"] if v4 else base_lba + 1 + metadata_sectors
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
        sectors = (byte_size + block_bytes - 1) // block_bytes * block_sectors
        if sectors == 0 and not v4:
            sectors = 1

        shard = route_shard(name, args.shards)
        inode_end = min((shard + 1) * inode_sectors_per_shard * INODES_PER_SECTOR, max_files)
        data_end = (disk_end if shard + 1 == args.shards else
                    data_start + (shard + 1) * data_sectors_per_shard)
        if inode_next[shard] >= inode_end or data_next[shard] + sectors > data_end:
            print(f"ERROR: Shard {shard} has insufficient space for {name.decode()}")
            sys.exit(1)

        owner, mode = (0, 0o644) if name.endswith(b".elf") else (1000, 0o600)
        entries.append((inode_next[shard], name, data_next[shard] if sectors else 0,
                        byte_size, sectors, owner, mode))
        offset = (data_next[shard] - base_lba) * SECTOR_SIZE
        image[offset:offset + byte_size] = data
        inode_next[shard] += 1
        data_next[shard] += sectors

    header = bytearray(SECTOR_SIZE)
    struct.pack_into("<8sIIQQIIQQQ", header, 0, b"EXOFS00%d" % args.format, args.format,
                     block_bytes, total_sectors, base_lba + 1, max_files, INODE_SIZE,
                     data_start, 3 if args.shards > 1 else 1, 0)
    if args.shards > 1:
        struct.pack_into("<I", header, 68, args.shards)
    header[VOLUME_ID_OFFSET:VOLUME_ID_OFFSET + VOLUME_ID_SIZE] = volume_id
    header[ACCOUNT_OFFSET:ACCOUNT_OFFSET + len(account)] = account
    # EXOFS002 without shards checksums only the fields before the checksum.
    whole_sector = args.format > 2 or args.shards > 1
    struct.pack_into("<I", header, 64, zlib.crc32(header if whole_sector else header[:64]))
    image[:SECTOR_SIZE] = header

    # One table per shard: its inodes, in slot order, and in EXOFS004 its part of the map,
    # where each block names the one behind it in its file.
    table_bytes = (copy_sectors - 1 if args.format > 2 else inode_sectors_per_shard) * SECTOR_SIZE
    map_offset = inode_sectors_per_shard * SECTOR_SIZE
    tables = [bytearray(table_bytes) for _ in range(args.shards)]
    for table in tables:
        table[map_offset:] = struct.pack("<H", BLOCK_FREE) * ((table_bytes - map_offset) // 2)
    for idx, name, start_lba, byte_size, sectors, owner, mode in entries:
        shard, slot = divmod(idx, inode_sectors_per_shard * INODES_PER_SECTOR)
        struct.pack_into("<QQQQQIHH64s16s", tables[shard], slot * INODE_SIZE,
                         owner, 0, byte_size, start_lba, sectors, 1, mode,
                         len(name), name, b"")
        if v4 and sectors:
            shard_block = shard * data_sectors_per_shard // block_sectors
            first = (start_lba - data_start) // block_sectors
            last = first + sectors // block_sectors - 1
            for block in range(first, last + 1):
                struct.pack_into("<H", tables[shard], map_offset + (block - shard_block) * 2,
                                 BLOCK_LAST if block == last else block + 1)
    for shard, table in enumerate(tables):
        if args.format == 2:
            offset = SECTOR_SIZE + shard * table_bytes
            image[offset:offset + table_bytes] = table
            continue
        # Generation 1 lives in copy 1 (copy = generation % 2); copy 0 stays unwritten,
        # which a mount treats as not valid.
        generation = 1
        table_header = bytearray(SECTOR_SIZE)
        struct.pack_into("<8sQII", table_header, 0, TABLE_MAGIC, generation, shard, copy_sectors - 1)
        struct.pack_into("<I", table_header, 24, zlib.crc32(table_header + table))
        offset = (1 + (shard * TABLE_COPIES + generation % TABLE_COPIES) * copy_sectors) * SECTOR_SIZE
        image[offset:offset + SECTOR_SIZE + table_bytes] = table_header + table

    write_sparse(args.out_path, image)

if __name__ == "__main__":
    main()
