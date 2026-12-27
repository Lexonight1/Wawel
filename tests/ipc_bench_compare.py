#!/usr/bin/env python3
"""Compare two sets of tests/ipc_bench_qemu.py logs: per-boot medians, before and after.

Each side may be several logs (alternate the two builds and pass every log of a side),
since one boot differs from the next by a few percent. A difference counts only when the
two sides' ranges do not overlap.

A boot is left out, and reported, when its host CPU was slow (tests/bench_host.py). The
`empty` operation times two reads of the cycle counter and nothing else: no syscall, no
kernel code. If it took more than bench_host.SLOW_HOST times the fastest `empty` seen at
that CPU count, the virtual CPU was on a slower or busier host core and every operation
in that boot is slow with it."""
import argparse
import json
import statistics

import bench_host


def load(paths):
    """Return ([{"cpus": n, "p50": {op: cycles}}, ...] one per boot, {commit, ...},
    {unit, ...}). A log from before logs named their unit is in cycles."""
    boots, commits, units = {}, set(), set()
    for path in paths:
        with open(path, encoding="utf-8") as source:
            records = [json.loads(line) for line in source]
        if not records or records[-1].get("type") != "complete":
            raise ValueError(f"{path}: incomplete log")
        for record in records:
            if record["type"] == "metadata":
                commits.add(record["commit"][:7] + ("+dirty" if record["worktree_dirty"] else ""))
                units.add(record.get("unit", "cycles"))
            elif record["type"] == "measurement":
                boot = boots.setdefault((path, record["cpus"], record["run"]),
                                        {"cpus": record["cpus"], "p50": {}})
                boot["p50"][record["op"]] = record["p50"]
    return list(boots.values()), commits, units


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--base", nargs="+", required=True, help="logs of the older build")
    parser.add_argument("--new", nargs="+", required=True, help="logs of the newer build")
    args = parser.parse_args()
    base, base_commits, base_units = load(args.base)
    new, new_commits, new_units = load(args.new)
    if len(base_units | new_units) != 1:
        raise ValueError("the logs are not all in one unit: " + ", ".join(sorted(base_units | new_units)) +
                         " (a PC's cycles and the RISC-V machine's instructions do not compare)")
    counts = sorted({boot["cpus"] for boot in base})
    if counts != sorted({boot["cpus"] for boot in new}):
        raise ValueError("the two sides measured different CPU counts")

    print(f"base: {', '.join(sorted(base_commits))}   new: {', '.join(sorted(new_commits))}"
          f"   unit: {base_units.pop()}")
    print(f"{'cpus':>4}  {'operation':<14}{'base p50':>10}  {'range':<15}"
          f"{'new p50':>10}  {'range':<15}{'change':>8}")
    for cpus in counts:
        sides = {name: [boot["p50"] for boot in side if boot["cpus"] == cpus]
                 for name, side in (("base", base), ("new", new))}
        kept = bench_host.at_full_speed(sides, lambda boot: boot["empty"], f"{cpus:>4}  ")
        bench_host.require_boots(kept, f"{cpus} CPU(s), ")
        if kept["base"][0].keys() != kept["new"][0].keys():
            raise ValueError("the two sides measured different operations")
        for operation in kept["base"][0]:
            before, after = ([boot[operation] for boot in kept[name]] for name in ("base", "new"))
            old, now = statistics.median(before), statistics.median(after)
            apart = max(before) < min(after) or max(after) < min(before)
            print(f"{cpus:>4}  {operation:<14}{old:>10.0f}  {f'{min(before)}-{max(before)}':<15}"
                  f"{now:>10.0f}  {f'{min(after)}-{max(after)}':<15}"
                  f"{(now - old) * 100 / old:>+7.1f}%{'  ranges apart' if apart else ''}")


if __name__ == "__main__":
    main()
