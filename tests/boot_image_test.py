#!/usr/bin/env python3
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from mkboot_image import build_image, read_boot_volume_id
from mkfs_exo import parse_layout
import mkdisk_image

LAYOUT = parse_layout(Path(__file__).resolve().parents[1] / "ports/outbound/exo_config.h")
SHELL = slice(1408 * 512, 2048 * 512)            # the shell's place on every disk
TABLES = slice(137 * 512, 393 * 512)             # the filesystem's two areas
DATA = slice(2048 * 512, (2048 + 32768) * 512)
DISK_BYTES = DATA.stop


def filesystem_image(head=b""):
    """A filesystem of the writable format's size: its two areas, and the gap between them."""
    tables = (head + b"F" * (256 * 512))[:256 * 512] if not head else head.ljust(256 * 512, b"\0")
    return tables + bytes((2048 - 393) * 512) + b"D" * (32768 * 512)


class DiskImageTest(unittest.TestCase):
    """The disk of a machine whose firmware loads the kernel (tools/mkdisk_image.py)."""

    def setUp(self):
        self.shell = b"H" * (640 * 512)
        self.filesystem = filesystem_image()

    def image(self, **overrides):
        args = dict(shell=self.shell, filesystem=self.filesystem, layout=LAYOUT)
        args.update(overrides)
        return mkdisk_image.build_image(**args)

    def test_layout_and_identity_sector(self):
        volume = bytes(range(1, 17))
        image = self.image(volume_id=volume)
        self.assertEqual(len(image), DISK_BYTES)
        self.assertEqual(image[:512], bytes(512))                       # no boot sector
        self.assertEqual(image[512:520], b"EXOVOLID")
        self.assertEqual(image[520:536], volume)
        self.assertEqual(image[536:TABLES.start], bytes(TABLES.start - 536))
        self.assertEqual(image[TABLES] + bytes((2048 - 393) * 512) + image[DATA], self.filesystem)
        self.assertEqual(image[TABLES.stop:SHELL.start], bytes(SHELL.start - TABLES.stop))
        self.assertEqual(image[SHELL], self.shell)

    def test_an_older_filesystem_has_the_first_area_alone(self):
        old = b"O" * (256 * 512)
        image = self.image(filesystem=old)
        self.assertEqual(len(image), DISK_BYTES)
        self.assertEqual(image[TABLES], old)
        self.assertEqual(image[DATA], bytes(32768 * 512))

    def test_identity_comes_from_the_filesystem_or_is_random(self):
        self.assertNotEqual(self.image()[520:536], self.image()[520:536])
        self.assertNotEqual(self.image()[520:536], bytes(16))
        # A filesystem that carries a volume ID gives the image that ID.
        volume = bytes(range(0xA0, 0xB0))
        for magic in (b"EXOFS003", b"EXOFS004"):
            named = filesystem_image(magic + bytes(64) + volume)
            self.assertEqual(self.image(filesystem=named)[520:536], volume)
            self.assertEqual(self.image(filesystem=named, volume_id=bytes([7] * 16))[520:536], bytes([7] * 16))
        # An older format has no such field: whatever lies there is not taken.
        old = (b"EXOFS002" + bytes(64) + volume).ljust(256 * 512, b"\0")
        self.assertNotEqual(self.image(filesystem=old)[520:536], volume)

    def test_rejects_invalid_sizes_and_identities(self):
        for overrides in ({"shell": self.shell[:-1]}, {"filesystem": self.filesystem + b"x"},
                          {"filesystem": self.filesystem[:-512]},
                          # Something where the kernel's rest and the shell are to go.
                          {"filesystem": self.filesystem[:256 * 512] + b"x" + self.filesystem[256 * 512 + 1:]},
                          {"volume_id": bytes(16)}, {"volume_id": bytes(15)}):
            with self.subTest(overrides=list(overrides)):
                with self.assertRaises(ValueError):
                    self.image(**overrides)

    def test_reads_the_identity_back(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "disk.img"
            path.write_bytes(self.image(volume_id=bytes(range(16, 32))))
            self.assertEqual(mkdisk_image.read_volume_id(path), bytes(range(16, 32)))
            path.write_bytes(bytes(393 * 512))
            with self.assertRaises(ValueError):
                mkdisk_image.read_volume_id(path)


class BootImageTest(unittest.TestCase):
    def setUp(self):
        self.stage1 = b"S" * 512
        self.stage2 = b"\xeb\x18EXK2" + bytes(4090)
        self.shell = b"H" * (640 * 512)
        self.filesystem = filesystem_image()

    def image(self, kernel, **overrides):
        args = dict(stage1=self.stage1, stage2=self.stage2, kernel=kernel,
                    shell=self.shell, filesystem=self.filesystem, layout=LAYOUT)
        args.update(overrides)
        return build_image(**args)

    def test_fixed_partition_and_dynamic_kernel(self):
        for size in (1, 32768, 32769, 65536, 65537, 524288):
            with self.subTest(size=size):
                kernel = bytes(i % 251 for i in range(size))
                image = self.image(kernel)
                self.assertEqual(len(image), DISK_BYTES)
                sectors = (size + 511) // 512
                self.assertEqual(struct.unpack_from("<I", image, 512 + 6)[0], sectors)
                self.assertNotEqual(image[512 + 10:512 + 26], bytes(16))
                self.assertEqual(image[SHELL], self.shell)
                self.assertEqual(image[TABLES] + bytes((2048 - 393) * 512) + image[DATA], self.filesystem)
                self.assertEqual(image[73 * 512:TABLES.start], bytes(64 * 512))  # where the shell was
                loaded = image[9 * 512:73 * 512] + image[TABLES.stop:SHELL.start]
                self.assertEqual(loaded[:size], kernel)
                self.assertEqual(loaded[size:], bytes(len(loaded) - size))

    def test_rejects_invalid_sizes_and_layout(self):
        for kernel in (b"", bytes(524289)):
            with self.subTest(size=len(kernel)), self.assertRaises(ValueError):
                self.image(kernel)
        for override in (dict(filesystem=b""), dict(layout=LAYOUT | {"KERNEL_LBA": 10}),
                         dict(layout=LAYOUT | {"EXOFS_END_LBA": 394}), dict(stage2=bytes(4096)),
                         dict(shell=b""), dict(boot_volume_id=bytes(16)),
                         dict(boot_volume_id=b"short")):
            with self.subTest(override=list(override)), self.assertRaises(ValueError):
                self.image(b"K", **override)

    def test_distinct_image_ids_and_explicit_identity(self):
        first = self.image(b"K")
        second = self.image(b"K")
        self.assertNotEqual(first[522:538], second[522:538])
        identity = bytes(range(16))
        self.assertEqual(self.image(b"K", boot_volume_id=identity)[522:538], identity)

    def test_image_takes_the_filesystem_identity(self):
        """One identity per image: Stage 2 carries the filesystem's volume ID if it has one."""
        identity = bytes(range(0x40, 0x50))
        filesystem = bytearray(256 * 512)
        filesystem[:8] = b"EXOFS003"
        filesystem[72:88] = identity
        self.assertEqual(self.image(b"K", filesystem=bytes(filesystem))[522:538], identity)
        # An ID given outright still decides.
        chosen = bytes(range(16))
        self.assertEqual(self.image(b"K", filesystem=bytes(filesystem),
                                    boot_volume_id=chosen)[522:538], chosen)
        # No ID in the filesystem, or a format without the field: a random one, as before.
        filesystem[72:88] = bytes(16)
        without = self.image(b"K", filesystem=bytes(filesystem))[522:538]
        self.assertTrue(any(without))
        self.assertNotEqual(without, self.image(b"K", filesystem=bytes(filesystem))[522:538])
        filesystem[:8] = b"EXOFS002"
        filesystem[72:88] = identity
        self.assertNotEqual(self.image(b"K", filesystem=bytes(filesystem))[522:538], identity)

    def test_explicit_identity_reuse(self):
        with tempfile.TemporaryDirectory(prefix="exo-boot-image-") as directory:
            path = Path(directory)
            source = path / "original.img"
            original = self.image(b"K", boot_volume_id=bytes(range(16)))
            source.write_bytes(original)
            inputs = {
                "stage1": self.stage1, "stage2": self.stage2, "kernel": b"K",
                "shell": self.shell, "filesystem": self.filesystem,
            }
            for name, contents in inputs.items():
                (path / name).write_bytes(contents)
            output = path / "replacement.img"
            subprocess.run([sys.executable, "tools/mkboot_image.py", str(output),
                            str(path / "filesystem"), "--stage1", str(path / "stage1"),
                            "--stage2", str(path / "stage2"), "--kernel", str(path / "kernel"),
                            "--shell", str(path / "shell"), "--boot-volume-id-from", str(source)],
                           check=True)
            self.assertEqual(read_boot_volume_id(output), bytes(range(16)))
            self.assertEqual(source.read_bytes(), original)
            source.write_bytes(bytes(1024))
            with self.assertRaises(ValueError):
                read_boot_volume_id(source)


if __name__ == "__main__":
    unittest.main()
