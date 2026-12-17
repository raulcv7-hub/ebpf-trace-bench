# Linux Kernel Tracing Benchmark

Benchmark comparing **`bpftrace` (eBPF)**, **`ftrace` (`trace-cmd`)**, and **`strace`** under 200k-syscall bursts and `SCHED_FIFO` periodic wakeups on bare-metal Linux.

![Skylake latency and wakeup jitter comparison](docs/assets/overview_latency.png)

## Key Findings (Core i5-6400, Kernel `7.0.0-44-generic`)

| Tracer | 200k Syscalls | Startup | Peak RSS | Output Size | Mixed RT Misses (>100 us) |
| :--- | :---: | :---: | :---: | :---: | :---: |
| **`baseline`** | 183.8 ms | — | — | — | 0 / 10,000 |
| **`ftrace` (`trace-cmd`)** | **248.7 ms** (+35%) | **48 ms** | 19.2 MB | 4.04 MB | 0 / 10,000 |
| **`bpftrace` (`in_kernel`)** | 326.9 ms (+78%) | 251 ms | 105.5 MB | **2.2 KB** | 0 / 10,000 |
| **`bpftrace` (`streaming`)** | 327.9 ms (+78%) | 251 ms | 105.4 MB | 1.66 MB (**66k dropped**) | — |
| **`strace` (`ptrace`)** | **4.60 s** (25.0×) | 25 ms | 3.6 MB | 11.25 MB | **15 / 10,000** (-96.4% worker load) |

- **`ftrace` is the cheapest raw recorder:** Fast startup (48 ms), small RSS (19 MB), and the lowest runtime overhead (+35%), at the cost of multi-megabyte `trace.dat` dumps.
- **`bpftrace` trades startup RAM for tiny output:** Compiles with LLVM (~251 ms, ~105 MB), then shrinks megabytes of tracepoints into a **2.2 KB** histogram with zero dropped events. Printing every event via `printf` drops ~33% under load.
- **`strace` breaks real-time workloads:** Two `ptrace` stops per syscall throttle concurrent tasks by **27.8×** (`2.31M -> 83k` syscalls) and push tail jitter past the 100 us SLA; it also cannot trace `sched_switch` or hardware IRQs.

![Tracing architectures across user space and kernel boundaries](docs/assets/tracing_architectures.svg)

## Quickstart

Run formatting checks, strict C11 build, `shellcheck`, unit tests, and ASan/UBSan sanitizers (no `sudo` needed):

```bash
make check
make test-sanitizers
```

Run the 5-repeat benchmark suite as root on native Linux (`>= 5.15` with BTF and `tracefs`), then rebuild the charts from `bench/results/`:

```bash
make bench
make plot
```

For a 1-repeat smoke test (~25 s):

```bash
make build
sudo LC_ALL=C bash bench/scripts/run_bench.sh --quick
```

## Documentation

- [Skylake Benchmark Report](docs/report.md) — Full 5-run tables, live `.bt` probe captures, and C-state analysis.
- [Architecture & Methodology](docs/architecture.md) — C module boundaries, `SIGUSR1` handshake, and `tracefs` cleanup traps.
- [Testbed Environment](docs/environment.md) — Skylake hardware profile, kernel state, and verified tracepoint schemas.
- [Project Specification](docs/spec.md) — CLI contracts, metrics, CSV schemas, and test tiers.
- [License](LICENSE) — MIT.
