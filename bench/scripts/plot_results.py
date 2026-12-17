"""Generate comparison plots from Linux kernel tracing benchmark CSVs."""

from __future__ import annotations

import argparse
from collections import defaultdict
import csv
import os
from pathlib import Path
import statistics
import sys

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402

CARD_BG = "#F8FAFC"
PANEL_BG = "#FFFFFF"
BORDER = "#CBD5E1"
GRID = "#E2E8F0"
TEXT_MAIN = "#0F172A"
TEXT_MUTED = "#475569"

SCENARIO_STYLES: dict[tuple[str, str], tuple[str, str]] = {
    ("baseline", "default"): ("#64748B", "-"),
    ("bpftrace", "in_kernel"): ("#10B981", "-"),
    ("bpftrace", "sched_wakeup"): ("#047857", "--"),
    ("bpftrace", "irq"): ("#059669", "-"),
    ("bpftrace", "streaming"): ("#34D399", ":"),
    ("ftrace", "syscall_pid"): ("#3B82F6", "-"),
    ("ftrace", "sched_pid"): ("#1D4ED8", "--"),
    ("ftrace", "irq"): ("#2563EB", "-"),
    ("strace", "default"): ("#F59E0B", "-"),
}


def scenario_style(tracer: str, variant: str) -> tuple[str, str]:
    """Return consistent (hex_color, linestyle) for a tracer/variant pair."""
    return SCENARIO_STYLES.get((tracer, variant), ("#475569", "-."))


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    """Parse CLI arguments for benchmark plot generation."""
    parser = argparse.ArgumentParser(description="Plot bpftrace vs ftrace vs strace results.")
    parser.add_argument("--summary", type=Path, default=Path("bench/results/summary.csv"))
    parser.add_argument("--samples", type=Path, default=Path("bench/results/jitter_samples.csv"))
    parser.add_argument("--out-dir", type=Path, default=Path("docs/assets"))
    parser.add_argument("--deadline-us", type=float, default=100.0)
    parser.add_argument("--verbose", action="store_true")
    return parser.parse_args(argv)


def compute_ccdf(values_ns: list[int]) -> tuple[list[float], list[float]]:
    """Return strictly increasing us thresholds and P(X >= x) survival probabilities."""
    if not values_ns:
        raise ValueError("cannot compute CCDF on empty sample list")
    ordered = sorted(values_ns)
    n = len(ordered)
    xs: list[float] = []
    ys: list[float] = []
    for idx, val in enumerate(ordered):
        if idx == 0 or val != ordered[idx - 1]:
            xs.append(val / 1000.0)
            ys.append((n - idx) / n)
    return xs, ys


def format_bytes(num_bytes: float) -> str:
    """Format byte counts into concise human-readable units."""
    if num_bytes < 1024.0:
        return f"{int(round(num_bytes))} B"
    if num_bytes < 1024.0 * 1024.0:
        return f"{num_bytes / 1024.0:.1f} KB"
    return f"{num_bytes / (1024.0 * 1024.0):.1f} MB"


def load_summary_rows(path: Path) -> list[dict[str, str]]:
    """Read summary.csv rows after checking that the file exists and has records."""
    if not path.is_file():
        raise FileNotFoundError(f"summary CSV not found: {path}")
    with path.open("r", encoding="utf-8", newline="") as fh:
        rows = list(csv.DictReader(fh))
    if not rows:
        raise ValueError(f"summary CSV is empty: {path}")
    return rows


def load_jitter_samples(path: Path) -> dict[tuple[str, str, str], list[int]]:
    """Group raw jitter samples (ns) by (mode, tracer, variant)."""
    grouped: dict[tuple[str, str, str], list[int]] = defaultdict(list)
    if not path.is_file():
        return grouped
    with path.open("r", encoding="utf-8", newline="") as fh:
        for row in csv.DictReader(fh):
            key = (row["mode"], row["tracer"], row["variant"])
            grouped[key].append(int(row["jitter_ns"]))
    return grouped


