#!/usr/bin/env python3
"""Log what a syscall and an IPC round trip cost (tests/ipc_bench_app.c).

On a PC the unit is the guest's cycles, which under KVM are the host's. On the RISC-V
machine (ARCH=riscv_64) there is no KVM on this host, and time under an emulator measures
the emulator; there the unit is instructions. The emulator is told to count the guest's
time by the instructions it executes (-icount), and the guest's counter, read before and
after each operation, then says how many that was. Such a number compares two kernels'
paths exactly and says nothing about time on a real CPU.

It measures the binaries that are in the machine's build directory and builds nothing but
its own program, so run make first. Arguments it does not know go to
tests/fs_router_qemu.py."""
import argparse
import datetime
import json
import os
import statistics
import subprocess
import tempfile

from ipc_sender_qemu import compile_user_app
import bench_host
import qemu_board as board

OPERATIONS = ("empty", "getpid", "wait_any", "cap_send_recv", "doorbell", "sync_ipc")
# On RISC-V: each instruction is 2^ICOUNT_SHIFT ns of the guest's time, and the counter a
# program reads ticks at 10 MHz (QEMU's virt machine), so one tick is 100 / 128 of one.
ICOUNT_SHIFT = 7
TIMEBASE_NS = 100
UNIT = "cycles" if board.PC else "instructions"
FIELDS = ("samples", "min", "p50", "p99", "max")
TAG = "[IPC BENCH] op="


def make_image(directory):
    filesystem = os.path.join(directory, "fs.img")
    image = os.path.join(directory, "os.img")
    subprocess.run([
        "python3", "tools/mkfs_exo.py", filesystem, "ports/outbound/exo_config.h",
        "adapters/user/readme.txt", *board.built("hello.elf", "ns.elf", "fs_server.elf", "fs_router.elf"),
        compile_user_app("ipc_bench", directory),
    ], check=True)
    board.make_image(image, filesystem)
    return image


def in_units(ticks):
    """A reading of the guest's counter in the unit this machine is measured in."""
    return ticks if board.PC else round(ticks * TIMEBASE_NS / (1 << ICOUNT_SHIFT))


def parse_measurements(output):
    """Return {operation: {field: cycles}} from the guest's "[IPC BENCH] op=" lines."""
    results = {}
    for line in output.splitlines():
        if not line.startswith(TAG):
            continue
        operation, *items = line[len(TAG):].split()
        try:
            fields = {key: int(value) if key == "samples" else in_units(int(value))
                      for key, value in (item.split("=", 1) for item in items)}
        except ValueError as exc:
            raise ValueError(f"invalid benchmark line: {line}") from exc
        if (operation not in OPERATIONS or operation in results or
                tuple(fields) != FIELDS or fields["samples"] <= 0 or
                not 0 < fields["min"] <= fields["p50"] <= fields["p99"] <= fields["max"]):
            raise ValueError(f"unexpected benchmark line: {line}")
        results[operation] = fields
    if tuple(results) != OPERATIONS:
        raise ValueError(f"missing benchmark output:\n{output}")
    return results


def run_guest(image, cpus, extra):
    result = subprocess.run([
        "python3", "tests/fs_router_qemu.py", "--image", image, "--normal-build",
        "--ipc-bench", "--cpus", str(cpus), *extra,
        *([] if board.PC else ["--icount", str(ICOUNT_SHIFT)]),
    ], capture_output=True, text=True)
    if result.returncode:
        raise RuntimeError(f"QEMU run failed ({result.returncode}):\n"
                           f"{result.stdout}\n{result.stderr}")
    return parse_measurements(result.stdout)


def summarize(measurements):
    """Yield one record per CPU count and operation: the median of each field over the
    runs, and the lowest and highest per-run median."""
    groups = {}
    for record in measurements:
        groups.setdefault((record["cpus"], record["op"]), []).append(record)
    for (cpus, operation), group in groups.items():
        medians = [record["p50"] for record in group]
        yield {
            "type": "summary", "cpus": cpus, "op": operation, "runs": len(group),
            "median_min": statistics.median(record["min"] for record in group),
            "median_p50": statistics.median(medians),
            "median_p99": statistics.median(record["p99"] for record in group),
            "p50_low": min(medians), "p50_high": max(medians),
        }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--runs", type=int, default=3, help="boots per CPU count (default: 3)")
    parser.add_argument("--cpus", type=int, nargs="+", default=[1, 4] if board.PC else [1],
                        help="guest CPU counts to measure (default: 1 4; on RISC-V 1, the only one)")
    parser.add_argument("--log", help="new JSONL output file (default: benchmark-results/...)")
    args, extra = parser.parse_known_args()
    if args.runs < 1:
        parser.error("--runs must be at least 1")
    if not board.PC and args.cpus != [1]:
        # Under instruction counting the guest's clock advances with every instruction
        # any CPU executes, and at 4 CPUs the shell's timed wait for the filesystem
        # worker runs out in about half of the boots (TESTING.md).
        parser.error("on RISC-V the microbenchmark measures at 1 CPU only")
    if args.log:
        log_path = args.log
    else:
        os.makedirs("benchmark-results", exist_ok=True)
        stamp = datetime.datetime.now(datetime.timezone.utc).strftime("%Y%m%dT%H%M%S%fZ")
        log_path = f"benchmark-results/ipc-{stamp}.jsonl"

    with open(f"{board.BUILD}/.cflags", encoding="utf-8") as source:
        cflags = source.read().split()
    commit = subprocess.check_output(["git", "rev-parse", "HEAD"], text=True).strip()
    dirty = bool(subprocess.check_output(["git", "status", "--porcelain"], text=True).strip())
    qemu_version = board.qemu_version()
    host_cpus = bench_host.confine_to_fast_cores()
    with open(log_path, "x", encoding="utf-8") as log, \
            tempfile.TemporaryDirectory(prefix="exo-ipc-bench-") as directory:
        def write_record(record):
            log.write(json.dumps(record, sort_keys=True) + "\n")
            log.flush()

        print(f"[ipc-bench] logging to {log_path}", flush=True)
        write_record({
            "type": "metadata", "schema": 1, "commit": commit, "worktree_dirty": dirty,
            "started_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
            "runs": args.runs, "cpus": args.cpus, "qemu_args": extra,
            "build_cflags": cflags, "qemu_version": qemu_version, "host_cpus": host_cpus,
            "arch": board.ARCH, "unit": UNIT,
        })
        image = make_image(directory)
        measurements = []
        try:
            for cpus in args.cpus:
                for run in range(1, args.runs + 1):
                    for operation, fields in run_guest(image, cpus, extra).items():
                        record = {"type": "measurement", "cpus": cpus, "run": run,
                                  "op": operation, **fields}
                        write_record(record)
                        measurements.append(record)
                    print(f"[ipc-bench] cpus={cpus} run={run} done", flush=True)
            print(f"{'cpus':>4}  {'operation':<14}{'min':>10}{'p50':>10}{'p99':>10}"
                  f"   p50 range over {args.runs} run(s), in {UNIT}")
            for summary in summarize(measurements):
                write_record(summary)
                print(f"{summary['cpus']:>4}  {summary['op']:<14}{summary['median_min']:>10.0f}"
                      f"{summary['median_p50']:>10.0f}{summary['median_p99']:>10.0f}"
                      f"   {summary['p50_low']}-{summary['p50_high']}")
            write_record({"type": "complete"})
        except (Exception, KeyboardInterrupt) as exc:
            write_record({"type": "error", "error": str(exc)})
            raise


if __name__ == "__main__":
    main()
