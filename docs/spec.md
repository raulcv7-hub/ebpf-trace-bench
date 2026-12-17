# Project Specification: Linux Kernel Tracing Benchmark

## 1. Goal

Compare `bpftrace` (eBPF), `ftrace` (`trace-cmd`), and `strace` (`ptrace`) under syscall bursts and periodic real-time workloads on stock Linux. Each tool sits at a different OS boundary:

- **`bpftrace`:** Compiles probes via LLVM, passes kernel verifier checks, JITs to native code, and aggregates histograms inside BPF maps before printing small summaries.
- **`ftrace`:** Writes raw tracepoint records into kernel ring buffers (`tracefs`) with low hook overhead, then streams raw trace data out to `trace.dat`.
- **`strace`:** Pauses the traced task twice per syscall via `ptrace()`. It cannot see internal kernel events like `sched_switch` or hardware IRQs.

## 2. Scope

### In Scope
- Three `bpftrace` scripts (`.bt`) for syscall latency, scheduler wakeup latency, and hardware IRQ duration.
- A C11 POSIX workload binary (`workload`) running syscall bursts, periodic `CLOCK_MONOTONIC` sleeps, or both concurrently.
- A Bash harness (`run_bench.sh`) orchestrating `baseline`, `bpftrace`, `ftrace`, and `strace` runs with resource tracking and cleanup traps.
- A Python plotter (`plot_results.py`), unit/sanitizer test suites, and an analysis report (`docs/report.md`).

### Out of Scope
- Custom C `libbpf`/XDP programs, `PREEMPT_RT` kernel patches, and network/block-I/O benchmarks.

## 3. Repository Layout

```text
.
├── Makefile                    # Single entrypoint for builds, checks, tests, bench, plot
├── .clang-format
├── .editorconfig
├── .gitattributes
├── .gitignore
├── LICENSE
├── README.md
├── bpftrace/
│   ├── syscall_latency.bt
│   ├── sched_wakeup_latency.bt
│   └── irq_duration.bt
├── bench/
│   ├── src/
│   │   ├── config.h / config.c # Typed CLI config parser
│   │   ├── stats.h / stats.c   # Pure percentile & timespec diff math
│   │   ├── runner.h / runner.c # POSIX threads, affinity, SCHED_FIFO, SIGUSR1 sync
│   │   └── workload.c          # CLI entrypoint and atomic sample output
│   ├── tests/
│   │   ├── test_config.c       # CLI parser unit tests
│   │   ├── test_stats.c        # percentile & overflow unit tests
│   │   └── test_plot.py        # CCDF & CSV plotting unit tests
│   ├── scripts/
│   │   ├── run_bench.sh        # Root benchmark harness
│   │   └── plot_results.py     # Generates PNG charts from bench/results/*.csv
│   └── results/                # Benchmark outputs (summary.csv, jitter_samples.csv, env_metadata.json)
└── docs/
    ├── spec.md                 # This specification
    ├── architecture.md         # Module split and isolation design
    ├── environment.md          # Hardware profile and tracepoint schemas
    ├── report.md               # Quantitative Skylake findings and tradeoffs
    └── assets/                 # Tracing architecture SVG and generated PNG plots
```

## 4. `bpftrace` Probes (`bpftrace/`)

1. **`syscall_latency.bt` (`$1=pid`, `$2=stream`):** Tracks `raw_syscalls:sys_enter` -> `sys_exit` keyed by `tid`. Mode `0` aggregates per-syscall ns histograms in `@syscall_ns`; mode `1` streams every event with `printf` to isolate ring-buffer copy cost.
2. **`sched_wakeup_latency.bt` (`$1=pid`):** Measures `sched:sched_wakeup` -> `sched:sched_switch` dispatch delay in microseconds (`@wakeup_lat_us`) for the target thread.
3. **`irq_duration.bt`:** Measures `irq:irq_handler_entry` -> `irq:irq_handler_exit` nanoseconds keyed by `(cpu, (int64)args->irq)` with IRQ names kept in `@irq_name[$irq]`.

## 5. Workload CLI Contract (`build/workload`)

- **Modes (`--mode`):** `syscall` (`N` × `syscall(SYS_getpid)`), `periodic` (`clock_nanosleep(TIMER_ABSTIME)` jitter in ns after `--warmup` cycles), or `mixed` (RT periodic main thread + `SCHED_OTHER` syscall worker).
- **Key options:** `--syscalls`, `--samples`, `--warmup`, `--period-us`, `--deadline-us`, `--cpu`, `--worker-cpu`, `--rt`, `--strict-rt`, `--wait-start`, `--samples-out`, `--format <csv|json>`, `--no-header`, `-v/--verbose`, `-h/--help`, `-V/--version`.
- **Exit codes:** `0` success, `1` runtime/OS error, `2` invalid CLI usage. Machine output goes to `stdout` (`LC_ALL=C` dot decimals); warnings and `READY <pid>` go to `stderr`.

## 6. Metrics & Output Schemas (`bench/results/`)

Benchmarks track workload impact (**RED**: wall ms, syscall throughput, wakeup jitter `min`/`p50`/`p95`/`p99`/`p99.9`/`max`, `deadline_misses`) and tracer cost (**USE**: tracer `user`/`sys` CPU, `Peak RSS` KB, `startup_ms`, `data_bytes`, `dropped_events`).

- **`summary.csv`:**
  ```text
  timestamp_utc,mode,tracer,variant,repeat_idx,syscalls_executed,workload_wall_ms,workload_user_s,workload_sys_s,tracer_user_s,tracer_sys_s,tracer_peak_rss_kb,startup_ms,data_bytes,dropped_events,samples_n,min_ns,p50_ns,p95_ns,p99_ns,p999_ns,max_ns,deadline_misses,rt_active
  ```
- **`jitter_samples.csv`:** `mode,tracer,variant,repeat_idx,sample_idx,jitter_ns`
- **`env_metadata.json`:** Kernel release, arch, CPU model, core count, governor, BTF, lockdown mode, benchmark config, and tool versions (`gcc`, `bpftrace`, `trace-cmd`, `strace`, `python3`).

## 7. Harness Variants & Verification Tiers

`run_bench.sh` compares `baseline`, `bpftrace` (`in_kernel`, `streaming`, `sched_wakeup`, `irq`), `ftrace` (`trace-cmd record` with `-P <pid> -c` or IRQ tracepoints), and `strace` (`syscall` and `mixed` modes only).

- **Tier 1 (`make check`, no root):** `clang-format --dry-run --Werror`, strict C11 compile (`-Wall -Wextra -Werror -Wpedantic -Wconversion`), `shellcheck`, `py_compile`, `test_stats`, `test_config`, and `test_plot.py`.
- **Tier 2 (`make test-sanitizers`, no root):** `test_stats`, `test_config`, and a short `mixed` `workload` run with `--samples-out` under `-fsanitize=address,undefined`.
- **Tier 3 (`make bench && make plot`, root for `bench`):** Full 5-repeat bare-metal run leaving `/sys/kernel/tracing/tracing_on = 0`, followed by `overview_latency.png` and `resource_tradeoff.png` generation.