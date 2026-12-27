#!/usr/bin/env python3
"""Compare two complete dated ATA benchmark JSONL logs.

A run is left out, and reported, when its host CPU was slow (tests/bench_host.py): each
run of a schema-2 log carries `host_cycles`, a reading the guest takes with no kernel code
in it. Schema-1 logs have none and are compared as they are, with a warning."""
import argparse
import json
import math
import statistics
import sys

import bench_host

SCHEMAS = (1, 2)

METRICS = (
    ("getpid_per_million_tsc", "higher"),
    ("getpid_max", "lower"),
    ("lat_p50", "lower"),
    ("lat_p99", "lower"),
    ("cyc_per_op", "lower"),
    ("worker_slots_mean_at_submission", "info"),
    ("worker_slots_total_peak", "info"),
)


def load_log(path):
    with open(path, encoding="utf-8") as source:
        records = []
        for line_number, line in enumerate(source, 1):
            try:
                record = json.loads(line)
            except json.JSONDecodeError as exc:
                raise ValueError(f"{path}:{line_number}: invalid JSON") from exc
            if not isinstance(record, dict):
                raise ValueError(f"{path}:{line_number}: expected an object")
            records.append(record)

    if not records or records[0].get("type") != "metadata":
        raise ValueError(f"{path}: missing metadata")
    if records[-1].get("type") != "complete":
        raise ValueError(f"{path}: benchmark did not complete successfully")
    if any(row.get("type") not in ("measurement", "summary") for row in records[1:-1]):
        raise ValueError(f"{path}: unexpected or failed record")
    metadata = records[0]
    required = ("commit", "started_utc", "worktree_dirty", "runs_per_variant",
                "qemu_args", "cpus", "shards", "variant_cflags")
    if metadata.get("schema") not in SCHEMAS or any(key not in metadata for key in required):
        raise ValueError(f"{path}: unsupported or incomplete metadata")
    host_recorded = metadata["schema"] >= 2
    if host_recorded and not isinstance(metadata.get("host_cpus"), list):
        raise ValueError(f"{path}: schema 2 metadata without host_cpus")
    runs = metadata["runs_per_variant"]
    if type(runs) is not int or runs < 1:
        raise ValueError(f"{path}: invalid repetition count")
    if (type(metadata["worktree_dirty"]) is not bool or
            not isinstance(metadata["variant_cflags"], dict) or
            not isinstance(metadata["qemu_args"], list)):
        raise ValueError(f"{path}: invalid metadata")

    measurements = {}
    for record in records[1:-1]:
        if record["type"] != "measurement":
            continue
        variant, qd, run = record.get("variant"), record.get("qd"), record.get("run")
        if variant not in ("before", "after") or type(qd) is not int or qd not in (1, 28):
            raise ValueError(f"{path}: invalid measurement variant or queue depth")
        if type(run) is not int or not 1 <= run <= runs:
            raise ValueError(f"{path}: invalid measurement run")
        key = (variant, qd, run)
        if key in measurements:
            raise ValueError(f"{path}: duplicate measurement {key}")
        if host_recorded and (type(record.get("host_cycles")) is not int or
                              record["host_cycles"] <= 0):
            raise ValueError(f"{path}: invalid or missing host_cycles in {key}")
        for name, _ in METRICS:
            value = record.get(name)
            if (isinstance(value, bool) or not isinstance(value, (int, float)) or
                    not math.isfinite(value) or value < 0):
                raise ValueError(f"{path}: invalid or missing {name} in {key}")
        for name in ("getpid_samples", "probe_tsc_cycles", "occupancy_samples",
                     "slots_total_sum", "completions", "submissions0", "submissions1"):
            if type(record.get(name)) is not int or record[name] < 0:
                raise ValueError(f"{path}: invalid or missing {name} in {key}")
        if (record["completions"] != (200 if qd == 1 else 600) or
                record["submissions0"] + record["submissions1"] != record["completions"] or
                record["occupancy_samples"] != record["completions"] or
                record["probe_tsc_cycles"] == 0 or record["getpid_samples"] == 0 or
                not 0 < record["worker_slots_mean_at_submission"] <=
                record["worker_slots_total_peak"] <= qd or
                not 0 < record["lat_p50"] <= record["lat_p99"] or
                record["getpid_max"] == 0 or record["cyc_per_op"] == 0 or
                not math.isclose(record["getpid_per_million_tsc"],
                                 record["getpid_samples"] * 1_000_000 /
                                 record["probe_tsc_cycles"], rel_tol=1e-9) or
                not math.isclose(record["worker_slots_mean_at_submission"],
                                 record["slots_total_sum"] /
                                 record["occupancy_samples"], rel_tol=1e-9)):
            raise ValueError(f"{path}: inconsistent measurement {key}")
        measurements[key] = record
    expected = {(variant, qd, run) for variant in ("before", "after")
                for qd in (1, 28) for run in range(1, runs + 1)}
    if set(measurements) != expected:
        raise ValueError(f"{path}: incomplete set of measurements")
    if host_recorded and any(measurements[variant, 1, run]["host_cycles"] !=
                             measurements[variant, 28, run]["host_cycles"]
                             for variant, _, run in expected):
        raise ValueError(f"{path}: one run with two host_cycles readings")
    return metadata, measurements


