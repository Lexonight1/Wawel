#!/usr/bin/env python3
import os
import struct
import subprocess
import sys
import tempfile
import zlib

from qemu_board import built, make_image
from ipc_sender_qemu import compile_user_app


def main():
    with tempfile.TemporaryDirectory(prefix="exo-sharded-") as directory:
        probe = compile_user_app("probe", directory)
        filesystem = os.path.join(directory, "fs.img")
        image = os.path.join(directory, "os.img")
        subprocess.run([
            "python3", "tools/mkfs_exo.py", "--shards", "2",
            filesystem, "ports/outbound/exo_config.h", "adapters/user/readme.txt",
            *built("hello.elf", "spinner.elf", "pong.elf", "ns.elf", "fs_server.elf", "fs_router.elf"), probe,
        ], check=True)
        make_image(image, filesystem)
        for phase in ("write", "verify"):
            subprocess.run([
                "python3", "tests/fs_router_qemu.py", "--image", image,
                "--normal-build", "--sharded", "--shard-probe",
                "--persist-test", phase, *sys.argv[1:],
            ], check=True)
            with open(image, "rb") as source:
                source.seek(137 * 512)
                header = bytearray(source.read(512))
            assert header[:8] == b"EXOFS003"
            stored_checksum = struct.unpack_from("<I", header, 64)[0]
            struct.pack_into("<I", header, 64, 0)
            assert stored_checksum == zlib.crc32(header), "Sharded superblock checksum mismatch"


if __name__ == "__main__":
    main()
