"""Unit tests for benchmark CSV aggregation, CCDF math, and PNG rendering."""

from __future__ import annotations

from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
import plot_results  # noqa: E402

PNG_MAGIC = b"\x89PNG\r\n\x1a\n"

SUMMARY_HEADER = (
    "timestamp_utc,mode,tracer,variant,repeat_idx,syscalls_executed,workload_wall_ms,"
    "workload_user_s,workload_sys_s,tracer_user_s,tracer_sys_s,tracer_peak_rss_kb,"
    "startup_ms,data_bytes,dropped_events,samples_n,min_ns,p50_ns,p95_ns,p99_ns,"
    "p999_ns,max_ns,deadline_misses,rt_active"
)


class PlotResultsTest(unittest.TestCase):
    def test_compute_ccdf_deduplicates_and_is_monotonic(self) -> None:
        xs, ys = plot_results.compute_ccdf([4000, 1000, 2000, 2000])
        self.assertEqual(xs, [1.0, 2.0, 4.0])
        self.assertEqual(ys, [1.0, 0.75, 0.25])

    def test_compute_ccdf_rejects_empty_input(self) -> None:
        with self.assertRaises(ValueError):
            plot_results.compute_ccdf([])

    def test_format_bytes_units(self) -> None:
        self.assertEqual(plot_results.format_bytes(512.0), "512 B")
        self.assertEqual(plot_results.format_bytes(1536.0), "1.5 KB")
        self.assertEqual(plot_results.format_bytes(14.0 * 1024.0 * 1024.0), "14.0 MB")

    def test_end_to_end_synthetic_csv_produces_valid_pngs(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            summary_csv = tmp_dir / "summary.csv"
            samples_csv = tmp_dir / "jitter_samples.csv"
            out_dir = tmp_dir / "assets"

            summary_csv.write_text(
                "\n".join([
                    SUMMARY_HEADER,
                    "2026-01-01T00:00:00Z,syscall,baseline,default,1,200000,45.0,0.01,0.03,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0",
                    "2026-01-01T00:00:01Z,syscall,bpftrace,in_kernel,1,200000,52.0,0.01,0.04,0.02,0.03,95000,820,1200,0,0,0,0,0,0,0,0,0,0",
                    "2026-01-01T00:00:02Z,syscall,bpftrace,streaming,1,200000,190.0,0.01,0.09,0.08,0.12,96000,810,18000000,0,0,0,0,0,0,0,0,0,0",
                    "2026-01-01T00:00:03Z,syscall,ftrace,syscall_pid,1,200000,85.0,0.01,0.05,0.04,0.09,8200,14,14000000,0,0,0,0,0,0,0,0,0,0",
                    "2026-01-01T00:00:04Z,syscall,strace,default,1,200000,5400.0,0.02,0.40,1.20,3.10,3200,4,28000000,0,0,0,0,0,0,0,0,0,0",
                ]) + "\n",
                encoding="utf-8",
            )
            samples_csv.write_text(
                "\n".join([
                    "mode,tracer,variant,repeat_idx,sample_idx,jitter_ns",
                    "mixed,baseline,default,1,0,0",
                    "mixed,baseline,default,1,1,2400",
                    "mixed,bpftrace,sched_wakeup,1,0,1500",
                    "mixed,bpftrace,sched_wakeup,1,1,3200",
                    "mixed,bpftrace,in_kernel,1,0,1700",
                    "mixed,bpftrace,in_kernel,1,1,4100",
                    "mixed,ftrace,sched_pid,1,0,2200",
                    "mixed,ftrace,sched_pid,1,1,9500",
                    "mixed,strace,default,1,0,3000",
                    "mixed,strace,default,1,1,12000",
                ]) + "\n",
                encoding="utf-8",
            )

            rc = plot_results.main([
                "--summary", str(summary_csv),
                "--samples", str(samples_csv),
                "--out-dir", str(out_dir),
            ])
            self.assertEqual(rc, 0)

            for name in ("overview_latency.png", "resource_tradeoff.png"):
                artifact = out_dir / name
                self.assertTrue(artifact.is_file(), f"missing {artifact}")
                self.assertTrue(artifact.read_bytes().startswith(PNG_MAGIC))
            self.assertEqual(list(out_dir.glob("*.tmp*")), [])

    def test_missing_summary_returns_error_code(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            rc = plot_results.main(["--summary", str(Path(tmp) / "nope.csv")])
            self.assertEqual(rc, 1)


if __name__ == "__main__":
    unittest.main()
