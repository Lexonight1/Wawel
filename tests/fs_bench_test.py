"""Unit tests for the benchmark tools: the guest-output parsers, the log comparison and
the guard against a slow host CPU. No guest is started."""
import contextlib
import io
import json
import os
import tempfile
import unittest

import bench_host
from fs_bench_compare import compatibility_warnings, full_speed_runs, load_log, medians
from fs_bench_mixed_qemu import parse_mixed
from fs_bench_qemu import full_speed_runs as runner_full_speed_runs, parse_measurements

HOST_LINE = "[BENCH] host cycles=400\n"


def lines(qd, count):
    return (
        f"[BENCH] qd={qd} getpid_max=200 getpid_samples=1000 probe_tsc_cycles=2000000 "
        f"lat_min=10 lat_p50=20 lat_p99=30 cyc_per_op=100 measure_tsc_cycles=10000 "
        f"completions={count}\n"
        f"[BENCH] occupancy qd={qd} router_jobs_peak=1 router_queued_peak=0 "
        f"worker_slots_total_peak=1 occupancy_samples={count} slots_total_sum={count} "
        f"slots0=1 slots_sum0={count} ring_observed0=1 ring_sum0={count} "
        f"submissions0={count} slots1=0 slots_sum1=0 ring_observed1=0 ring_sum1=0 "
        f"submissions1=0\n"
    )


class BenchOutputTest(unittest.TestCase):
    def setUp(self):
        self.output = lines(1, 200) + lines(28, 600) + HOST_LINE

    def test_normalizes_and_preserves_occupancy(self):
        result = parse_measurements(self.output)
        self.assertEqual(result[1]["getpid_per_million_tsc"], 500)
        self.assertEqual(result[28]["worker_slots_mean_at_submission"], 1)
        self.assertEqual(result[28]["submissions0"], 600)
        self.assertEqual((result[1]["host_cycles"], result[28]["host_cycles"]), (400, 400))

    def test_requires_one_valid_host_speed_line(self):
        for bad in (self.output.replace(HOST_LINE, ""), self.output + HOST_LINE,
                    self.output.replace("cycles=400", "cycles=0"),
                    self.output.replace("cycles=400", "cycles=fast"),
                    self.output.replace("host cycles=", "host speed=")):
            with self.assertRaisesRegex(ValueError, "host-speed line"):
                parse_measurements(bad)

    def test_rejects_missing_or_duplicate_measurements(self):
        with self.assertRaises(ValueError):
            parse_measurements(lines(1, 200) + HOST_LINE)
        with self.assertRaises(ValueError):
            parse_measurements(self.output + lines(1, 200))

    def test_rejects_invalid_counts_and_occupancy(self):
        with self.assertRaises(ValueError):
            parse_measurements(self.output.replace("submissions0=600", "submissions0=599"))
        with self.assertRaises(ValueError):
            parse_measurements(self.output.replace("ring_observed0=1", "ring_observed0=2", 1))
        with self.assertRaises(ValueError):
            parse_measurements(self.output.replace("probe_tsc_cycles=2000000", "probe_tsc_cycles=0", 1))


class MixedOutputTest(unittest.TestCase):
    LINE = ("[BENCH] mixed qd={qd} reads={reads} read_max=90 writes={writes} "
            "write_min=10 write_p50=20 write_p99=30 write_max=40\n")
    COMPLETIONS = {1: 200, 28: 600}

    def setUp(self):
        self.output = (self.LINE.format(qd=1, reads=175, writes=25) +
                       self.LINE.format(qd=28, reads=525, writes=75))

    def test_reads_write_latencies(self):
        result = parse_mixed("noise\n" + self.output, self.COMPLETIONS)
        self.assertEqual(result[28]["writes"], 75)
        self.assertEqual(result[1]["write_p99"], 30)

    def test_rejects_missing_duplicate_and_inconsistent_lines(self):
        for bad in (self.LINE.format(qd=1, reads=175, writes=25),
                    self.output + self.LINE.format(qd=1, reads=175, writes=25),
                    self.output.replace("writes=75", "writes=74"),
                    self.output.replace("write_max=40", "write_max=29", 1),
                    self.output.replace(" read_max=90", "", 1)):
            with self.assertRaises(ValueError):
                parse_mixed(bad, self.COMPLETIONS)


