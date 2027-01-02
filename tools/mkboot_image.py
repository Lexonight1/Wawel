#!/usr/bin/env python3
"""Build a PC's disk: the boot loader, the kernel in its two places, the shell and the
filesystem, each at the sectors exo_config.h gives it."""
import argparse
from pathlib import Path
import struct
import uuid

from mkfs_exo import parse_layout, place_filesystem, write_sparse

SECTOR_SIZE = 512
STAGE2_SECTORS = 8
KERNEL_HEAD_SECTORS = 64
KERNEL_LBA = 9         # what stage 2 is built with (adapters/boot/boot.inc)
KERNEL_TAIL_LBA = 393
KERNEL_MAX_SECTORS = 1024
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
    """The volume ID in an EXOFS003 or EXOFS004 superblock, or None if there is none."""
    identity = filesystem[FS_VOLUME_ID_OFFSET:FS_VOLUME_ID_OFFSET + 16]
    return identity if filesystem.startswith((b"EXOFS003", b"EXOFS004")) and any(identity) else None


def empty_disk(layout):
    return bytearray(layout["EXOFS_DATA_END_LBA"] * SECTOR_SIZE)


def place_shell(image, shell, layout):
    if len(shell) != layout["SHELL_DISK_SECTORS"] * SECTOR_SIZE:
        raise ValueError("invalid shell slot size")
    start = layout["SHELL_DISK_LBA"] * SECTOR_SIZE
    image[start:start + len(shell)] = shell


def build_image(stage1, stage2, kernel, shell, filesystem, layout, *, boot_volume_id=None):
    """Assemble the boot image. The boot volume ID stamped into Stage 2 is the one given;
    otherwise the filesystem's own, so that an image has one identity; otherwise random."""
    if len(stage1) != SECTOR_SIZE or len(stage2) != STAGE2_SECTORS * SECTOR_SIZE:
        raise ValueError("invalid stage 1 or stage 2 size")
    if not stage2.startswith(STAGE2_HEADER):
        raise ValueError("stage 2 kernel-size header is missing or incompatible")
    if (layout["KERNEL_LBA"], layout["EXOFS_END_LBA"]) != (KERNEL_LBA, KERNEL_TAIL_LBA):
        raise ValueError("the disk layout disagrees with stage 2's fixed kernel slots")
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
    head, tail = (kernel[:KERNEL_HEAD_SECTORS * SECTOR_SIZE], kernel[KERNEL_HEAD_SECTORS * SECTOR_SIZE:])
    image = empty_disk(layout)
    place_filesystem(image, filesystem, layout)
    place_shell(image, shell, layout)
    for lba, part in ((0, stage1), (1, stage2), (KERNEL_LBA, head), (KERNEL_TAIL_LBA, tail)):
        image[lba * SECTOR_SIZE:lba * SECTOR_SIZE + len(part)] = part
    return bytes(image)


# The parts of an image that a machine's build makes, and what it calls them.
PARTS = {"stage1": "stage1.bin", "stage2": "stage2.bin", "kernel": "kernel.bin", "shell": "shell_disk.bin"}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output")
    parser.add_argument("filesystem")
    parser.add_argument("--build", metavar="DIRECTORY",
                        help="where the parts below are that are not named: a machine's build "
                             "directory (build for x86_64, build/x86_32)")
    for part in PARTS:
        parser.add_argument(f"--{part}")
    parser.add_argument("--config", default="ports/outbound/exo_config.h")
    parser.add_argument("--boot-volume-id-from", metavar="IMAGE",
                        help="copy the identity from an existing image intended for replacement")
    args = parser.parse_args()

    # No directory is assumed: an image of one machine with another's kernel in it is made
    # without a word and does not boot.
    for part, name in PARTS.items():
        if getattr(args, part) is None:
            if args.build is None:
                parser.error(f"--build or --{part} must say which machine's {name} this is")
            setattr(args, part, f"{args.build}/{name}")
    sources = [args.stage1, args.stage2, args.kernel, args.shell, args.filesystem, args.config]
    if args.boot_volume_id_from:
        sources.append(args.boot_volume_id_from)
    if Path(args.output).resolve() in {Path(path).resolve() for path in sources}:
        parser.error("output must not overwrite an input")
    layout = parse_layout(args.config)
    try:
        stage1, stage2, kernel, shell, filesystem = [Path(path).read_bytes() for path in sources[:5]]
        identity = read_boot_volume_id(args.boot_volume_id_from) if args.boot_volume_id_from else None
        image = build_image(stage1, stage2, kernel, shell, filesystem, layout, boot_volume_id=identity)
    except ValueError as exc:
        parser.error(str(exc))
    write_sparse(args.output, image)


if __name__ == "__main__":
    main()
