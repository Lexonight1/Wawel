#!/usr/bin/env python3
"""A task that holds a device's queue tries to make the device read or write memory it
was never given, and the kernel must refuse every attempt.

A build with -DEXO_QUEUE_ATTACK_TEST has init hand the queue of a second GPU to a task of
the built-in image (queue_attack_task() in adapters/user/drivers/virtio_gpu_driver.c).
The task tries: its answer written to memory that is not mapped, to its own code, to a
frame it may only read, past the end of a frame; the command that tells a GPU where
memory is, sent in a buffer of the task's own with an address of its choosing, split
over two buffers, with an entry the kernel was not asked to write, with an entry longer
than its frame, naming a frame it may only read or memory that is not mapped; a command
the kernel does not know; an address in a command that names no memory; and the
capability itself mapped, copied, or stood in for by another. Between the attempts two
commands in order must go through, so a kernel that refuses everything fails. Init
itself must be refused the device's registers.

The machine is the virt machine of RISC-V or ARM, started with a second GPU; a PC has no
such device. Build first, and build normally again afterwards:

    make ARCH=riscv_64 EXTRA_CFLAGS=-DEXO_QUEUE_ATTACK_TEST && ARCH=riscv_64 python3 tests/queue_attack_qemu.py --cpus 4 && make ARCH=riscv_64
    make ARCH=arm_64 EXTRA_CFLAGS=-DEXO_QUEUE_ATTACK_TEST && ARCH=arm_64 python3 tests/queue_attack_qemu.py --cpus 4 && make ARCH=arm_64

With --icount, on a RISC-V build that also has -DEXO_QUEUE_COST, it says what a request
costs the task that makes it, in instructions: the emulator counts the guest's time by the
instructions it executes, and the task reads the counter around the call that puts a
request in and around the call that takes it back (as tests/ipc_bench_qemu.py does):

    make ARCH=riscv_64 EXTRA_CFLAGS="-DEXO_QUEUE_ATTACK_TEST -DEXO_QUEUE_COST" && \\
        ARCH=riscv_64 python3 tests/queue_attack_qemu.py --cpus 1 --icount && make ARCH=riscv_64
"""
import argparse
import os
import re
import selectors
import subprocess
import sys
import time

from ipc_sender_qemu import require_build_flag
from qemu_board import ARCH, IMAGE, PC, QEMU, boot_options, cpu_options

PASS = b"[QUEUE ATTACK TEST] PASS: 16 attempts refused, 2 commands in order taken"
ALARMS = (b"[QUEUE ATTACK TEST] FAIL", b"FAULT CONTAINMENT", b"KERNEL RING-0 EXCEPTION", b"[init] FATAL",
          b"exited with non-zero status", b"[VIRTIO] A task's device")
PROMPT = b"exo> "
COST = re.compile(rb"\[QUEUE ATTACK TEST\] cost samples=(\d+) submit=(\d+) take=(\d+)")
# Each instruction is 2^ICOUNT_SHIFT ns of the guest's time, and the counter a program
# reads ticks every TIMEBASE_NS (QEMU's RISC-V virt machine): as tests/ipc_bench_qemu.py.
ICOUNT_SHIFT, TIMEBASE_NS = 7, 100


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--cpus", type=int, required=True)
    parser.add_argument("--icount", action="store_true",
                        help="count the guest's time in instructions and report what a request costs")
    args = parser.parse_args()
    if PC:
        sys.exit("a PC has no device whose queue the kernel keeps: run with ARCH=riscv_64, riscv_32 or arm_64")
    require_build_flag("EXO_QUEUE_ATTACK_TEST")
    if args.icount:
        require_build_flag("EXO_QUEUE_COST")
        if ARCH != "riscv_64" or args.cpus != 1:
            sys.exit("--icount is for ARCH=riscv_64 at --cpus 1: one thread of the emulator counts instructions")

    qemu = subprocess.Popen(
        [QEMU, "-smp", str(args.cpus), "-display", "none", "-serial", "stdio", "-monitor", "none", "-no-reboot",
         *boot_options(IMAGE), "-device", "virtio-gpu-device", *cpu_options(),
         *(["-accel", "tcg,thread=single", "-icount", f"shift={ICOUNT_SHIFT}"] if args.icount else [])],
        stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    output = bytearray()
    try:
        selector = selectors.DefaultSelector()
        selector.register(qemu.stdout, selectors.EVENT_READ)
        deadline = time.monotonic() + 60
        # The test's line, and then the prompt: the machine came up beside it, its own
        # display and keyboard driven through the same calls.
        while not (PASS in output and PROMPT in output):
            for alarm in ALARMS:
                if alarm in output:
                    raise RuntimeError(f"the guest printed {alarm.decode()!r}")
            if time.monotonic() > deadline or qemu.poll() is not None:
                raise RuntimeError("the test's result or the shell's prompt did not come")
            if selector.select(0.2):
                output.extend(os.read(qemu.stdout.fileno(), 4096))
    except Exception:
        print(output.decode(errors="replace"))
        raise
    finally:
        qemu.kill()
        qemu.wait()
    print(f"Queue attack: 16 attempts to misuse a device's queue refused, 2 commands in order taken, "
          f"and the system came up beside it ({args.cpus} CPU(s))")
    if args.icount:
        cost = COST.search(bytes(output))
        if not cost:
            raise RuntimeError("the task did not say what a request costs")
        samples, submit, take = map(int, cost.groups())
        instructions = lambda ticks: round(ticks * TIMEBASE_NS / (1 << ICOUNT_SHIFT))  # noqa: E731
        print(f"Queue cost: {instructions(submit)} instructions to put a request in, {instructions(take)} to "
              f"take it back (the shortest of {samples} each; a command of a copied buffer and one pinned buffer)")


if __name__ == "__main__":
    main()