def aggregate_mode(rows: list[dict[str, str]], mode: str) -> list[dict[str, float | str]]:
    """Compute per-scenario medians and min/max bounds for a single benchmark mode."""
    buckets: dict[tuple[str, str], list[dict[str, str]]] = defaultdict(list)
    for row in rows:
        if row["mode"] == mode:
            buckets[(row["tracer"], row["variant"])].append(row)

    summary: list[dict[str, float | str]] = []
    for (tracer, variant), group in buckets.items():
        walls = [float(r["workload_wall_ms"]) for r in group]
        summary.append({
            "tracer": tracer,
            "variant": variant,
            "label": f"{tracer} ({variant})" if variant != "default" else tracer,
            "wall_med": statistics.median(walls),
            "wall_min": min(walls),
            "wall_max": max(walls),
            "data_bytes": statistics.median(float(r["data_bytes"]) for r in group),
            "startup_ms": statistics.median(float(r["startup_ms"]) for r in group),
            "rss_mb": statistics.median(float(r["tracer_peak_rss_kb"]) for r in group) / 1024.0,
        })
    return sorted(summary, key=lambda item: float(item["wall_med"]))


def style_axes(ax: plt.Axes, title: str, xlabel: str, ylabel: str) -> None:
    """Apply consistent editorial light-card styling to a Matplotlib axis."""
    ax.set_facecolor(PANEL_BG)
    ax.set_title(title, fontsize=11, fontweight="bold", color=TEXT_MAIN, loc="left", pad=10)
    ax.set_xlabel(xlabel, fontsize=9.5, color=TEXT_MUTED)
    ax.set_ylabel(ylabel, fontsize=9.5, color=TEXT_MUTED)
    ax.tick_params(colors=TEXT_MUTED, labelsize=8.5)
    for spine in ("top", "right"):
        ax.spines[spine].set_visible(False)
    for spine in ("bottom", "left"):
        ax.spines[spine].set_color(BORDER)
    ax.grid(True, which="major", linestyle="-", linewidth=0.6, color=GRID, zorder=0)


def save_figure_atomic(fig: plt.Figure, dest: Path) -> None:
    """Save figure to a same-directory temp file and rename atomically."""
    dest.parent.mkdir(parents=True, exist_ok=True)
    tmp = dest.parent / f".{dest.stem}.tmp.{os.getpid()}.png"
    try:
        fig.savefig(tmp, format="png", dpi=180, bbox_inches="tight", facecolor=fig.get_facecolor())
        os.replace(tmp, dest)
    finally:
        if tmp.exists():
            tmp.unlink()
        plt.close(fig)


