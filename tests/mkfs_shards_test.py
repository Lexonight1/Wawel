#!/usr/bin/env python3
import os
from pathlib import Path
import hashlib
import struct
import subprocess
import tempfile
import unittest
import zlib

ROOT = Path(__file__).resolve().parent.parent
FORMATTER = ROOT / "tools/mkfs_exo.py"
CONFIG = ROOT / "ports/outbound/exo_config.h"
SECTOR = 512
BASE = 137
INODE_SECTORS = {2: 4, 3: 4, 4: 16}
MAP_SECTORS = {2: 0, 3: 0, 4: 16}
DATA = 2048  # where the files of EXOFS004 begin
END = {2: BASE + 256, 3: BASE + 256, 4: DATA + 4096 * 8}
INODE_FORMAT = "<QQQQQIHH64s16s"


def table_sectors(shards, version):
    """What follows the header in a table copy: a shard's inodes, and its part of the map."""
    return (INODE_SECTORS[version] + MAP_SECTORS[version]) // shards


def data_start(shards, version):
    """First data LBA. From v3 on, tables are kept twice, each copy behind a header sector."""
    return {2: BASE + 5, 3: BASE + 1 + shards * 2 * (1 + table_sectors(shards, 3)), 4: DATA}[version]


def live_table(data, shard, shards, version):
    """What a shard's live table copy has behind its header, after checking both copies."""
    per_shard = table_sectors(shards, version)
    copy_bytes = (1 + per_shard) * SECTOR
    best = None
    for copy in range(2):
        offset = (1 + (shard * 2 + copy) * (1 + per_shard)) * SECTOR
        raw = bytearray(data[offset:offset + copy_bytes])
        magic, generation, owner, sectors, checksum = struct.unpack_from("<8sQIII", raw)
        struct.pack_into("<I", raw, 24, 0)
        valid = (magic == b"EXOTBL03" and generation and owner == shard and
                 sectors == per_shard and checksum == zlib.crc32(raw))
        if valid and (best is None or generation > best[0]):
            best = (generation, copy, bytes(raw[SECTOR:]))
    return best


def hash_name(name):
    value = 2166136261
    for byte in name:
        value = ((value ^ byte) * 16777619) & 0xFFFFFFFF
    return value


class ShardedFormatterTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.directory = Path(self.tmp.name)
        self.image = self.directory / "fs.img"
        self.files = []
        for name, data in (("alpha.txt", b"alpha"), ("beta.elf", b"beta" * 200),
                           ("empty.txt", b"")):
            path = self.directory / name
            path.write_bytes(data)
            self.files.append(path)

    def format(self, *options, files=None):
        return subprocess.run(
            ["python3", str(FORMATTER), *options, str(self.image), str(CONFIG),
             *map(str, files if files is not None else self.files)],
            text=True, capture_output=True,
        )

    def test_default_and_explicit_one_match(self):
        self.assertEqual(self.format().returncode, 0)
        default = self.image.read_bytes()
        for options in (("--shards", "1"), ("--format", "4")):
            self.assertEqual(self.format(*options).returncode, 0)
            self.assertEqual(self.image.read_bytes(), default)
        self.assertEqual(default[:8], b"EXOFS004")
        self.assertEqual(struct.unpack_from("<II", default, 8), (4, 4096))
        self.assertEqual(struct.unpack_from("<Q", default, 40)[0], DATA)
        self.assertEqual(struct.unpack_from("<Q", default, 48)[0], 1)
        header = bytearray(default[:SECTOR])
        checksum = struct.unpack_from("<I", header, 64)[0]
        struct.pack_into("<I", header, 64, 0)
        self.assertEqual(checksum, zlib.crc32(header))

    def test_volume_id_is_written_only_when_asked_for(self):
        def superblock():
            header = bytearray(self.image.read_bytes()[:SECTOR])
            checksum = struct.unpack_from("<I", header, 64)[0]
            struct.pack_into("<I", header, 64, 0)
            self.assertEqual(checksum, zlib.crc32(header))  # the ID is under the checksum
            return bytes(header)

        # Without the option: none, which is what keeps an image reproducible.
        self.assertEqual(self.format().returncode, 0)
        self.assertEqual(superblock()[72:88], bytes(16))

        identity = bytes(range(0xA0, 0xB0))
        for shards in ("1", "2"):
            self.assertEqual(self.format("--shards", shards, "--volume-id", identity.hex()).returncode, 0)
            header = superblock()
            self.assertEqual(header[72:88], identity)
            self.assertEqual(header[88:], bytes(SECTOR - 88))

        self.assertEqual(self.format("--volume-id", "random").returncode, 0)
        first = superblock()[72:88]
        self.assertEqual(self.format("--volume-id", "random").returncode, 0)
        second = superblock()[72:88]
        self.assertTrue(any(first) and any(second))
        self.assertNotEqual(first, second)

        # Not an ID, not 16 bytes, all zero, or a format with no field for one.
        for options in (("--volume-id", "not-hex"), ("--volume-id", "abcd"),
                        ("--volume-id", "00" * 16),
                        ("--format", "2", "--volume-id", identity.hex()),
                        ("--format", "2", "--volume-id", "random")):
            with self.subTest(options=options):
                self.assertNotEqual(self.format(*options).returncode, 0)

    def test_account_is_written_only_when_asked_for(self):
        def superblock():
            header = bytearray(self.image.read_bytes()[:SECTOR])
            checksum = struct.unpack_from("<I", header, 64)[0]
            struct.pack_into("<I", header, 64, 0)
            self.assertEqual(checksum, zlib.crc32(header))  # the account is under the checksum
            return bytes(header)

        # Without the option: none, and nobody signs in to such an image.
        self.assertEqual(self.format().returncode, 0)
        self.assertEqual(superblock()[88:140], bytes(52))

        # With it: the salt, the iterations, and what PBKDF2 makes of the password with
        # them (RFC 7914's vector, for a salt and a count of the test's own choosing).
        salt = bytes(range(16))
        for shards in ("1", "2"):
            self.assertEqual(self.format("--shards", shards, "--root-password", "wawel",
                                         "--root-salt", salt.hex()).returncode, 0)
            header = superblock()
            self.assertEqual(header[88:104], salt)
            self.assertEqual(struct.unpack_from("<I", header, 104)[0], 10000)
            self.assertEqual(header[108:140].hex(),
                             "47c7e30cef3d203fbfac6f1d5d69f6ee42c8ad49b0f8fe2b8a4b0d85e5cc1e66")
            self.assertEqual(header[140:], bytes(SECTOR - 140))
            self.assertEqual(header[72:88], bytes(16))  # and no volume ID came with it
        self.assertEqual(self.format("--root-password", "Password", "--root-salt", salt.hex(),
                                     "--root-iterations", "20000").returncode, 0)
        self.assertEqual(struct.unpack_from("<I", superblock(), 104)[0], 20000)
        self.assertEqual(superblock()[108:140],
                         hashlib.pbkdf2_hmac("sha256", b"Password", salt, 20000, 32))

        # A salt of the tool's own drawing is another each time.
        self.assertEqual(self.format("--root-password", "wawel").returncode, 0)
        first = superblock()[88:104]
        self.assertEqual(self.format("--root-password", "wawel").returncode, 0)
        self.assertNotEqual(first, superblock()[88:104])

        # No password, one too long, one that cannot be typed, too few or too many
        # iterations, a salt that is not 16 bytes, or a format with no field for it.
        for options in (("--root-password", ""), ("--root-password", "x" * 64),
                        ("--root-password", "caf\u00e9"), ("--root-password", "tab\there"),
                        ("--root-password", "wawel", "--root-iterations", "9999"),
                        ("--root-password", "wawel", "--root-iterations", "1000001"),
                        ("--root-password", "wawel", "--root-salt", "abcd"),
                        ("--root-password", "wawel", "--root-salt", "not-hex"),
                        ("--format", "2", "--root-password", "wawel")):
            with self.subTest(options=options):
                self.assertNotEqual(self.format(*options).returncode, 0)

    def test_legacy_format_two_keeps_its_layout(self):
        self.assertEqual(self.format("--format", "2").returncode, 0)
        data = self.image.read_bytes()
        self.assertEqual(data[:8], b"EXOFS002")
        self.assertEqual(struct.unpack_from("<I", data, 8)[0], 2)
        self.assertEqual(struct.unpack_from("<Q", data, 40)[0], data_start(1, 2))
        self.assertEqual(struct.unpack_from("<I", data, 64)[0], zlib.crc32(data[:64]))
        names = {struct.unpack_from(INODE_FORMAT, data, SECTOR + i * 128)[8].rstrip(b"\0")
                 for i in range(len(self.files))}
        self.assertEqual(names, {os.fsencode(path.name) for path in self.files})

    def check_placement(self, version, shards=2):
        result = self.format("--shards", str(shards), "--format", str(version))
        self.assertEqual(result.returncode, 0, result.stderr + result.stdout)
        data = self.image.read_bytes()
        end_of_all = END[version]
        self.assertEqual(len(data), (end_of_all - BASE) * SECTOR)
        self.assertEqual(struct.unpack_from("<Q", data, 16)[0], end_of_all - BASE)
        self.assertEqual(struct.unpack_from("<Q", data, 48)[0], 3 if shards > 1 else 1)
        self.assertEqual(struct.unpack_from("<I", data, 68)[0], shards if shards > 1 else 0)
        header = bytearray(data[:SECTOR])
        checksum = struct.unpack_from("<I", header, 64)[0]
        struct.pack_into("<I", header, 64, 0)
        self.assertEqual(checksum, zlib.crc32(header))
        first_data = data_start(shards, version)
        unit = 8 if version == 4 else 1  # a file takes whole blocks
        inode_bytes = INODE_SECTORS[version] // shards * SECTOR
        self.assertEqual(struct.unpack_from("<Q", data, 40)[0], first_data)
        allocated = set()
        seen = set()
        for shard in range(shards):
            start = first_data + shard * ((end_of_all - first_data) // shards)
            end = end_of_all if shard == shards - 1 else start + (end_of_all - first_data) // shards
            if version >= 3:
                live = live_table(data, shard, shards, version)
                assert live is not None
                generation, copy, table = live
                # A fresh image holds generation 1, which lives in copy 1; copy 0 is unwritten.
                self.assertEqual((generation, copy), (1, 1))
                copy_sectors = 1 + table_sectors(shards, version)
                unwritten = (1 + shard * 2 * copy_sectors) * SECTOR
                self.assertEqual(data[unwritten:unwritten + copy_sectors * SECTOR], bytes(copy_sectors * SECTOR))
            else:
                table = data[SECTOR + shard * inode_bytes:SECTOR + (shard + 1) * inode_bytes]
            # The map as it must be: every file in one piece, and every other block free.
            blocks = table[inode_bytes:]
            expected_map = [0x7FFF] * (len(blocks) // 2)
            for slot in range(inode_bytes // 128):
                owner, group, size, lba, sectors, used, mode, nlen, name, _ = \
                    struct.unpack_from(INODE_FORMAT, table, slot * 128)
                if not used:
                    continue
                name = name[:nlen]
                self.assertEqual(hash_name(name) % shards, shard)
                seen.add(os.fsdecode(name))
                if version == 4 and size == 0:
                    self.assertEqual((lba, sectors), (0, 0))
                    continue
                self.assertEqual(sectors, max(1, -(-size // (unit * SECTOR))) * unit)
                self.assertTrue(start <= lba < lba + sectors <= end)
                self.assertEqual((lba - first_data) % unit, 0)
                self.assertFalse(allocated.intersection(range(lba, lba + sectors)))
                allocated.update(range(lba, lba + sectors))
                self.assertEqual(data[(lba - BASE) * SECTOR:(lba - BASE) * SECTOR + size],
                                 (self.directory / os.fsdecode(name)).read_bytes())
                self.assertEqual((owner, group, mode),
                                 (0, 0, 0o644) if name.endswith(b".elf") else (1000, 0, 0o600))
                if version == 4:
                    first, last = (lba - DATA) // 8, (lba + sectors - DATA) // 8 - 1
                    for block in range(first, last + 1):
                        expected_map[block - (start - DATA) // 8] = 0x7FFE if block == last else block + 1
            self.assertEqual(list(struct.unpack(f"<{len(blocks) // 2}H", blocks)), expected_map)
        self.assertEqual(seen, {path.name for path in self.files})
        # Nothing lies where no table and no file is: between the areas is the shell's place.
        if version == 4:
            tables_end = (1 + shards * 2 * (1 + table_sectors(shards, 4))) * SECTOR
            self.assertFalse(any(data[tables_end:(DATA - BASE) * SECTOR]))

    def test_placement_and_checksum(self):
        for name in range(20):  # some for every shard, one of them of several blocks
            path = self.directory / f"file{name}.txt"
            path.write_bytes(os.urandom(5000 * name // 4))
            self.files.append(path)
        for shards in (1, 2, 4, 8):
            with self.subTest(shards=shards):
                self.check_placement(4, shards)

    def test_older_placement_and_checksum(self):
        for version in (2, 3):
            for shards in (1, 2) if version == 3 else (2,):  # EXOFS002's other checksum has its own test
                with self.subTest(version=version, shards=shards):
                    self.check_placement(version, shards)

    def test_invalid_or_full_shard_does_not_replace_image(self):
        self.image.write_bytes(b"existing")
        for count in ("0", "3", "9"):
            self.assertNotEqual(self.format("--shards", count).returncode, 0)
            self.assertEqual(self.image.read_bytes(), b"existing")
        large = self.directory / "large.txt"
        for version, bytes_of_all in (("3", 256 * SECTOR), ("4", 4096 * 4096)):
            large.write_bytes(bytes(bytes_of_all // 2 + 1))
            self.assertNotEqual(self.format("--shards", "2", "--format", version, files=[large]).returncode, 0)
            self.assertEqual(self.image.read_bytes(), b"existing")
        large.write_bytes(bytes(4096 * 4096 // 2))  # a shard's last block is a file's too
        self.assertEqual(self.format("--shards", "2", files=[large]).returncode, 0)

    def test_how_many_files(self):
        def files(count):
            paths = [self.directory / f"n{number}" for number in range(count)]
            for path in paths:
                path.write_bytes(b"x")
            return paths
        self.assertEqual(self.format(files=files(64)).returncode, 0)
        self.assertNotEqual(self.format(files=files(65)).returncode, 0)
        self.assertEqual(self.format("--format", "3", files=files(15)).returncode, 0)
        self.assertNotEqual(self.format("--format", "3", files=files(16)).returncode, 0)


if __name__ == "__main__":
    unittest.main()
