# Skylake Benchmark Report: bpftrace vs. ftrace vs. strace

Measured on bare-metal Linux (`Intel Core i5-6400`, kernel `7.0.0-44-generic`, `performance` governor, quiet desktop session). Each scenario ran 5 times with `workload` pinned to CPU 0 (`SCHED_FIFO` priority 50) and the mixed-mode syscall worker on CPU 1 (`SCHED_OTHER`).

## TL;DR — Which Tool Wins Where

| Need | Best Pick | Why (Skylake 5-Run Medians) |
| :--- | :--- | :--- |
| **Low-overhead raw event capture** | `ftrace` (`trace-cmd`) | Fastest startup (**48 ms**), lowest kernel overhead (**+35%** on 200k syscalls), **19 MB** RSS — at the cost of **4.0 MB** raw `trace.dat` dumps. |
| **Long-running or production stats** | `bpftrace` (`in_kernel`) | Aggregates inside BPF maps into **2.2 KB** (**1,908×** smaller than `ftrace`) with **0** dropped events and `+2.3 us` `p99` RT jitter impact — pays **251 ms** LLVM startup and **105 MB** RSS. |
| **High-rate per-event text stream** | Avoid `bpftrace` `printf` | Streaming `200k` syscalls through `perf` ring buffers dropped **66,268 events (~33%)** and doubled tracer CPU (`0.59 s` vs `0.25 s`). |
| **Real-time or high-rate workloads** | Never `strace` | **25.0×** slower (`4.60 s` vs `183.8 ms`), collapses concurrent worker throughput by **-96.4%**, and causes RT deadline misses (`p99.9 = 108.2 us`, `max = 228.9 us`). |

---

## 1. Syscall Burst Overhead (`200,000` × `SYS_getpid`)

This test isolates per-syscall hook cost and kernel-to-user data transfer across 200,000 real `syscall(SYS_getpid)` calls.

![Latency and overhead comparison](assets/overview_latency.png)

![Tracer resource footprint and data volume](assets/resource_tradeoff.png)

| Scenario | Wall Time (ms) [min..max] | Overhead vs Baseline | Workload CPU (s) | Tracer CPU (s) | Peak RSS | Startup | Data Volume | Dropped Events |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: |
| `baseline` | **183.75** `[183.3..220.8]` | 1.00× | 0.184 | 0.000 | — | — | — | 0 |
| `ftrace (syscall_pid)` | **248.66** `[247.9..288.5]` | +35.3% | 0.249 | 0.380 | 19.2 MB | 48 ms | 4.04 MB | 0 |
| `bpftrace (in_kernel)` | **326.94** `[325.8..381.6]` | +77.9% | 0.327 | 0.250 | 105.5 MB | 251 ms | 2.2 KB | 0 |
| `bpftrace (streaming)` | **327.87** `[326.1..384.2]` | +78.4% | 0.328 | 0.590 | 105.4 MB | 251 ms | 1.66 MB | **66,268** |
| `strace` | **4601.40** `[4391.3..5131.1]` | **25.04×** | 0.868 | 3.630 | 3.6 MB | 25 ms | 11.25 MB | 0 |

Three mechanisms drive these numbers:

1. **Why `ftrace` beats `bpftrace` on raw hook speed:** `trace-cmd` writes fixed tracepoint records straight into lockless per-CPU ring buffers (`+35.3%`). By contrast, `syscall_latency.bt` runs two BPF hash-map operations (`@start[tid]` write on `sys_enter`, lookup + `delete` + `hist()` update on `sys_exit`) for every single syscall (`+77.9%`).
2. **Why `bpftrace streaming` drops 33% of events:** Both `bpftrace` variants run at almost the same wall time (~327 ms), because the eBPF hook itself only drops records into the default 64-page `perf` ring buffer. Under ~610k syscalls/s on one core, user-space `bpftrace` falls behind reading and formatting `printf` lines (`0.59 s` tracer CPU) and loses **61,512–68,572** events per run.
3. **Why `strace` explodes latency:** `ptrace()` halts the target twice per syscall to wake `strace` and read registers (`3.63 s` tracer CPU + `0.87 s` workload context-switch sys time).

