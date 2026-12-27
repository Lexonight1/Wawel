#!/usr/bin/env python3
"""Log repeated ATA-under-BKL and dedicated-lock QEMU measurements."""
import argparse
import datetime
import hashlib
import json
import os
import statistics
import subprocess
import tempfile

import bench_host
from ipc_sender_qemu import compile_user_app
import qemu_board as board

TARGETS = ["build/stage1.bin", "build/stage2.bin", "build/kernel.bin", "build/shell_disk.bin",
           "build/hello.elf", "build/spinner.elf", "build/pong.elf", "build/ns.elf",
           "build/fs_server.elf", "build/fs_router.elf"]
VARIANTS = {
    "before": "-DEXO_BENCH -DEXO_ATA_HOLD_BKL",
    "after": "-DEXO_BENCH",
}
WORKLOAD_FILES = (
    "tests/bench_app.c", "tests/bench_mixed_app.c", "tests/bench_probe_app.c",
    "tests/bench_common.h",
    "adapters/user/sdk/exo_fs_bench.h",
)


def workload_fingerprint():
    digest = hashlib.sha256()
    for path in WORKLOAD_FILES:
        digest.update(path.encode() + b"\0")
        with open(path, "rb") as source:
            digest.update(source.read())
    return digest.hexdigest()


def build(flags):
    subprocess.run(["make", "-B", f"EXTRA_CFLAGS={flags}", *TARGETS], check=True,
                   stdout=subprocess.DEVNULL)


def parse_host_cycles(output):
    """The boot's host-speed reading, from its one "[BENCH] host cycles=" line."""
    lines = [line for line in output.splitlines() if line.startswith("[BENCH] host ")]
    if len(lines) != 1:
        raise ValueError(f"expected one host-speed line, found {len(lines)}:\n{output}")
    name, _, value = lines[0][len("[BENCH] host "):].partition("=")
    if name != "cycles" or not value.isdigit() or int(value) == 0:
        raise ValueError(f"invalid host-speed line: {lines[0]}")
    return int(value)


def full_speed_runs(measurements, group):
    """{group value: the measurements of its runs whose host CPU was at full speed}, from
    measurements that each carry a "run", a "host_cycles" and the field named `group`.
    Prints which runs were left out (bench_host.at_full_speed)."""
    runs = {}
    for record in measurements:
        runs.setdefault(record[group], {}).setdefault(record["run"], []).append(record)
    kept = bench_host.at_full_speed(
        {name: list(by_run.values()) for name, by_run in runs.items()},
        lambda boot: boot[0]["host_cycles"], "[bench] ")
    for name, boots in kept.items():
        if not boots:
            raise ValueError(f"{name}: no run on a host CPU at full speed")
    return {name: [record for boot in boots for record in boot] for name, boots in kept.items()}


def parse_measurements(output):
    host_cycles = parse_host_cycles(output)
    timings, occupancy = {}, {}
    timing_fields = {
        "qd", "getpid_max", "getpid_samples", "probe_tsc_cycles", "lat_min", "lat_p50",
        "lat_p99", "cyc_per_op", "measure_tsc_cycles", "completions",
    }
    occupancy_fields = {
        "qd", "router_jobs_peak", "router_queued_peak", "worker_slots_total_peak",
        "occupancy_samples", "slots_total_sum", "slots0", "slots1", "slots_sum0", "slots_sum1",
        "ring_observed0", "ring_observed1", "ring_sum0", "ring_sum1",
        "submissions0", "submissions1",
    }
    for line in output.splitlines():
        if line.startswith("[BENCH] qd="):
            target, required, items = timings, timing_fields, line.split()[1:]
        elif line.startswith("[BENCH] occupancy qd="):
            target, required, items = occupancy, occupancy_fields, line.split()[2:]
        else:
            continue
        try:
            fields = {}
            for item in items:
                key, value = item.split("=", 1)
                if key in fields:
                    raise ValueError(f"duplicate field {key}")
                fields[key] = int(value)
        except ValueError as exc:
            raise ValueError(f"invalid benchmark line: {line}") from exc
        if set(fields) != required:
            raise ValueError(f"unexpected benchmark fields: {line}")
        qd = fields["qd"]
        if qd not in (1, 28) or qd in target:
            raise ValueError(f"unexpected or duplicate queue depth: {qd}")
        target[qd] = fields
    if set(timings) != {1, 28} or set(occupancy) != {1, 28}:
        raise ValueError(f"missing benchmark output:\n{output}")

    results = {}
    for qd in (1, 28):
        fields = {**timings[qd], **occupancy[qd], "host_cycles": host_cycles}
        if (fields["completions"] != (200 if qd == 1 else 600) or
                fields["submissions0"] + fields["submissions1"] != fields["completions"] or
                fields["occupancy_samples"] != fields["completions"] or
                fields["slots_total_sum"] != fields["slots_sum0"] + fields["slots_sum1"] or
                not fields["occupancy_samples"] <= fields["slots_total_sum"] <=
                fields["occupancy_samples"] * fields["worker_slots_total_peak"] or
                fields["getpid_samples"] <= 0 or fields["probe_tsc_cycles"] <= 0 or
                fields["measure_tsc_cycles"] <= 0 or fields["getpid_max"] <= 0 or
                not 0 < fields["lat_min"] <= fields["lat_p50"] <= fields["lat_p99"] or
                not 0 < fields["worker_slots_total_peak"] <= qd or
                not 0 < fields["router_jobs_peak"] <= qd or
                not 0 <= fields["router_queued_peak"] <= fields["router_jobs_peak"] or
                any(not 0 <= fields[f"ring_observed{i}"] <= fields[f"slots{i}"] <= 28
                    for i in range(2)) or
                any(not 0 <= fields[f"slots_sum{i}"] <=
                    fields["occupancy_samples"] * fields[f"slots{i}"] or
                    not 0 <= fields[f"ring_sum{i}"] <=
                    fields[f"submissions{i}"] * fields[f"ring_observed{i}"]
                    for i in range(2)) or
                max(fields["slots0"], fields["slots1"]) > fields["worker_slots_total_peak"] or
                fields["worker_slots_total_peak"] > fields["slots0"] + fields["slots1"]):
            raise ValueError(f"inconsistent benchmark measurement: {line}")
        fields["getpid_per_million_tsc"] = (
            fields["getpid_samples"] * 1_000_000 / fields["probe_tsc_cycles"])
        fields["worker_slots_mean_at_submission"] = (
            fields["slots_total_sum"] / fields["occupancy_samples"])
        results[qd] = fields
    return results


