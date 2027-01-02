#!/usr/bin/env python3
"""Measure the working tree's syscall and IPC microbenchmark against another revision's.

    python3 tests/ipc_bench_against.py main            # this tree against main
    python3 tests/ipc_bench_against.py HEAD~3 --rounds 3 --runs 4 --cpus 1

The input is a git revision. The output is the table of tests/ipc_bench_compare.py, the
revision as the older build and this tree as the newer, and the logs it was made from,
kept under benchmark-results/.

It does what was done by hand each time the syscall path changed. The revision is checked
out in a directory of its own and built there; this tree is built here; both are normal
builds, and a build that fails stops the run before anything is measured. The two are
then booted in turn, a round of each after the other, because the host's speed drifts and
two builds measured one after the other differ by that drift. Each build is measured by
its own copy of tests/ipc_bench_qemu.py, so a revision from before a change to the
benchmark is still measured the way it was written to be.

On a PC it needs KVM. With ARCH=riscv_64 it counts instructions, at 1 CPU (TESTING.md).
Arguments it does not know go to tests/ipc_bench_qemu.py.
"""
import argparse
import datetime
import os
import subprocess
import sys
import tempfile

import qemu_board as board

BENCH = ["python3", "tests/ipc_bench_qemu.py", *(["--kvm"] if board.PC else [])]


def name_in(directory):
    """What the tree in `directory` calls this machine: until 2027-01-02 the two virt
    machines were riscv64 and arm64, without the underscore."""
    if os.path.isdir(os.path.join(directory, "adapters", "arch", board.ARCH)):
        return board.ARCH
    return board.ARCH.replace("_", "")


def build(directory):
    """The normal build of the tree in `directory`; stops the run if it fails or if the
    directory was last built with a test flag that the build did not replace."""
    arch = name_in(directory)
    subprocess.run(["make", f"ARCH={arch}"], cwd=directory, check=True, stdout=subprocess.DEVNULL)
    with open(os.path.join(directory, board.BUILD.replace(board.ARCH, arch), ".cflags"), encoding="utf-8") as flags:
        if "-DEXO_" in flags.read():
            sys.exit(f"{directory}: the build has a test flag; this compares normal builds")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("revision", help="the older build: a branch, a tag or a commit")
    parser.add_argument("--rounds", type=int, default=2, help="times each build is measured, in turn (default: 2)")
    parser.add_argument("--runs", type=int, default=4, help="boots per CPU count in a round (default: 4)")
    args, extra = parser.parse_known_args()
    here = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
    os.chdir(here)

    commit = subprocess.run(["git", "rev-parse", "--short", f"{args.revision}^{{commit}}"], check=True,
                            capture_output=True, text=True).stdout.strip()
    stamp = datetime.datetime.now(datetime.timezone.utc).strftime("%Y%m%dT%H%M%SZ")
    logs = os.path.abspath(f"benchmark-results/against-{commit}-{stamp}")
    os.makedirs(logs)

    older = tempfile.mkdtemp(prefix="exo-against-")
    subprocess.run(["git", "worktree", "add", "--detach", older, commit], check=True, stdout=subprocess.DEVNULL,
                   stderr=subprocess.DEVNULL)
    try:
        build(older)
        build(".")
        sides = {"older": (older, []), "newer": (".", [])}
        for round_number in range(1, args.rounds + 1):
            for side, (directory, side_logs) in sides.items():
                log = os.path.join(logs, f"{side}-{round_number}.jsonl")
                print(f"round {round_number} of {args.rounds}: {side} ({commit if side == 'older' else 'this tree'})",
                      flush=True)
                subprocess.run([*BENCH, "--runs", str(args.runs), "--log", log, *extra], cwd=directory, check=True,
                               env={**os.environ, "ARCH": name_in(directory)}, stdout=subprocess.DEVNULL)
                side_logs.append(log)
        subprocess.run(["python3", "tests/ipc_bench_compare.py", "--base", *sides["older"][1],
                        "--new", *sides["newer"][1]], check=True)
        print(f"logs: {os.path.relpath(logs)}")
    finally:
        subprocess.run(["git", "worktree", "remove", "--force", older], check=False)


if __name__ == "__main__":
    main()
