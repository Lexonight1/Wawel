#!/usr/bin/env python3
"""Measure the working tree's mixed read/write disk benchmark against another revision's.

    python3 tests/fs_bench_mixed_against.py main
    python3 tests/fs_bench_mixed_against.py HEAD~4 --rounds 3 --runs 4

The input is a git revision. The output is a table: for each workload and queue depth,
the median over all runs of each run's latency figures, the range of the runs, the change,
and whether the two builds' ranges are apart. The logs it was made from are kept under
benchmark-results/.

A difference counts only when the ranges do not overlap, over at least three rounds. That
rule is the reason for this tool. On one kernel the median write latency at queue depth
28 runs from 3.4 to 6.6 million cycles between runs, and the runs of one round lie close
together while the level moves from round to round. On 2026-12-27 two sets of four runs,
one of each build and one after the other, read 3.58 and 4.81 million, a third set with
a suspected cause removed read 3.70, and it was called a regression with a confirmed
cause. Twelve runs of each, in turn, read 4.73, 4.15 and 4.79: nothing. This tool's own
first run, of one round, had the two builds' ranges apart by 18% in the other direction;
it now refuses fewer than three rounds.

The revision is checked out in a directory of its own. Each build is measured by its own
copy of tests/fs_bench_mixed_qemu.py, which builds with -DEXO_BENCH and restores the
normal build; the two are run in turn, a round of each after the other, because the
host's speed drifts. A run whose host CPU was slow is reported and left out
(tests/bench_host.py), and a build left with fewer than three runs stops the comparison.
It needs KVM. About 30 seconds for each build in each round.
"""
import argparse
import datetime
import json
import os
import statistics
import subprocess
import sys
import tempfile

import bench_host

FIELDS = ("lat_p50", "lat_p99", "cyc_per_op", "write_p50", "write_p99")
SIDES = ("older", "newer")


def runs_of(logs):
    """Every run in a build's logs: the measurements of one boot, both queue depths."""
    runs = []
    for path in logs:
        boots = {}
        with open(path, encoding="utf-8") as log:
            for line in log:
                record = json.loads(line)
                if record["type"] == "error":
                    sys.exit(f"{path}: the benchmark failed: {record['error']}")
                if record["type"] == "measurement":
                    boots.setdefault((record["workload"], record["run"]), []).append(record)
        runs.extend(boots.values())
    return runs


def compare(logs):
    """Print the table for {"older": [logs], "newer": [logs]}; True if any ranges are apart."""
    workloads = sorted({run[0]["workload"] for side in SIDES for run in runs_of(logs[side])})
    apart = False
    for workload in workloads:
        sides = {side: [run for run in runs_of(logs[side]) if run[0]["workload"] == workload]
                 for side in SIDES}
        kept = bench_host.at_full_speed(sides, lambda run: run[0]["host_cycles"], f"{workload}: ")
        bench_host.require_boots(kept, f"{workload}: ")
        for qd in (1, 28):
            print(f"{workload}, queue depth {qd}   (million cycles: median of the runs [lowest-highest])")
            for field in FIELDS:
                values = {side: [record[field] / 1e6 for run in kept[side] for record in run
                                 if record["qd"] == qd and field in record] for side in SIDES}
                if not values["older"] or not values["newer"]:
                    continue
                medians = {side: statistics.median(values[side]) for side in SIDES}
                ranges_apart = (min(values["newer"]) > max(values["older"]) or
                                max(values["newer"]) < min(values["older"]))
                apart = apart or ranges_apart
                print("  {:<11} {:>7.2f} [{:.2f}-{:.2f}]  ->  {:>7.2f} [{:.2f}-{:.2f}]  {:+6.1f}%{}".format(
                    field, medians["older"], min(values["older"]), max(values["older"]),
                    medians["newer"], min(values["newer"]), max(values["newer"]),
                    (medians["newer"] / medians["older"] - 1) * 100,
                    "   ranges apart" if ranges_apart else ""))
            print(f"  runs: {len(kept['older'])} older, {len(kept['newer'])} newer")
    return apart


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("revision", help="the older build: a branch, a tag or a commit")
    parser.add_argument("--rounds", type=int, default=3, help="times each build is measured, in turn (default: 3)")
    parser.add_argument("--runs", type=int, default=4, help="boots of each workload in a round (default: 4)")
    args = parser.parse_args()
    if args.rounds < 3:
        parser.error("fewer than three rounds is not a comparison: the level moves from round to round")
    os.chdir(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))

    commit = subprocess.run(["git", "rev-parse", "--short", f"{args.revision}^{{commit}}"], check=True,
                            capture_output=True, text=True).stdout.strip()
    stamp = datetime.datetime.now(datetime.timezone.utc).strftime("%Y%m%dT%H%M%SZ")
    directory = os.path.abspath(f"benchmark-results/mixed-against-{commit}-{stamp}")
    os.makedirs(directory)

    older = tempfile.mkdtemp(prefix="exo-against-")
    subprocess.run(["git", "worktree", "add", "--detach", older, commit], check=True, stdout=subprocess.DEVNULL,
                   stderr=subprocess.DEVNULL)
    logs = {side: [] for side in SIDES}
    try:
        for round_number in range(1, args.rounds + 1):
            for side, where in zip(SIDES, (older, ".")):
                log = os.path.join(directory, f"{side}-{round_number}.jsonl")
                print(f"round {round_number} of {args.rounds}: {side} ({commit if side == 'older' else 'this tree'})",
                      flush=True)
                subprocess.run(["python3", "tests/fs_bench_mixed_qemu.py", "--kvm", "--runs", str(args.runs),
                                "--log", log], cwd=where, check=True, stdout=subprocess.DEVNULL)
                logs[side].append(log)
    finally:
        subprocess.run(["git", "worktree", "remove", "--force", older], check=False)
    print(f"older: {commit}   newer: this tree")
    apart = compare(logs)
    print("Some ranges are apart: a difference, if it is there again when this is run again." if apart
          else "Every range overlaps: no difference shown.")
    print(f"logs: {os.path.relpath(directory)}")


if __name__ == "__main__":
    main()
