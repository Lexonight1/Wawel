#!/usr/bin/env python3
"""Build the disk of a machine whose firmware loads the kernel itself: an identity sector,
the shell where the shell loader reads it and the filesystem where the programs that
mount it look, at the sectors every disk of this system uses. The other sectors before
the shell, which hold the boot loader and the kernel on a PC, stay empty.

The identity sector is how the kernel tells this disk from others (boot_vol= among its
arguments): eight bytes of magic and a 16-byte ID, in the sector where a PC's disk has
the boot loader that carries its ID. The ID is the one given; otherwise the
filesystem's own volume ID, so that an image has one identity; otherwise random."""
import argparse
from pathlib import Path
import uuid

from mkboot_image import filesystem_volume_id
from mkfs_exo import parse_layout

SECTOR_SIZE = 512
SHELL_SECTORS = 64  # SHELL_DISK_SECTORS: the shell's slot ends where the filesystem starts
IDENTITY_LBA = 1    # STAGE2_LBA
IDENTITY_MAGIC = b"EXOVOLID"


def identity_sector(volume_id):
    if len(volume_id) != 16 or not any(volume_id):
        raise ValueError("volume ID must be 16 bytes and not all zero")
    return (IDENTITY_MAGIC + volume_id).ljust(SECTOR_SIZE, b"\0")


def read_volume_id(image_path):
    """The ID in a disk image's identity sector."""
    with Path(image_path).open("rb") as image:
        image.seek(IDENTITY_LBA * SECTOR_SIZE)
        sector = image.read(SECTOR_SIZE)
    if not sector.startswith(IDENTITY_MAGIC):
        raise ValueError("image has no identity sector")
    return sector[len(IDENTITY_MAGIC):len(IDENTITY_MAGIC) + 16]


def build_image(shell, filesystem, base_lba, fs_sectors, *, volume_id=None):
    if len(shell) != SHELL_SECTORS * SECTOR_SIZE:
        raise ValueError("invalid shell slot size")
    if len(filesystem) != fs_sectors * SECTOR_SIZE:
        raise ValueError("filesystem image must exactly fill its partition")
    if volume_id is None:
        volume_id = filesystem_volume_id(filesystem) or uuid.uuid4().bytes
    shell_lba = base_lba - SHELL_SECTORS
    before = bytes(IDENTITY_LBA * SECTOR_SIZE) + identity_sector(volume_id)
    return before.ljust(shell_lba * SECTOR_SIZE, b"\0") + shell + filesystem


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output")
    parser.add_argument("filesystem")
    parser.add_argument("--shell", required=True)
    parser.add_argument("--config", default="ports/outbound/exo_config.h")
    parser.add_argument("--volume-id", metavar="HEX", help="32 hex digits")
    args = parser.parse_args()
    base_lba, fs_sectors, *_ = parse_layout(args.config)
    volume_id = bytes.fromhex(args.volume_id) if args.volume_id else None
    Path(args.output).write_bytes(build_image(Path(args.shell).read_bytes(),
                                              Path(args.filesystem).read_bytes(),
                                              base_lba, fs_sectors, volume_id=volume_id))


if __name__ == "__main__":
    main()