def log_records(host_cycles=None):
    """A complete log. With `host_cycles`, a list of one reading per run, it is a schema-2
    log of that many runs; without, a schema-1 log of two runs."""
    runs = range(1, len(host_cycles or (0, 0)) + 1)
    metadata = {
        "type": "metadata", "schema": 2 if host_cycles else 1, "commit": "abc",
        **({"host_cpus": [0, 1]} if host_cycles else {}),
        "started_utc": "2026-01-01T00:00:00Z",
        "worktree_dirty": False, "runs_per_variant": len(runs), "qemu_args": ["--kvm"], "cpus": 4,
        "shards": 2, "variant_cflags": {"before": "old", "after": "new"},
        "qemu_version": "QEMU 1", "workload_sha256": "workload",
    }
    records = [metadata]
    for variant in ("before", "after"):
        for qd in (1, 28):
            for run in runs:
                count = 200 if qd == 1 else 600
                records.append({
                    **({"host_cycles": host_cycles[run - 1]} if host_cycles else {}),
                    "type": "measurement", "variant": variant, "qd": qd, "run": run,
                    "getpid_per_million_tsc": 500, "getpid_samples": 1000,
                    "probe_tsc_cycles": 2_000_000, "getpid_max": run * 100,
                    "lat_p50": run * 10, "lat_p99": run * 20, "cyc_per_op": run * 1000,
                    "worker_slots_mean_at_submission": 1, "worker_slots_total_peak": 1,
                    "occupancy_samples": count, "slots_total_sum": count,
                    "completions": count, "submissions0": count, "submissions1": 0,
                })
    return records + [{"type": "complete"}]


