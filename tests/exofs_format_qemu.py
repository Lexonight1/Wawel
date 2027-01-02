#!/usr/bin/env python3
import os
import struct
import subprocess
import sys
import tempfile
import zlib
from ipc_sender_qemu import compile_user_app


def build_legacy(source):
    header = source[:512]
    magic, version, block_size, sectors, table_lba, count, inode_size, data_lba, flags, root = \
        struct.unpack_from("<8sIIQQIIQQQ", header)
    assert (magic, version, block_size, inode_size, flags, root) == (b"EXOFS002", 2, 512, 128, 1, 0)
    assert struct.unpack_from("<I", header, 64)[0] == zlib.crc32(header[:64])
    base = table_lba - 1
    old_header = bytearray(512)
    payload = bytearray()
    files = 0
    next_lba = base + 1
    for i in range(count):
        inode = struct.unpack_from("<QQQQQIHH64s16s", source, 512 + i * inode_size)
        owner, group, size, start, allocated, in_use, mode, name_len, name, _ = inode
        if not in_use:
            continue
        name = name[:name_len]
        assert group == 0 and ((name.endswith(b".elf") and (owner, mode) == (0, 0o644)) or
                               (not name.endswith(b".elf") and (owner, mode) == (1000, 0o600)))
        assert start >= data_lba and len(name) < 20
        struct.pack_into("<20sIII", old_header, 32 + files * 32, name, next_lba, size, 0)
        start_offset = (start - base) * 512
        payload.extend(source[start_offset:start_offset + allocated * 512])
        next_lba += allocated
        files += 1
    struct.pack_into("<8sII", old_header, 0, b"EXOFS1\0\0", files, base)
    legacy = old_header + payload
    assert len(legacy) <= sectors * 512
    return legacy.ljust(sectors * 512, b"\0")


def live_table(filesystem, table_sectors):
    """What the live table copy of an unsharded filesystem has behind its header: 4 sectors
    of inodes in EXOFS003; 16 in EXOFS004, and 16 of its block map."""
    best = None
    for copy in range(2):
        start = (1 + copy * (1 + table_sectors)) * 512
        raw = bytearray(filesystem[start:start + (1 + table_sectors) * 512])
        magic, generation, shard, sectors, checksum = struct.unpack_from("<8sQIII", raw)
        struct.pack_into("<I", raw, 24, 0)
        if ((magic, shard, sectors) == (b"EXOTBL03", 0, table_sectors) and generation and
                checksum == zlib.crc32(raw) and (best is None or generation > best[0])):
            best = (generation, copy, bytes(raw[512:]))
    assert best, "No valid table copy"
    return best


def main():
    with tempfile.TemporaryDirectory(prefix="exo-format-") as directory:
        filesystem = os.path.join(directory, "fs.img")
        legacy_probe = compile_user_app("legacy_direct", directory)
        images = {}
        for version in (2, 3, 4):
            subprocess.run([
                "python3", "tools/mkfs_exo.py", "--format", str(version), filesystem,
                "ports/outbound/exo_config.h",
                "adapters/user/readme.txt", "build/hello.elf", "build/spinner.elf",
                "build/pong.elf", "build/ns.elf", "build/fs_server.elf", "build/fs_router.elf",
                legacy_probe,
            ], check=True)
            with open(filesystem, "rb") as source:
                images[version] = source.read()
        v2, v4 = images[2], images[4]
        base = struct.unpack_from("<Q", v4, 24)[0] - 1
        bad_superblock = bytearray(v4)
        bad_superblock[64] ^= 1
        # A fresh image has one written table copy; damage it and no copy is valid.
        no_table = bytearray(v4)
        no_table[(1 + live_table(v4, 32)[1] * 33) * 512 + 600] ^= 1
        live_table(images[3], 4)
        cases = (("v4", v4, ["--persist-test", "write"]),
                 ("v3", images[3], ["--legacy-readonly", "--writable-image"]),
                 ("v2", v2, ["--legacy-readonly", "--writable-image"]),
                 ("v1", build_legacy(v2), ["--legacy-readonly", "--writable-image"]),
                 ("bad-superblock", bad_superblock, ["--invalid-disk"]),
                 ("no-table", no_table, ["--invalid-disk"]))
        for name, content, options in cases:
            image = os.path.join(directory, name + ".img")
            with open(filesystem, "wb") as target:
                target.write(content)
            subprocess.run(["python3", "tools/mkboot_image.py", image, filesystem], check=True)
            with open(image, "rb") as source:
                before = source.read()
            command = ["python3", "tests/fs_router_qemu.py", "--image", image,
                       "--normal-build", *options, *sys.argv[1:]]
            subprocess.run(command, check=True)
            if name != "v4":
                # Only EXOFS004 is writable; older formats and rejected images stay as they were.
                with open(image, "rb") as source:
                    assert source.read() == before, f"{name} filesystem was modified"
                continue
            subprocess.run(["python3", "tests/fs_router_qemu.py", "--image", image,
                            "--normal-build", "--persist-test", "verify", *sys.argv[1:]],
                           check=True)
            with open(image, "rb") as source:
                after = source.read()
            header = bytearray(after[base * 512:(base + 1) * 512])
            assert header[:8] == b"EXOFS004"
            checksum = struct.unpack_from("<I", header, 64)[0]
            struct.pack_into("<I", header, 64, 0)
            assert checksum == zlib.crc32(header)
            generation, _, table = live_table(after[base * 512:], 32)
            assert generation > 1, "No table generation was committed"
            found = False
            for i in range(64):
                raw = table[i * 128:(i + 1) * 128]
                inode = struct.unpack("<QQQQQIHH64s16s", raw)
                if inode[5] == 0:
                    assert raw == bytes(128), "Unused inode retains metadata"
                elif inode[8][:inode[7]] == b"persist.txt":
                    assert (inode[0], inode[6]) == (1000, 0o600)
                    found = True
                else:
                    assert inode[8][:inode[7]] != b"route.txt"
            assert found, "Persisted inode missing"


if __name__ == "__main__":
    main()
