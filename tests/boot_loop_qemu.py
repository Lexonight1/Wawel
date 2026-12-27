#!/usr/bin/env python3
"""Boot the two-shard benchmark image many times and fail if any boot misses the prompt.

Usage: boot_loop_qemu.py <count> [fs_router_qemu.py options, e.g. --ahci --ahci-irq --kvm]

Rare boot failures (1 in 400 has happened) show up only in numbers like these. The log of
each failed boot is kept in build/boot-loop/. Builds with -DEXO_BENCH and restores the
normal build afterwards."""
import os
import subprocess
import sys
import tempfile
import time

import fs_bench_qemu as bench

LOG_DIR = "build/boot-loop"


def main():
    count, options = int(sys.argv[1]), sys.argv[2:]
    label = " ".join(options) or "ide, tcg"
    os.makedirs(LOG_DIR, exist_ok=True)
    failures = 0
    try:
        bench.build("-DEXO_BENCH")
        with tempfile.TemporaryDirectory(prefix="exo-boot-") as directory:
            image = bench.make_image(directory)
            start = time.monotonic()
            for boot in range(count):
                result = subprocess.run(
                    ["python3", "tests/fs_router_qemu.py", "--image", image, "--normal-build",
                     "--sharded", "--boot-only", "--cpus", "4", *options],
                    capture_output=True, text=True)
                if result.returncode:
                    failures += 1
                    name = f"{LOG_DIR}/{'_'.join(options).replace('-', '') or 'ide'}_{boot}.log"
                    with open(name, "w", encoding="utf-8") as log:
                        log.write(result.stdout + "\n" + result.stderr)
            seconds = time.monotonic() - start
    finally:
        bench.build("")
    print(f"{count - failures} of {count} boots reached the prompt ({label}; {seconds:.0f}s)")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
