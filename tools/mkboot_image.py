#!/usr/bin/env python3
"""Build a boot image without moving the shell or the ExoFS partition."""
import argparse
from pathlib import Path
import struct
import uuid

from mkfs_exo import parse_layout

SECTOR_SIZE = 512
STAGE2_SECTORS = 8
KERNEL_HEAD_SECTORS = 64
SHELL_SECTORS = 64
KERNEL_TAIL_LBA = 393
KERNEL_MAX_SECTORS = 1024
MIN_IMAGE_BYTES = 1024 * 1024
STAGE2_HEADER = b"\xeb\x18EXK2"
FS_VOLUME_ID_OFFSET = 72  # struct exofs_superblock.volume_id (core/exofs/exofs.h)


def read_boot_volume_id(image_path):
    with Path(image_path).open("rb") as image:
        image.seek(SECTOR_SIZE)
        header = image.read(len(STAGE2_HEADER) + 20)
    if not header.startswith(STAGE2_HEADER) or len(header) != len(STAGE2_HEADER) + 20:
        raise ValueError("source image has no compatible boot volume ID")
    identity = header[len(STAGE2_HEADER) + 4:]
    if not any(identity):
        raise ValueError("source image has an empty boot volume ID")
    return identity


def filesystem_volume_id(filesystem):
    """The volume ID in an EXOFS003 superblock, or None if the filesystem has none."""
    identity = filesystem[FS_VOLUME_ID_OFFSET:FS_VOLUME_ID_OFFSET + 16]
    return identity if filesystem.startswith(b"EXOFS003") and any(identity) else None


def build_image(stage1, stage2, kernel, shell, filesystem, base_lba, fs_sectors,
                *, boot_volume_id=None):
    """Assemble the boot image. The boot volume ID stamped into Stage 2 is the one given;
    otherwise the filesystem's own, so that an image has one identity; otherwise random."""
    if len(stage1) != SECTOR_SIZE or len(stage2) != STAGE2_SECTORS * SECTOR_SIZE:
        raise ValueError("invalid stage 1 or stage 2 size")
    if not stage2.startswith(STAGE2_HEADER):
        raise ValueError("stage 2 kernel-size header is missing or incompatible")
    if len(shell) != SHELL_SECTORS * SECTOR_SIZE:
        raise ValueError("invalid shell slot size")
    if (1 + STAGE2_SECTORS + KERNEL_HEAD_SECTORS + SHELL_SECTORS != base_lba or
            base_lba + fs_sectors != KERNEL_TAIL_LBA):
        raise ValueError("filesystem layout disagrees with stage 2's fixed kernel slots")
    if len(filesystem) != fs_sectors * SECTOR_SIZE:
        raise ValueError("filesystem image must exactly fill the fixed partition")
    kernel_sectors = (len(kernel) + SECTOR_SIZE - 1) // SECTOR_SIZE
    if not 0 < kernel_sectors <= KERNEL_MAX_SECTORS:
        raise ValueError("kernel must fit the 512 KiB low-memory loading window")
    if boot_volume_id is None:
        boot_volume_id = filesystem_volume_id(filesystem) or uuid.uuid4().bytes
    if len(boot_volume_id) != 16 or not any(boot_volume_id):
        raise ValueError("boot volume ID must be 16 bytes and not all zero")

    stage2 = bytearray(stage2)
    struct.pack_into("<I", stage2, len(STAGE2_HEADER), kernel_sectors)
    stage2[len(STAGE2_HEADER) + 4:len(STAGE2_HEADER) + 20] = boot_volume_id
    head_size = KERNEL_HEAD_SECTORS * SECTOR_SIZE
    head = kernel[:head_size].ljust(head_size, b"\0")
    tail = kernel[head_size:].ljust(max(0, kernel_sectors * SECTOR_SIZE - head_size), b"\0")
    return (stage1 + stage2 + head + shell + filesystem + tail).ljust(MIN_IMAGE_BYTES, b"\0")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output")
    parser.add_argument("filesystem")
    parser.add_argument("--stage1", default="build/stage1.bin")
    parser.add_argument("--stage2", default="build/stage2.bin")
    parser.add_argument("--kernel", default="build/kernel.bin")
    parser.add_argument("--shell", default="build/shell_disk.bin")
    parser.add_argument("--config", default="ports/outbound/exo_config.h")
    parser.add_argument("--boot-volume-id-from", metavar="IMAGE",
                        help="copy the identity from an existing image intended for replacement")
    args = parser.parse_args()

    sources = [args.stage1, args.stage2, args.kernel, args.shell, args.filesystem, args.config]
    if args.boot_volume_id_from:
        sources.append(args.boot_volume_id_from)
    if Path(args.output).resolve() in {Path(path).resolve() for path in sources}:
        parser.error("output must not overwrite an input")
    base, sectors, *_ = parse_layout(args.config)
    try:
        components = [Path(path).read_bytes() for path in sources[:5]]
        identity = read_boot_volume_id(args.boot_volume_id_from) if args.boot_volume_id_from else None
        image = build_image(*components, base, sectors, boot_volume_id=identity)
    except ValueError as exc:
        parser.error(str(exc))
    Path(args.output).write_bytes(image)


if __name__ == "__main__":
    main()
