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
INODE_SECTORS = 4
END = BASE + 256
INODE_FORMAT = "<QQQQQIHH64s16s"


def data_start(shards, version):
    """First data LBA: v3 keeps two copies of [header sector + inode sectors] per shard."""
    per_shard = INODE_SECTORS // shards
    return BASE + 1 + (shards * 2 * (1 + per_shard) if version == 3 else INODE_SECTORS)


def live_table(data, shard, shards):
    """The inode sectors of a v3 shard's live table copy, after checking both copies."""
    per_shard = INODE_SECTORS // shards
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
        for options in (("--shards", "1"), ("--format", "3")):
            self.assertEqual(self.format(*options).returncode, 0)
            self.assertEqual(self.image.read_bytes(), default)
        self.assertEqual(default[:8], b"EXOFS003")
        self.assertEqual(struct.unpack_from("<I", default, 8)[0], 3)
        self.assertEqual(struct.unpack_from("<Q", default, 40)[0], data_start(1, 3))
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

    def check_placement(self, version):
        result = self.format("--shards", "2", "--format", str(version))
        self.assertEqual(result.returncode, 0, result.stderr + result.stdout)
        data = self.image.read_bytes()
        self.assertEqual(len(data), 256 * SECTOR)
        self.assertEqual(struct.unpack_from("<Q", data, 48)[0], 3)
        self.assertEqual(struct.unpack_from("<I", data, 68)[0], 2)
        header = bytearray(data[:SECTOR])
        checksum = struct.unpack_from("<I", header, 64)[0]
        struct.pack_into("<I", header, 64, 0)
        self.assertEqual(checksum, zlib.crc32(header))
        first_data = data_start(2, version)
        self.assertEqual(struct.unpack_from("<Q", data, 40)[0], first_data)
        allocated = set()
        seen = set()
        for shard in range(2):
            if version == 3:
                generation, copy, table = live_table(data, shard, 2)
                # A fresh image holds generation 1, which lives in copy 1; copy 0 is unwritten.
                self.assertEqual((generation, copy), (1, 1))
                unwritten = (1 + shard * 2 * 3) * SECTOR
                self.assertEqual(data[unwritten:unwritten + 3 * SECTOR], bytes(3 * SECTOR))
            else:
                table = data[SECTOR + shard * 2 * SECTOR:SECTOR + (shard + 1) * 2 * SECTOR]
            for slot in range(len(table) // 128):
                owner, group, size, lba, sectors, used, mode, nlen, name, _ = \
                    struct.unpack_from(INODE_FORMAT, table, slot * 128)
                if not used:
                    continue
                name = name[:nlen]
                self.assertEqual(hash_name(name) % 2, shard)
                start = first_data + shard * ((END - first_data) // 2)
                end = END if shard == 1 else first_data + (END - first_data) // 2
                self.assertTrue(start <= lba < lba + sectors <= end)
                self.assertFalse(allocated.intersection(range(lba, lba + sectors)))
                allocated.update(range(lba, lba + sectors))
                self.assertEqual(data[(lba - BASE) * SECTOR:(lba - BASE) * SECTOR + size],
                                 (self.directory / os.fsdecode(name)).read_bytes())
                self.assertEqual((owner, group, mode),
                                 (0, 0, 0o644) if name.endswith(b".elf") else (1000, 0, 0o600))
                seen.add(os.fsdecode(name))
        self.assertEqual(seen, {path.name for path in self.files})

    def test_sharded_placement_and_checksum(self):
        self.check_placement(3)

    def test_legacy_sharded_placement_and_checksum(self):
        self.check_placement(2)

    def test_invalid_or_full_shard_does_not_replace_image(self):
        self.image.write_bytes(b"existing")
        for count in ("0", "3", "9"):
            self.assertNotEqual(self.format("--shards", count).returncode, 0)
            self.assertEqual(self.image.read_bytes(), b"existing")
        large = self.directory / "large.txt"
        large.write_bytes(bytes(256 * SECTOR))
        self.assertNotEqual(self.format("--shards", "2", files=[large]).returncode, 0)
        self.assertEqual(self.image.read_bytes(), b"existing")


if __name__ == "__main__":
    unittest.main()