def plot_overview_latency(
    summary_rows: list[dict[str, str]],
    jitter_map: dict[tuple[str, str, str], list[int]],
    deadline_us: float,
    dest: Path,
) -> None:
    """Render Panel A (log10 syscall wall time) and Panel B (log-log wakeup jitter CCDF)."""
    fig, (ax_bar, ax_ccdf) = plt.subplots(1, 2, figsize=(12.5, 5.2), facecolor=CARD_BG)
    fig.suptitle("Latency & Tracing Overhead Comparison", fontsize=13, fontweight="bold",
                 color=TEXT_MAIN, y=0.98)

    sys_stats = aggregate_mode(summary_rows, "syscall")
    style_axes(ax_bar, "A. Syscall Burst Duration (Log10)", "Wall time (ms)", "")
    if sys_stats:
        labels = [str(s["label"]) for s in sys_stats]
        meds = [max(float(s["wall_med"]), 0.01) for s in sys_stats]
        colors = [scenario_style(str(s["tracer"]), str(s["variant"]))[0] for s in sys_stats]
        y_pos = list(range(len(labels)))
        bars = ax_bar.barh(y_pos, meds, color=colors, height=0.56, zorder=3)
        ax_bar.set_yticks(y_pos)
        ax_bar.set_yticklabels(labels)
        ax_bar.invert_yaxis()
        ax_bar.set_xscale("log")
        ax_bar.set_xlim(left=min(meds) * 0.5, right=max(meds) * 3.0)
        for bar, val in zip(bars, meds):
            txt = f"{val / 1000.0:.2f} s" if val >= 1000.0 else f"{val:.1f} ms"
            ax_bar.text(val * 1.12, bar.get_y() + bar.get_height() / 2.0, txt, va="center",
                        fontsize=8.5, color=TEXT_MAIN)
    else:
        ax_bar.text(0.5, 0.5, "No syscall rows", ha="center", va="center", transform=ax_bar.transAxes)

    target_mode = "mixed" if any(k[0] == "mixed" for k in jitter_map) else "periodic"
    style_axes(ax_ccdf, f"B. Wakeup Jitter CCDF ({target_mode}, Log-Log)", "Wakeup jitter (us)",
               "P(Jitter >= X)")
    curves = [(k, v) for k, v in sorted(jitter_map.items()) if k[0] == target_mode and v]
    if curves:
        for (mode, tracer, variant), samples in curves:
            xs, ys = compute_ccdf(samples)
            # Clamp 0-ns samples to 10 ns only for plotting so log-X axis drops no leading points.
            xs_plot = [max(x, 0.01) for x in xs]
            lbl = f"{tracer} ({variant})" if variant != "default" else tracer
            color, linestyle = scenario_style(tracer, variant)
            ax_ccdf.plot(xs_plot, ys, label=lbl, color=color, linestyle=linestyle, linewidth=2.0,
                         zorder=3)
        ax_ccdf.set_xscale("log")
        ax_ccdf.set_yscale("log")
        ax_ccdf.axvline(deadline_us, color="#EF4444", linestyle=":", linewidth=1.6,
                        label=f"{deadline_us:.0f} us SLA", zorder=4)
        ax_ccdf.legend(frameon=True, facecolor=CARD_BG, edgecolor=BORDER, fontsize=8,
                       loc="lower left")
    else:
        ax_ccdf.text(0.5, 0.5, "No jitter samples", ha="center", va="center",
                     transform=ax_ccdf.transAxes)

    fig.tight_layout(rect=(0.0, 0.0, 1.0, 0.94))
    save_figure_atomic(fig, dest)


