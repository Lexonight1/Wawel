#!/usr/bin/env python3
"""Log read latency with and without concurrent writes (read-only vs mixed client)."""
import argparse
import datetime
import os
import statistics
import subprocess
import tempfile

import bench_host
import fs_bench_qemu as bench
import qemu_board as board

CLIENTS = {"read": "bench", "mixed": "bench_mixed"}
MIXED_FIELDS = {"qd", "reads", "read_max", "writes", "write_min", "write_p50", "write_p99",
                "write_max"}
SUMMARY_FIELDS = ("lat_p50", "lat_p99", "cyc_per_op", "read_max", "write_p50", "write_p99",
                  "write_max")


def parse_mixed(output, completions):
    """Return {qd: fields} from the "[BENCH] mixed" lines; completions maps qd to its total."""
    results = {}
    for line in output.splitlines():
        if not line.startswith("[BENCH] mixed qd="):
            continue
        try:
            fields = {key: int(value) for key, value in
                      (item.split("=", 1) for item in line.split()[2:])}
        except ValueError as exc:
            raise ValueError(f"invalid mixed benchmark line: {line}") from exc
        qd = fields.get("qd")
        if set(fields) != MIXED_FIELDS or qd not in completions or qd in results:
            raise ValueError(f"unexpected mixed benchmark line: {line}")
        if (fields["reads"] <= 0 or fields["writes"] <= 0 or
                fields["reads"] + fields["writes"] != completions[qd] or
                not 0 < fields["write_min"] <= fields["write_p50"] <= fields["write_p99"]
                <= fields["write_max"] or fields["read_max"] <= 0):
            raise ValueError(f"inconsistent mixed benchmark line: {line}")
        results[qd] = fields
    if set(results) != set(completions):
        raise ValueError(f"missing mixed benchmark output:\n{output}")
    return results


def run_guest(image, extra, mixed):
    output = bench.guest_output(image, extra)
    measurements = bench.parse_measurements(output)
    if mixed:
        writes = parse_mixed(output, {qd: m["completions"] for qd, m in measurements.items()})
        for qd, fields in writes.items():
            if fields["read_max"] < measurements[qd]["lat_p99"]:
                raise ValueError(f"read_max below lat_p99 at qd={qd}")
            measurements[qd].update(fields)
    elif "[BENCH] mixed" in output:
        raise ValueError("read-only client reported writes")
    return measurements


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--runs", type=int, default=3, help="repetitions per workload")
    parser.add_argument("--log", help="new JSONL output file (default: benchmark-results/...)")
    parser.add_argument("--kvm", action="store_true")
    parser.add_argument("--ide", action="store_true", help="IDE PIO instead of AHCI with NCQ")
    parser.add_argument("--cflags", default="",
                        help="extra kernel build flags, e.g. -DEXO_IDLE_POLL_US=200")
    args = parser.parse_args()
    if args.runs < 1:
        parser.error("--runs must be at least 1")
    extra = ([] if args.ide else ["--ahci", "--ahci-irq"]) + (["--kvm"] if args.kvm else [])
    os.makedirs("benchmark-results", exist_ok=True)
    stamp = datetime.datetime.now(datetime.timezone.utc).strftime("%Y%m%dT%H%M%S%fZ")
    log_path = args.log or f"benchmark-results/mixed-{stamp}.jsonl"
    cflags = f"-DEXO_BENCH {args.cflags}".strip()

    commit = subprocess.check_output(["git", "rev-parse", "HEAD"], text=True).strip()
    dirty = bool(subprocess.check_output(["git", "status", "--porcelain"], text=True).strip())
    qemu_version = board.qemu_version()
    host_cpus = bench_host.confine_to_fast_cores()
    with open(log_path, "x", encoding="utf-8") as log, \
            tempfile.TemporaryDirectory(prefix="exo-bench-mixed-") as root:
        print(f"[bench] logging to {log_path}", flush=True)
        bench.write_record(log, {
            "type": "metadata", "schema": "mixed-2", "commit": commit, "worktree_dirty": dirty,
            "host_cpus": host_cpus,
            "started_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
            "runs_per_workload": args.runs, "qemu_args": extra, "cpus": 4, "shards": 2,
            "cflags": cflags, "qemu_version": qemu_version,
            "workload_sha256": bench.workload_fingerprint(),
        })
        measurements = []
        try:
            try:
                bench.build(cflags)
                images = {}
                for workload, client in CLIENTS.items():
                    directory = os.path.join(root, workload)
                    os.mkdir(directory)
                    images[workload] = bench.make_image(directory, client)
            finally:
                bench.build("")
            for run in range(1, args.runs + 1):  # interleaved, so host drift hits both alike
                for workload, image in images.items():
                    for qd, values in sorted(run_guest(image, extra, workload == "mixed").items()):
                        record = {"type": "measurement", "workload": workload, "run": run,
                                  **values}
                        bench.write_record(log, record)
                        measurements.append(record)
                        print(f"[bench] workload={workload} run={run} qd={qd} " + " ".join(
                            f"{key}={values[key]}" for key in (*SUMMARY_FIELDS, "host_cycles")
                            if key in values), flush=True)
            kept = bench.full_speed_runs(measurements, "workload")
            for workload in CLIENTS:
                for qd in (1, 28):
                    group = [m for m in kept[workload] if m["qd"] == qd]
                    summary = {"type": "summary", "workload": workload, "qd": qd,
                               "runs": len(group), "runs_left_out": args.runs - len(group),
                               **{f"median_{key}": statistics.median(m[key] for m in group)
                                  for key in SUMMARY_FIELDS if key in group[0]}}
                    bench.write_record(log, summary)
                    print("[bench] " + " ".join(f"{k}={v}" for k, v in summary.items()
                                                if k != "type"), flush=True)
            bench.write_record(log, {"type": "complete"})
        except (Exception, KeyboardInterrupt) as exc:
            bench.write_record(log, {"type": "error", "error": str(exc)})
            raise


if __name__ == "__main__":
    main()