def compatibility_warnings(baseline, candidate, variant):
    for key in ("schema", "cpus", "shards", "qemu_args"):
        if baseline[key] != candidate[key]:
            raise ValueError(f"incompatible {key}: {baseline[key]!r} vs {candidate[key]!r}")
    try:
        old_flags = baseline["variant_cflags"][variant]
        new_flags = candidate["variant_cflags"][variant]
    except KeyError as exc:
        raise ValueError(f"missing flags for variant {variant}") from exc
    if old_flags != new_flags:
        raise ValueError(f"incompatible {variant} build flags: {old_flags!r} vs {new_flags!r}")

    warnings = []
    for key in ("qemu_version", "workload_sha256"):
        if key not in baseline or key not in candidate:
            warnings.append(f"{key} was not recorded in both logs")
        elif baseline[key] != candidate[key]:
            raise ValueError(f"incompatible {key}: {baseline[key]!r} vs {candidate[key]!r}")
    if baseline["worktree_dirty"] or candidate["worktree_dirty"]:
        warnings.append("at least one run used a dirty worktree; commits do not fully identify it")
    if baseline["runs_per_variant"] != candidate["runs_per_variant"]:
        warnings.append("repetition counts differ")
    if baseline["schema"] < 2:
        warnings.append("host CPU speed was not recorded; a run on a slow host CPU is not left out")
    elif baseline["host_cpus"] != candidate["host_cpus"]:
        warnings.append("the two logs were made on different host CPUs")
    warnings.append("host hardware, host load, and router instrumentation are not fingerprinted")
    return warnings


def full_speed_runs(old, new, variant):
    """The run numbers of each log, for `variant`, whose host CPU was at full speed; fewer
    than bench_host.MIN_BOOTS on a side is an error."""
    sides = {name: [(run, row["host_cycles"]) for (v, qd, run), row in sorted(log.items())
                    if v == variant and qd == 1]
             for name, log in (("baseline", old), ("candidate", new))}
    kept = bench_host.at_full_speed(sides, lambda boot: boot[1])
    bench_host.require_boots(kept)
    return {name: {run for run, _ in boots} for name, boots in kept.items()}


def medians(measurements, variant, qd, runs=None):
    """Median of each metric over the variant's runs at one queue depth; `runs` limits it to
    those run numbers."""
    rows = [row for (v, depth, run), row in measurements.items()
            if v == variant and depth == qd and (runs is None or run in runs)]
    return {name: statistics.median(row[name] for row in rows) for name, _ in METRICS}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baseline", help="older benchmark JSONL file")
    parser.add_argument("candidate", help="newer benchmark JSONL file")
    parser.add_argument("--variant", choices=("before", "after"), default="after")
    args = parser.parse_args()
    try:
        baseline, old = load_log(args.baseline)
        candidate, new = load_log(args.candidate)
        warnings = compatibility_warnings(baseline, candidate, args.variant)
        runs = (full_speed_runs(old, new, args.variant) if baseline["schema"] >= 2
                else {"baseline": None, "candidate": None})
    except (OSError, ValueError) as exc:
        parser.exit(1, f"error: {exc}\n")

    for name, metadata in (("baseline", baseline), ("candidate", candidate)):
        print(f"{name}: {metadata['started_utc']} commit={metadata['commit']} "
              f"runs={metadata['runs_per_variant']}")
    print(f"variant: {args.variant}")
    for warning in warnings:
        print(f"warning: {warning}", file=sys.stderr)
    for qd in (1, 28):
        old_values = medians(old, args.variant, qd, runs["baseline"])
        new_values = medians(new, args.variant, qd, runs["candidate"])
        print(f"qd={qd}")
        for metric, direction in METRICS:
            before, after = old_values[metric], new_values[metric]
            change = f"{(after - before) / before * 100:+.2f}%" if before else "n/a"
            print(f"  {metric} ({direction}): {before:.2f} -> {after:.2f} ({change})")


if __name__ == "__main__":
    main()