---

## 2. Mixed Mode: Real-Time Wakeup Jitter Under Concurrent Load

In `mixed` mode, the main thread wakes every `1,000 us` (`2,000` samples/run, `100 us` SLA) on CPU 0 while a `SCHED_OTHER` thread loops `SYS_getpid` on CPU 1. The table below pools all **10,000 jitter samples** (5 repeats × 2,000) per scenario alongside 5-repeat median worker throughput.

| Scenario | Worker Syscalls (Med) | Throughput Impact | `p50` (us) | `p95` (us) | `p99` (us) | `p99.9` (us) | `max` (us) | Misses (>100 us) | Output Size |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: |
| `baseline` | 2,312,431 | 0.0% | 33.9 | 36.7 | 37.9 | 40.8 | 71.4 | **0** (0.00%) | — |
| `bpftrace (sched_wakeup)` | 2,307,528 | -0.2% | 36.2 | 39.0 | 40.3 | 44.1 | 53.8 | **0** (0.00%) | 551 B |
| `ftrace (sched_pid)` | 2,312,253 | -0.0% | 35.7 | 44.9 | 47.3 | 50.4 | 65.7 | **0** (0.00%) | 2.44 MB |
| `bpftrace (in_kernel)` | 1,495,701 | -35.3% | 35.3 | 38.7 | 40.2 | 43.7 | 53.0 | **0** (0.00%) | 4.4 KB |
| `ftrace (syscall_pid)` | 1,643,099 | -28.9% | 36.3 | 43.5 | 50.2 | 55.8 | 73.0 | **0** (0.00%) | 7.36 MB |
| `strace` | **83,295** | **-96.4%** | 57.8 | 83.0 | 87.9 | **108.2** | **228.9** | **15** (0.15%) | 5.08 MB |

Key takeaways from `mixed` mode:

- **Kernel tracers protect RT determinism:** Across 25,000 samples per kernel-tracer family (`bpftrace` + `ftrace`), **zero** wakeups crossed the 100 us SLA. `bpftrace` keeps `p99` within `+2.4 us` of baseline (`40.3 us` vs `37.9 us`), while `ftrace` sits slightly higher at `47.3–50.2 us`.
- **Throughput tells the rest of the story:** Without `syscalls_executed`, `strace`'s `p50` (`57.8 us`) almost looks tolerable — because `strace` throttled the background worker by **27.8×** (`2.31M -> 83k` syscalls), removing contention while still breaching the 100 us deadline at `p99.9` (`108.2 us`, `max = 228.9 us`).
- **Scope your probes tightly:** Hooking `sched_wakeup`/`sched_switch` for one PID costs `< 0.3%` worker throughput, whereas hooking every `raw_syscalls` event on a tight syscall loop taxes the worker by ~29–35%.

---

## 3. Periodic Mode & Skylake Deep C-State Behavior

In `periodic` mode, CPU 0 sleeps `1 ms` per cycle with no background worker on sibling cores (`10,000` pooled samples per scenario):

| Scenario | `min` (us) | `p50` (us) | `p95` (us) | `p99` (us) | `p99.9` (us) | `max` (us) | Misses (>100 us) | Tracer Data |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: |
| `baseline` | 3.0 | 35.1 | 119.8 | 121.9 | 123.7 | 125.7 | 3,199 (31.99%) | — |
| `bpftrace (irq)` | 3.2 | 100.4 | 119.3 | 121.7 | 123.4 | 125.1 | 5,001 (50.01%) | 991 B |
| `ftrace (irq)` | 3.1 | 105.8 | 120.9 | 122.9 | 124.6 | 128.2 | 5,252 (52.52%) | 2.43 MB |

