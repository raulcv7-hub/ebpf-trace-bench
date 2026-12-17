# Testbed Environment

Hardware, OS, kernel tracing state, and tracepoint schemas for the bare-metal Skylake test machine used in the final 5-repeat benchmark run.

## 1. Host System and Toolchain

| Component | Value |
| :--- | :--- |
| **OS** | Linux Mint 22.3 (Zena), Ubuntu 24.04 LTS base |
| **Kernel** | `7.0.0-44-generic` (`x86_64`) |
| **Virtualization** | None (bare-metal native execution) |
| **Compiler / Linker** | `gcc` 13.3.0 (`Ubuntu 13.3.0-6ubuntu2~24.04.2`), GNU `ld` 2.42 |
| **Build & Lint Tools** | GNU Make 4.3, `clang-format` 18.1.3, `shellcheck`, GNU `/usr/bin/time` |
| **Tracing Tools** | `bpftrace` v0.20.2, `trace-cmd` 3.2.0, `strace` 6.8 |
| **Analysis / Plotting** | Python 3.12.3, `matplotlib` 3.6.3 |

Two practical quirks worth noting on this box:
- `trace-cmd --version` prints nothing on 3.2.0; `run_bench.sh` pulls the version string from `trace-cmd -h`.
- The desktop locale is Spanish (`es_ES.UTF-8`), so `run_bench.sh` forces `LC_ALL=C` to keep decimal separators and awk parsing consistent.

## 2. CPU, Cache, and Memory Topology

- **CPU:** Intel Core i5-6400 @ 2.70 GHz (Skylake, 4 cores / 4 threads, no SMT)
- **Frequency / Governor:** 800 MHz min / ~3.00 GHz sustained turbo during runs; governor pinned to `performance` via `powerprofilesctl` + `scaling_governor` (restored to `powersave` afterward)
- **Caches:** 4 × 32 KiB L1d, 4 × 32 KiB L1i, 4 × 256 KiB L2, 6 MiB shared L3
- **Memory & Swap:** 7.7 GiB RAM, 4 KiB pages, **0 B swap**
- **PMU / VM:** `kernel.perf_event_paranoid = -1`, `vm.max_map_count = 1048576`

## 3. Kernel Tracing State

- **BTF:** `/sys/kernel/btf/vmlinux` present (6.9 MiB)
- **BPF JIT:** Enabled (`/proc/sys/net/core/bpf_jit_enable = 1`)
- **Lockdown:** `none [integrity] confidentiality` — reading `/sys/kernel/debug/sched/preempt` returns `EPERM` even as root, while both `bpftrace` and `trace-cmd` attach and record fine under `sudo`.
- **Tracefs:** `/sys/kernel/tracing` mounted; `SCHED_FIFO` and `mlockall` require root (`ulimit -r = 0` for normal users).

## 4. Verified Tracepoint Schemas

Checked via `sudo bpftrace -lv` before running probes:

```text
tracepoint:raw_syscalls:sys_enter
    long id
    unsigned long args[6]

tracepoint:raw_syscalls:sys_exit
    long id
    long ret

tracepoint:sched:sched_wakeup
    char comm[16]
    pid_t pid
    int prio
    int target_cpu

tracepoint:sched:sched_switch
    char prev_comm[16]
    pid_t prev_pid
    int prev_prio
    long prev_state
    char next_comm[16]
    pid_t next_pid
    int next_prio

tracepoint:irq:irq_handler_entry
    int irq
    __data_loc char[] name

tracepoint:irq:irq_handler_exit
    int irq
    int ret
```