def plot_resource_tradeoff(summary_rows: list[dict[str, str]], dest: Path) -> None:
    """Render Panel A (data volume) and Panel B (startup ms & peak RSS MB)."""
    fig, (ax_vol, ax_res) = plt.subplots(1, 2, figsize=(12.5, 5.2), facecolor=CARD_BG)
    fig.suptitle("Tracer Resource Footprint & Data Trade-off", fontsize=13, fontweight="bold",
                 color=TEXT_MAIN, y=0.98)

    vol_stats = sorted(
        (s for s in aggregate_mode(summary_rows, "syscall") if str(s["tracer"]) != "baseline"),
        key=lambda item: float(item["data_bytes"]),
    )
    style_axes(ax_vol, "A. Kernel-to-User Data Volume (Log10)", "Output size (bytes)", "")
    if vol_stats:
        labels = [str(s["label"]) for s in vol_stats]
        vals = [max(float(s["data_bytes"]), 1.0) for s in vol_stats]
        colors = [scenario_style(str(s["tracer"]), str(s["variant"]))[0] for s in vol_stats]
        y_pos = list(range(len(labels)))
        bars = ax_vol.barh(y_pos, vals, color=colors, height=0.52, zorder=3)
        ax_vol.set_yticks(y_pos)
        ax_vol.set_yticklabels(labels)
        ax_vol.invert_yaxis()
        ax_vol.set_xscale("log")
        ax_vol.set_xlim(right=max(vals) * 5.0)
        for bar, val in zip(bars, vals):
            ax_vol.text(val * 1.15, bar.get_y() + bar.get_height() / 2.0, format_bytes(val),
                        va="center", fontsize=8.5, color=TEXT_MAIN)

    by_tracer: dict[str, list[dict[str, float | str]]] = defaultdict(list)
    for item in vol_stats:
        by_tracer[str(item["tracer"])].append(item)

    style_axes(ax_res, "B. Startup Latency vs Peak Memory", "Tracer", "Startup latency (ms)")
    if by_tracer:
        tracers = sorted(by_tracer.keys())
        startups = [statistics.median(float(x["startup_ms"]) for x in by_tracer[t]) for t in tracers]
        rss_mbs = [statistics.median(float(x["rss_mb"]) for x in by_tracer[t]) for t in tracers]
        x_idx = list(range(len(tracers)))
        width = 0.36

        b1 = ax_res.bar([x - width / 2 for x in x_idx], startups, width=width, color="#3B82F6",
                        label="Startup (ms)", zorder=3)
        max_start = max(max(startups), 1.0)
        ax_res.set_ylim(0.0, max_start * 1.28)
        ax_res.set_ylabel("Startup latency (ms)", fontsize=9.5, color="#1E40AF")
        ax_res.tick_params(axis="y", colors="#1E40AF", labelsize=8.5)
        ax_res.set_xticks(x_idx)
        ax_res.set_xticklabels(tracers)

        ax_res2 = ax_res.twinx()
        b2 = ax_res2.bar([x + width / 2 for x in x_idx], rss_mbs, width=width, color="#10B981",
                         label="Peak RSS (MB)", zorder=3)
        max_rss = max(max(rss_mbs), 1.0)
        ax_res2.set_ylim(0.0, max_rss * 1.28)
        ax_res2.set_ylabel("Peak RSS (MB)", fontsize=9.5, color="#065F46")
        ax_res2.tick_params(axis="y", colors="#065F46", labelsize=8.5)
        ax_res2.spines["top"].set_visible(False)
        ax_res2.spines["left"].set_visible(False)
        ax_res2.spines["bottom"].set_visible(False)
        ax_res2.spines["right"].set_color(BORDER)

        for bar, val in zip(b1, startups):
            lbl = f"{val / 1000.0:.2f} s" if val >= 1000.0 else f"{val:.0f} ms"
            ax_res.text(bar.get_x() + bar.get_width() / 2.0, val + max_start * 0.02, lbl,
                        ha="center", va="bottom", fontsize=8.0, color="#1E40AF")
        for bar, val in zip(b2, rss_mbs):
            lbl = f"{val:.1f} MB" if val < 10.0 else f"{val:.0f} MB"
            ax_res2.text(bar.get_x() + bar.get_width() / 2.0, val + max_rss * 0.02, lbl,
                         ha="center", va="bottom", fontsize=8.0, color="#065F46")

        ax_res2.legend([b1, b2], ["Startup (ms)", "Peak RSS (MB)"], frameon=True,
                       facecolor=CARD_BG, edgecolor=BORDER, fontsize=8, loc="upper right")

    fig.tight_layout(rect=(0.0, 0.0, 1.0, 0.94))
    save_figure_atomic(fig, dest)


def main(argv: list[str] | None = None) -> int:
    """Load benchmark CSVs and render comparison plots atomically."""
    args = parse_args(argv)
    try:
        summary_rows = load_summary_rows(args.summary)
    except (FileNotFoundError, ValueError, KeyError) as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1

    jitter_map = load_jitter_samples(args.samples)
    if args.verbose:
        print(f"INFO: loaded {len(summary_rows)} summary rows", file=sys.stderr)

    plot_overview_latency(summary_rows, jitter_map, args.deadline_us,
                          args.out_dir / "overview_latency.png")
    plot_resource_tradeoff(summary_rows, args.out_dir / "resource_tradeoff.png")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
