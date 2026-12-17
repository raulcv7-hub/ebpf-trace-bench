# Architecture and Measurement Design

How the workload, external tracers, and harness interact without polluting latency numbers with measurement artifacts.

![Tracing architectures across user space and kernel boundaries](assets/tracing_architectures.svg)

## 1. Module Split in C

The C code keeps pure math separate from POSIX/OS calls so core logic stays testable without root:

- **Pure core (`stats.c`, `config.c`):** Nearest-rank percentiles, overflow-safe `timespec` subtraction, and bounded CLI parsing with zero syscalls or heap I/O.
- **POSIX shell (`runner.c`, `workload.c`):** Thread pinning (`sched_setaffinity` / `pthread_attr_setaffinity_np`), `SCHED_FIFO` + `mlockall`, `SIGUSR1` wait-start sync, and CSV/JSON output.

## 2. Keeping Instrumentation Noise Out of Measurements

- **Real kernel transitions:** Syscall bursts call `syscall(SYS_getpid)` directly instead of `clock_gettime()` (resolved via vDSO in user space) or `getpid()` libc wrappers that may cache PIDs.
- **Zero allocations in the timed window:** `runner_execute()` allocates sample and scratch arrays up front. Sorting, percentiles, and file writes run after the clock stops.
- **Race-free `--wait-start` handshake:** `bpftrace` spends ~250 ms compiling scripts with LLVM before attaching probes. With `--wait-start`, `workload` blocks `SIGUSR1` via `pthread_sigmask`, prints `READY <pid>` to `stderr`, and waits in `sigwait`. `run_bench.sh` launches the tracer, waits for its probe-ready banner, captures its PID, and only then sends `SIGUSR1`.
- **Worker thread isolation in `mixed` mode:** `runner.c` spawns the background syscall worker with `PTHREAD_EXPLICIT_SCHED` and `SCHED_OTHER` pinned to CPU 1 (`pthread_attr_setaffinity_np`) so the `SCHED_FIFO` periodic thread on CPU 0 never gets starved and the worker fails fast on bad CPU IDs.
- **Separating workload CPU from tracer CPU:** `workload` reports its own CPU time via `getrusage(RUSAGE_SELF)`, while GNU `/usr/bin/time` wraps the external tracer process independently.
- **Ring-buffer drain before `SIGINT`:** After `workload` exits, `run_bench.sh` waits `0.25 s` (`bpftrace`) or `0.10 s` (`ftrace`) before sending `SIGINT` so user-space readers flush queued events and report real `Lost N events` / `overrun` counters.

## 3. Kernel Cleanup Invariants

On `trace-cmd 3.2.0`, `trace-cmd reset` disables active events but leaves `/sys/kernel/tracing/tracing_on` at `1`. To guarantee a quiet kernel even on `Ctrl-C`, `run_bench.sh` traps `EXIT INT TERM`, terminates active child processes, runs `trace-cmd reset`, writes `0` to `/sys/kernel/tracing/tracing_on`, removes staging temp files, and restores `SUDO_UID`/`SUDO_GID` ownership on output files.

## 4. Benchmark Matrix

```mermaid
flowchart LR
    Workload["workload (--wait-start)"] -->|"syscall mode"| S["baseline, bpftrace (agg/stream), ftrace, strace"]
    Workload -->|"periodic mode"| P["baseline, bpftrace (irq), ftrace (irq)"]
    Workload -->|"mixed mode (RT + syscalls)"| M["baseline, bpftrace (sched/syscall), ftrace, strace"]
```

`strace` attaches via `ptrace()` and only sees syscall traps and signals, so scheduler dispatch and hardware IRQ benchmarks compare `baseline`, `bpftrace`, and `ftrace`.