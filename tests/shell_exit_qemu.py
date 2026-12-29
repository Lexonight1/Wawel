#!/usr/bin/env python3
"""Type 'exit' at the shell prompt and require the console task and the keyboard driver to
end as well.

The shell's exit sets the shutdown flag of the console input ring it reads and wakes that
ring's producer, the console task (task 3: init is the first task and starts the keyboard
driver, then the console task). The console task does the same to the ring it reads, whose
producer is the keyboard driver (task 2), and exits; the driver revokes its capabilities
and exits. Fails unless the kernel reports both tasks ending without an error.
Runs build/os.img as it is, at 4 CPUs under TCG."""
import json
import os
import selectors
import socket
import subprocess
import sys
import tempfile
import time
from qemu_board import QEMU, cpu_options

IMAGE = "build/os.img"
EXPECTED = (b"Terminating Task 0x0000000000000003 (clean SYS_EXIT",   # the console task
            b"Terminating Task 0x0000000000000002 (clean SYS_EXIT")   # the keyboard driver


def main():
    with tempfile.TemporaryDirectory(prefix="exo-exit-") as directory:
        qmp_path = os.path.join(directory, "qmp.sock")
        qemu = subprocess.Popen(
            [QEMU, "-smp", "4", "-display", "none", "-serial", "stdio",
             "-monitor", "none", "-qmp", f"unix:{qmp_path},server=on,wait=off", "-no-reboot",
             "-drive", f"format=raw,file={IMAGE},snapshot=on", *cpu_options()],
            stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        try:
            selector = selectors.DefaultSelector()
            selector.register(qemu.stdout, selectors.EVENT_READ)
            output = bytearray()

            def wait_for(needle, start=0, timeout=30):
                deadline = time.monotonic() + timeout
                while needle not in output[start:]:
                    if time.monotonic() > deadline:
                        return False
                    if selector.select(0.2):
                        output.extend(os.read(qemu.stdout.fileno(), 4096))
                return True

            if not wait_for(b"exo> "):
                raise RuntimeError("the shell prompt never appeared")
            monitor = socket.socket(socket.AF_UNIX)
            monitor.connect(qmp_path)
            stream = monitor.makefile("rwb", buffering=0)
            json.loads(stream.readline())

            def qmp(name, arguments=None):
                request = {"execute": name}
                if arguments:
                    request["arguments"] = arguments
                stream.write(json.dumps(request).encode() + b"\n")
                while True:
                    reply = json.loads(stream.readline())
                    if "return" in reply or "error" in reply:
                        return reply

            qmp("qmp_capabilities")
            start = len(output)
            for key in ("e", "x", "i", "t", "ret"):
                qmp("human-monitor-command", {"command-line": f"sendkey {key} 30"})
                time.sleep(0.05)
            for task in EXPECTED:
                if not wait_for(task, start, 10):
                    print(bytes(output[start:]).decode(errors="replace"))
                    raise RuntimeError("the console task and the keyboard driver did not both end "
                                       "after the shell's exit")
            if b"exited with non-zero status" in output:
                print(bytes(output[start:]).decode(errors="replace"))
                raise RuntimeError("a task ended with an error")
            print("Shell exit ended the console task and the keyboard driver (4 CPU(s))")
        finally:
            qemu.kill()
            qemu.wait()


if __name__ == "__main__":
    sys.exit(main())