def make_image(directory, client="bench"):
    """The client is installed as bench.elf, the name the QEMU runner starts."""
    client_elf = os.path.join(directory, "bench.elf")
    os.replace(compile_user_app(client, directory), client_elf)
    apps = [client_elf, compile_user_app("bench_probe", directory)]
    filesystem = os.path.join(directory, "fs.img")
    image = os.path.join(directory, "os.img")
    subprocess.run([
        "python3", "tools/mkfs_exo.py", "--shards", "2", filesystem,
        "ports/outbound/exo_config.h", "adapters/user/readme.txt", "build/hello.elf",
        "build/ns.elf", "build/fs_server.elf", "build/fs_router.elf", *apps,
    ], check=True)
    subprocess.run(["python3", "tools/mkboot_image.py", image, filesystem], check=True)
    return image


def guest_output(image, extra):
    result = subprocess.run([
        "python3", "tests/fs_router_qemu.py", "--image", image, "--normal-build",
        "--sharded", "--bench", "--cpus", "4", *extra,
    ], capture_output=True, text=True)
    if result.returncode:
        raise RuntimeError(f"QEMU test failed ({result.returncode}):\n"
                           f"{result.stdout}\n{result.stderr}")
    return result.stdout


def run_guest(image, extra):
    return parse_measurements(guest_output(image, extra))


def write_record(log, record):
    log.write(json.dumps(record, sort_keys=True) + "\n")
    log.flush()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--runs", type=int, default=3, help="repetitions per variant (default: 3)")
    parser.add_argument("--log", help="new JSONL output file (default: benchmark-results/...)")
    parser.add_argument("--kvm", action="store_true")
    args = parser.parse_args()
    extra = ["--kvm"] if args.kvm else []
    if args.runs < 1:
        parser.error("--runs must be at least 1")
    if args.log:
        log_path = args.log
    else:
        os.makedirs("benchmark-results", exist_ok=True)
        stamp = datetime.datetime.now(datetime.timezone.utc).strftime("%Y%m%dT%H%M%S%fZ")
        log_path = f"benchmark-results/ata-{stamp}.jsonl"

    commit = subprocess.check_output(["git", "rev-parse", "HEAD"], text=True).strip()
    dirty = bool(subprocess.check_output(["git", "status", "--porcelain"], text=True).strip())
    qemu_version = board.qemu_version()
    host_cpus = bench_host.confine_to_fast_cores()
    with open(log_path, "x", encoding="utf-8") as log:
        print(f"[bench] logging to {log_path}", flush=True)
        write_record(log, {
            "type": "metadata", "schema": 2, "commit": commit, "worktree_dirty": dirty,
            "host_cpus": host_cpus,
            "started_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
            "runs_per_variant": args.runs, "qemu_args": extra, "cpus": 4, "shards": 2,
            "variant_cflags": VARIANTS,
            "qemu_version": qemu_version, "workload_sha256": workload_fingerprint(),
        })
        measurements = []
        try:
            try:
                for label, flags in VARIANTS.items():
                    build(flags)
                    with tempfile.TemporaryDirectory(prefix="exo-bench-") as directory:
                        image = make_image(directory)
                        for run in range(1, args.runs + 1):
                            for qd, values in sorted(run_guest(image, extra).items()):
                                record = {"type": "measurement", "variant": label, "run": run,
                                          **values}
                                write_record(log, record)
                                measurements.append(record)
                                print(f"[bench] variant={label} run={run} qd={qd} "
                                      f"getpid_per_million_tsc={values['getpid_per_million_tsc']:.3f} "
                                      f"slots_peak={values['worker_slots_total_peak']} "
                                      f"slots_mean={values['worker_slots_mean_at_submission']:.2f} "
                                      f"lat_p50={values['lat_p50']} "
                                      f"host_cycles={values['host_cycles']}", flush=True)
            finally:
                build("")
            kept = full_speed_runs(measurements, "variant")
            for label in VARIANTS:
                for qd in (1, 28):
                    group = [m for m in kept[label] if m["qd"] == qd]
                    write_record(log, {
                        "type": "summary", "variant": label, "qd": qd, "runs": len(group),
                        "runs_left_out": args.runs - len(group),
                        "median_getpid_per_million_tsc": statistics.median(
                            m["getpid_per_million_tsc"] for m in group),
                        "median_lat_p50": statistics.median(m["lat_p50"] for m in group),
                        "median_cyc_per_op": statistics.median(m["cyc_per_op"] for m in group),
                        "median_worker_slots_mean_at_submission": statistics.median(
                            m["worker_slots_mean_at_submission"] for m in group),
                    })
            write_record(log, {"type": "complete"})
        except (Exception, KeyboardInterrupt) as exc:
            write_record(log, {"type": "error", "error": str(exc)})
            raise


if __name__ == "__main__":
    main()