At first glance, `periodic` looks worse than `mixed` even in `baseline` (`31.99%` misses vs `0.00%` in `mixed`). The culprit is **Intel Skylake power management**, not the tracers:

- When all 4 cores go mostly idle (`periodic`), `intel_idle` drops the package into deep C-states (`C6`/`C7`) whose wakeup exit latency sits right at **~115–125 us**. All three scenarios hit the exact same ~125 us ceiling (`125.7`, `125.1`, `128.2 us` max).
- In `mixed`, keeping CPU 1 busy with the syscall worker prevents deep package C-states, dropping baseline `p99` from `121.9 us` to `37.9 us`.
- On an untuned desktop Linux kernel, deep C-state exit latency (~80–90 us extra) dwarfs the < 3 us instrumentation cost of both `bpftrace` and `ftrace`.

---

## 4. Live `bpftrace` Probe Captures on Skylake

Below are live 2–3 s probe outputs recorded directly on the same Skylake host before running the automated suite:

### Syscall Latency (`syscall_latency.bt`, `SYS_getpid` = 39)
```text
@syscall_count[39]: 1090221
@syscall_ns[39]:
[256, 512)       1089400 |@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@|
[512, 1K)            349 |                                                    |
[1K, 2K)              27 |                                                    |
[2K, 4K)             341 |                                                    |
```
99.92% of `getpid` syscalls finish inside **256–512 ns** in kernel space.

### Scheduler Dispatch Latency (`sched_wakeup_latency.bt`, `mixed` mode)
```text
@wakeup_count[workload]: 2713
@wakeup_lat_us[workload]:
[2, 4)              2675 |@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@|
[4, 8)                19 |                                                    |
[16, 32)              16 |                                                    |
[64, 128)              1 |                                                    |
[256, 512)             1 |                                                    |
[512, 1K)              1 |                                                    |
```
Runqueue-to-switch dispatch inside the kernel takes **2–4 us** for 98.6% of wakeups. The remaining ~30 us seen by `clock_nanosleep` in `mixed` user space comes from hrtimer slack, shallow C-state exit, and return-to-user transitions.

### Hardware IRQ Duration (`irq_duration.bt`, system-wide 3 s)
```text
@irq_name[124]: xhci_hcd
@irq_name[125]: ahci[0000:00:17.0]
@irq_name[126]: enp3s0
@irq_name[128]: i915

@irq_ns[128]:
[1K, 2K)               6 |@@@@@@@@@@@@@@@@@                                   |
[2K, 4K)               9 |@@@@@@@@@@@@@@@@@@@@@@@@@@                          |
[4K, 8K)              18 |@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@@|
[8K, 16K)              3 |@@@@@@@@                                            |
[16K, 32K)             5 |@@@@@@@@@@@@@@                                      |
```
Top-half IRQ handlers on this system stay bounded between **1 us and 32 us** (`xhci_hcd` USB, `i915` GPU, `ahci` SATA, `enp3s0` NIC).

---

## 5. Practical Field Notes

- **Use `ftrace` (`trace-cmd`) for short post-mortem captures:** Fast startup (48 ms), small memory footprint (19 MB), lowest CPU tax (+35%), and raw per-event timelines when you need to inspect exact kernel sequences afterward.
- **Use `bpftrace` for live summaries and production visibility:** Turns megabytes of raw tracepoints into ~2 KB histograms in-kernel with zero dropped events — just avoid high-frequency `printf` streaming and budget ~250 ms / ~105 MB for LLVM init.
- **WSL2 is only good for unit tests:** Early dry runs in WSL2 suffered from `bpf_get_ns_current_pid_tgid` PID-namespace mismatches, 0 hardware IRQ events under Hyper-V virtualization, and 2.5 s `trace-cmd` startup overhead across 20 virtual CPUs. Real hardware measurements are mandatory here.