class BenchComparisonTest(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.path = os.path.join(self.directory.name, "bench.jsonl")
        self.records = log_records()

    def write(self):
        with open(self.path, "w", encoding="utf-8") as output:
            for record in self.records:
                output.write(json.dumps(record) + "\n")

    def test_reads_runs_and_computes_medians(self):
        self.write()
        metadata, measurements = load_log(self.path)
        self.assertEqual(medians(measurements, "after", 28)["lat_p50"], 15)
        self.assertEqual(len(measurements), 8)
        warnings = compatibility_warnings(metadata, metadata, "after")
        self.assertEqual(len(warnings), 2)
        self.assertTrue(any("host CPU speed was not recorded" in warning for warning in warnings))

    def test_rejects_incomplete_duplicate_and_inconsistent_logs(self):
        self.records.pop()
        self.write()
        with self.assertRaisesRegex(ValueError, "did not complete"):
            load_log(self.path)
        self.records = log_records()
        self.records.insert(-1, self.records[1])
        self.write()
        with self.assertRaisesRegex(ValueError, "duplicate"):
            load_log(self.path)
        self.records = log_records()
        self.records[1]["probe_tsc_cycles"] = 1
        self.write()
        with self.assertRaisesRegex(ValueError, "inconsistent"):
            load_log(self.path)

    def test_rejects_mismatches_and_warns_about_older_logs(self):
        old = log_records()[0]
        new = dict(old, qemu_args=[])
        with self.assertRaisesRegex(ValueError, "incompatible qemu_args"):
            compatibility_warnings(old, new, "after")
        new = dict(old, workload_sha256="changed")
        with self.assertRaisesRegex(ValueError, "incompatible workload_sha256"):
            compatibility_warnings(old, new, "after")
        del new["workload_sha256"]
        new["worktree_dirty"] = True
        warnings = compatibility_warnings(old, new, "after")
        self.assertTrue(any("workload_sha256" in warning for warning in warnings))
        self.assertTrue(any("dirty worktree" in warning for warning in warnings))


class SlowHostTest(unittest.TestCase):
    """A boot whose host-speed reading is more than 5% above the fastest is left out."""

    def load(self, host_cycles):
        with tempfile.TemporaryDirectory() as directory:
            path = os.path.join(directory, "bench.jsonl")
            with open(path, "w", encoding="utf-8") as output:
                for record in self.records if host_cycles is None else log_records(host_cycles):
                    output.write(json.dumps(record) + "\n")
            return load_log(path)

    def test_leaves_out_and_reports_slow_boots(self):
        report = io.StringIO()
        with contextlib.redirect_stdout(report):
            kept = bench_host.at_full_speed({"a": [400, 420, 421, 410], "b": [500, 401]},
                                            lambda boot: boot, "x ")
        self.assertEqual(kept, {"a": [400, 420, 410], "b": [401]})
        self.assertEqual(report.getvalue().splitlines(), [
            "x a: left out 1 of 4 boots, host CPU slow (reading above 420 cycles)",
            "x b: left out 1 of 2 boots, host CPU slow (reading above 420 cycles)"])
        with self.assertRaisesRegex(ValueError, "b: only 1 boot"):
            bench_host.require_boots(kept)

    def test_comparison_takes_medians_over_full_speed_runs(self):
        _, old = self.load([400, 400, 400, 400])
        metadata, new = self.load([400, 480, 404, 410])
        self.assertFalse(any("host CPU" in warning for warning in
                             compatibility_warnings(metadata, metadata, "after")))
        moved = compatibility_warnings(metadata, dict(metadata, host_cpus=[16]), "after")
        self.assertTrue(any("different host CPUs" in warning for warning in moved))
        with contextlib.redirect_stdout(io.StringIO()) as report:
            runs = full_speed_runs(old, new, "after")
        self.assertEqual(runs, {"baseline": {1, 2, 3, 4}, "candidate": {1, 3, 4}})
        self.assertIn("candidate: left out 1 of 4 boots", report.getvalue())
        self.assertEqual(medians(new, "after", 28)["lat_p50"], 25)
        self.assertEqual(medians(new, "after", 28, runs["candidate"])["lat_p50"], 30)

    def test_comparison_needs_three_full_speed_runs_a_side(self):
        _, old = self.load([400, 400, 400])
        _, new = self.load([400, 480, 404])
        with contextlib.redirect_stdout(io.StringIO()), \
                self.assertRaisesRegex(ValueError, "candidate: only 2 boot"):
            full_speed_runs(old, new, "after")

    def test_schema_2_log_needs_one_reading_per_run(self):
        self.records = log_records([400, 400, 400])
        del self.records[1]["host_cycles"]
        with self.assertRaisesRegex(ValueError, "missing host_cycles"):
            self.load(None)
        self.records = log_records([400, 400, 400])
        self.records[1]["host_cycles"] = 399
        with self.assertRaisesRegex(ValueError, "two host_cycles readings"):
            self.load(None)
        self.records = log_records([400, 400, 400])
        del self.records[0]["host_cpus"]
        with self.assertRaisesRegex(ValueError, "without host_cpus"):
            self.load(None)

    def test_runner_summary_uses_full_speed_runs(self):
        records = [record for record in log_records([400, 480, 404]) if "variant" in record]
        with contextlib.redirect_stdout(io.StringIO()) as report:
            kept = runner_full_speed_runs(records, "variant")
        self.assertEqual({name: sorted({record["run"] for record in group})
                          for name, group in kept.items()},
                         {"before": [1, 3], "after": [1, 3]})
        self.assertEqual(len(kept["after"]), 4)
        self.assertIn("[bench] after: left out 1 of 3 boots", report.getvalue())
        for record in records:
            if record["variant"] == "after":
                record["host_cycles"] = 480
        with contextlib.redirect_stdout(io.StringIO()), \
                self.assertRaisesRegex(ValueError, "after: no run"):
            runner_full_speed_runs(records, "variant")


if __name__ == "__main__":
    unittest.main()
