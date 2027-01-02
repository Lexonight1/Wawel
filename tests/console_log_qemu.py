#!/usr/bin/env python3
"""The console log (core/console/console_log.h), in a guest: the kernel keeps the text its
console was given, and what a task reads back out of it must be that text.

A build with -DEXO_CONSOLE_LOG_TEST has the shell run its `log` command once while it is
still root, just before it drops its privilege. What the command prints must be, byte for
byte, what the serial port had been given from the kernel's first character to the moment
the command began. Then, at the prompt, where the shell is an ordinary user, the same
command must be refused, and print nothing of the log.

Build first, and build normally again afterwards:

    make EXTRA_CFLAGS=-DEXO_CONSOLE_LOG_TEST && python3 tests/console_log_qemu.py --cpus 4 --kvm && make
    make ARCH=riscv_64 EXTRA_CFLAGS=-DEXO_CONSOLE_LOG_TEST && ARCH=riscv_64 python3 tests/console_log_qemu.py --cpus 4
"""
import re
import subprocess
import sys

from ipc_sender_qemu import require_build_flag

BEGIN = b"[log] begin\r\n"
END = re.compile(rb"\[log\] end ([0-9a-f]+) ([0-9a-f]+)\r\n")
REFUSED = b"log: refused."
# The kernel's first line. What the port carries before it is the firmware's.
KERNEL_BEGINS = b"=== Exokernel 64-bit Booted ==="


def log_text(console):
    """What the console's bytes are in the log: the console puts a carriage return before
    each line feed, and the log keeps what it was given."""
    return console.replace(b"\r\n", b"\n")


def check_boot_readout(console):
    """`console` is every byte the serial port carried from the machine's start to the
    shell's prompt. Returns how many characters the read-out held."""
    start = console.find(BEGIN)
    if start < 0:
        raise RuntimeError("the shell did not read the console log out before its prompt")
    end = END.search(console, start)
    if not end:
        raise RuntimeError("the read-out of the console log has no end line")
    readout = log_text(console[start + len(BEGIN):end.start()])
    printed, missed = (int(number, 16) for number in end.groups())
    if printed != len(readout):
        raise RuntimeError(f"the read-out says it printed {printed} characters and printed {len(readout)}")
    if missed:
        raise RuntimeError(f"the log had lost {missed} characters before the prompt: the boot's "
                           "text no longer fits it, and this test cannot tell what it should hold")
    before = log_text(console[:start])
    kernel = before.find(KERNEL_BEGINS)
    if kernel < 0:
        raise RuntimeError("the kernel's first line is not on the console")
    # The line begins with the line feed the kernel prints before it.
    expected = before[kernel - 1:]
    if readout != expected:
        common = next((i for i, (a, b) in enumerate(zip(readout, expected)) if a != b),
                      min(len(readout), len(expected)))
        raise RuntimeError(
            f"the log is not what the console was given: {len(readout)} characters against "
            f"{len(expected)}, the same for the first {common}; then the log has "
            f"{readout[common:common + 60]!r} and the console had {expected[common:common + 60]!r}")
    return printed


def check_refusal(result):
    """`result` is what the console carried for `log` typed at the prompt."""
    if REFUSED not in result:
        raise RuntimeError("the shell, an ordinary user at its prompt, was not refused the console log")
    if BEGIN in result:
        raise RuntimeError("the console log was read out for an ordinary user")


def main():
    require_build_flag("EXO_CONSOLE_LOG_TEST")
    subprocess.run(["python3", "tests/fs_router_qemu.py", "--normal-build", "--console-log-test",
                    *sys.argv[1:]], check=True)


if __name__ == "__main__":
    main()
