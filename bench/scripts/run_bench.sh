#!/usr/bin/env bash
set -euo pipefail

export LC_ALL=C

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd -- "$SCRIPT_DIR/../.." && pwd)"
WORKLOAD_BIN="$ROOT_DIR/build/workload"
BPF_DIR="$ROOT_DIR/bpftrace"
OUT_DIR="$ROOT_DIR/bench/results"

REPEATS=5
SYSCALLS=200000
SAMPLES=2000
WARMUP=100
PERIOD_US=1000
DEADLINE_US=100
RT_PRIO=50

TMP_DIR=""
STAGING_SUM=""
STAGING_SAMP=""
STAGING_META=""
ACTIVE_WORKLOAD_PID=""
ACTIVE_TIME_PID=""
ACTIVE_TRACER_PID=""

usage() {
  cat <<'EOF'
Usage: run_bench.sh [options]

Run baseline, bpftrace, ftrace, and strace kernel tracing benchmarks.

Options:
  -r, --repeats <N>    Repetitions per scenario (default: 5)
  -n, --syscalls <N>   Syscall burst iterations (default: 200000)
  -s, --samples <N>    Periodic wakeup samples (default: 2000)
  -q, --quick          Fast smoke preset (1 repeat, 50000 syscalls, 300 samples)
  -o, --out-dir <dir>  Output directory (default: bench/results)
  -h, --help           Show this help message
EOF
}

find_child_pid() {
  local ppid="$1"
  pgrep -P "$ppid" 2>/dev/null | awk 'NR==1{pid=$1} END{print pid}' || true
}

cleanup() {
  local pid f
  if [ -z "$ACTIVE_TRACER_PID" ] && [ -n "$ACTIVE_TIME_PID" ]; then
    ACTIVE_TRACER_PID="$(find_child_pid "$ACTIVE_TIME_PID")"
  fi
  for pid in "$ACTIVE_WORKLOAD_PID" "$ACTIVE_TRACER_PID" "$ACTIVE_TIME_PID"; do
    if [ -n "$pid" ] && kill -0 "$pid" 2>/dev/null; then
      kill -TERM "$pid" 2>/dev/null || true
      wait "$pid" 2>/dev/null || true
    fi
  done
  if command -v trace-cmd >/dev/null 2>&1; then
    trace-cmd reset >/dev/null 2>&1 || true
  fi
  if [ -w /sys/kernel/tracing/tracing_on ]; then
    printf '0\n' > /sys/kernel/tracing/tracing_on 2>/dev/null || true
  fi
  for f in "$STAGING_SUM" "$STAGING_SAMP" "$STAGING_META"; do
    if [ -n "$f" ] && [ -f "$f" ]; then
      rm -f "$f"
    fi
  done
  if [ -n "$TMP_DIR" ] && [ -d "$TMP_DIR" ]; then
    rm -rf "$TMP_DIR"
  fi
}

trap cleanup EXIT INT TERM

require_arg() {
  if [ "$1" -lt 2 ]; then
    echo "ERROR: missing value for '$2'" >&2
    usage >&2
    exit 2
  fi
}

parse_args() {
  while [ "$#" -gt 0 ]; do
    case "$1" in
      -r|--repeats) require_arg "$#" "$1"; REPEATS="$2"; shift 2 ;;
      -n|--syscalls) require_arg "$#" "$1"; SYSCALLS="$2"; shift 2 ;;
      -s|--samples) require_arg "$#" "$1"; SAMPLES="$2"; shift 2 ;;
      -q|--quick) REPEATS=1; SYSCALLS=50000; SAMPLES=300; WARMUP=50; shift ;;
      -o|--out-dir) require_arg "$#" "$1"; OUT_DIR="$2"; shift 2 ;;
      -h|--help) usage; exit 0 ;;
      *) echo "ERROR: unknown option '$1'" >&2; usage >&2; exit 2 ;;
    esac
  done
}

preflight_checks() {
  if [ "${EUID:-$(id -u)}" -ne 0 ]; then
    echo "ERROR: run_bench.sh must run as root (use: make bench)" >&2
    exit 1
  fi
  local bin
  for bin in "$WORKLOAD_BIN" bpftrace trace-cmd strace /usr/bin/time stdbuf pgrep awk stat; do
    command -v "$bin" >/dev/null 2>&1 || { echo "ERROR: missing required tool '$bin'" >&2; exit 1; }
  done
  [ -d /sys/kernel/tracing ] || { echo "ERROR: /sys/kernel/tracing not mounted" >&2; exit 1; }
}

capture_match() {
  local pat="$1"
  shift
  local raw
  raw="$("$@" 2>&1 || true)"
  # Consume all input in awk without early exit so pipefail never triggers SIGPIPE.
  printf '%s\n' "$raw" | awk -v p="$pat" '$0 ~ p {if (!f) {res=$0; f=1}} END {print res}' | tr -d '"\n\r'
}

write_env_metadata() {
  local target="$1"
  local kver arch ncpu cpu_model gov="unknown" btf="false" lockdown="unavailable"
  kver="$(uname -r)"
  arch="$(uname -m)"
  ncpu="$(nproc)"
  cpu_model="$(awk -F': *' '/model name/{print $2; exit}' /proc/cpuinfo | tr -d '"\n\r')"

  if [ -r /sys/devices/system/cpu/cpu0/cpufreq/scaling_governor ]; then
    gov="$(tr -d '"\n\r' < /sys/devices/system/cpu/cpu0/cpufreq/scaling_governor)"
  fi
  if [ -r /sys/kernel/btf/vmlinux ]; then
    btf="true"
  fi
  if [ -r /sys/kernel/security/lockdown ]; then
    lockdown="$(tr -d '"\n\r' < /sys/kernel/security/lockdown)"
  fi

  local v_gcc v_bpf v_ftrace v_strace v_py
  v_gcc="$(capture_match "." gcc --version)"
  v_bpf="$(capture_match "." bpftrace --version)"
  v_ftrace="$(capture_match "trace-cmd version" trace-cmd -h)"
  v_strace="$(capture_match "." strace --version)"
  v_py="$(capture_match "." python3 --version)"

  cat > "$target" <<EOF
{
  "timestamp_utc": "$(date -u +%Y-%m-%dT%H:%M:%SZ)",
  "kernel_release": "$kver",
  "arch": "$arch",
  "cpu_model": "$cpu_model",
  "cpu_count": $ncpu,
  "cpufreq_governor": "$gov",
  "btf_available": $btf,
  "lockdown_mode": "$lockdown",
  "repeats": $REPEATS,
  "syscalls": $SYSCALLS,
  "samples": $SAMPLES,
  "period_us": $PERIOD_US,
  "deadline_us": $DEADLINE_US,
  "rt_prio": $RT_PRIO,
  "versions": {
    "gcc": "$v_gcc",
    "bpftrace": "$v_bpf",
    "trace_cmd": "$v_ftrace",
    "strace": "$v_strace",
    "python3": "$v_py"
  }
}
EOF
}

wait_for_ready_pid() {
  local err_file="$1" work_pid="$2" i=0
  while [ "$i" -lt 250 ]; do
    if grep -q '^READY ' "$err_file" 2>/dev/null; then
      awk '/^READY /{print $2; exit}' "$err_file"
      return 0
    fi
    if ! kill -0 "$work_pid" 2>/dev/null; then
      echo "ERROR: workload exited before READY signal" >&2
      cat "$err_file" >&2 || true
      return 1
    fi
    sleep 0.02
    i=$((i + 1))
  done
  echo "ERROR: workload timed out before READY signal" >&2
  return 1
}

wait_for_tracer_ready() {
  local pattern="$1" out_f="$2" err_f="$3" time_pid="$4" i=0
  while [ "$i" -lt 750 ]; do
    if grep -q "$pattern" "$out_f" "$err_f" 2>/dev/null; then
      return 0
    fi
    if ! kill -0 "$time_pid" 2>/dev/null; then
      echo "ERROR: tracer exited prematurely" >&2
      cat "$err_f" >&2 || true
      return 1
    fi
    sleep 0.02
    i=$((i + 1))
  done
  echo "ERROR: tracer readiness timeout waiting for '$pattern'" >&2
  return 1
}

sum_ftrace_overruns() {
  awk '
    {
      line = $0
      if (match(line, /commit overrun:[ \t]*[0-9]+/)) {
        s = substr(line, RSTART, RLENGTH)
        sub(/.*commit overrun:[ \t]*/, "", s)
        sum += s + 0
        found = 1
        gsub(/commit overrun:[ \t]*[0-9]+/, "", line)
      }
      if (match(line, /overrun:[ \t]*[0-9]+/)) {
        s = substr(line, RSTART, RLENGTH)
        sub(/.*overrun:[ \t]*/, "", s)
        sum += s + 0
        found = 1
      }
      if (match(line, /dropped events:[ \t]*[0-9]+/)) {
        s = substr(line, RSTART, RLENGTH)
        sub(/.*dropped events:[ \t]*/, "", s)
        sum += s + 0
        found = 1
      }
    }
    END { print (found ? sum + 0 : -1) }
  '
}

parse_dropped_events() {
  local tracer="$1" out_f="$2" err_f="$3" trace_dat="$4"
  case "$tracer" in
    bpftrace)
      awk '/Lost [0-9]+ events/{sum += $2} END{print sum + 0}' "$err_f" "$out_f" 2>/dev/null
      ;;
    ftrace)
      local from_logs
      from_logs="$(cat "$err_f" "$out_f" 2>/dev/null | sum_ftrace_overruns)"
      if [ "$from_logs" -ge 0 ]; then
        echo "$from_logs"
        return 0
      fi
      if [ -f "$trace_dat" ]; then
        local from_dat
        from_dat="$(trace-cmd report --stat -i "$trace_dat" 2>/dev/null | sum_ftrace_overruns || echo "-1")"
        if [ "$from_dat" -ge 0 ]; then
          echo "$from_dat"
          return 0
        fi
      fi
      echo "0"
      ;;
    *) echo "0" ;;
  esac
}

run_case() {
  local mode="$1" tracer="$2" variant="$3" rep="$4" sum_csv="$5" samp_csv="$6"
  local worker_cpu=0
  if [ "$(nproc)" -ge 2 ]; then
    worker_cpu=1
  fi

  local w_out="$TMP_DIR/w_out.csv" w_err="$TMP_DIR/w_err.log" w_samp="$TMP_DIR/w_samp.csv"
  local t_out="$TMP_DIR/t_out.log" t_err="$TMP_DIR/t_err.log" t_time="$TMP_DIR/t_time.csv"
  local trace_dat="$TMP_DIR/trace.dat" strace_log="$TMP_DIR/strace.log"
  rm -f "$w_out" "$w_err" "$w_samp" "$t_out" "$t_err" "$t_time" "$trace_dat" "$strace_log"

  local -a w_cmd=("$WORKLOAD_BIN" --mode "$mode" --syscalls "$SYSCALLS" --samples "$SAMPLES"
    --warmup "$WARMUP" --period-us "$PERIOD_US" --deadline-us "$DEADLINE_US"
    --cpu 0 --worker-cpu "$worker_cpu" --rt "$RT_PRIO" --no-header --wait-start)
  if [ "$mode" != "syscall" ]; then
    w_cmd+=(--samples-out "$w_samp")
  fi

  "${w_cmd[@]}" >"$w_out" 2>"$w_err" &
  ACTIVE_WORKLOAD_PID=$!
  local wpid
  wpid="$(wait_for_ready_pid "$w_err" "$ACTIVE_WORKLOAD_PID")"

  local startup_ms=0 data_bytes=0 t_user="0.00" t_sys="0.00" t_rss=0 dropped=0
  if [ "$tracer" != "baseline" ]; then
    local -a t_cmd=()
    local ready_pat=""
    case "$tracer:$variant" in
      bpftrace:in_kernel)
        t_cmd=(stdbuf -oL -eL bpftrace "$BPF_DIR/syscall_latency.bt" "$wpid" 0)
        ready_pat="Tracing syscalls" ;;
      bpftrace:streaming)
        t_cmd=(stdbuf -oL -eL bpftrace "$BPF_DIR/syscall_latency.bt" "$wpid" 1)
        ready_pat="Tracing syscalls" ;;
      bpftrace:sched_wakeup)
        t_cmd=(stdbuf -oL -eL bpftrace "$BPF_DIR/sched_wakeup_latency.bt" "$wpid")
        ready_pat="Tracing scheduler wakeup" ;;
      bpftrace:irq)
        t_cmd=(stdbuf -oL -eL bpftrace "$BPF_DIR/irq_duration.bt")
        ready_pat="Tracing hardware IRQ" ;;
      ftrace:syscall_pid)
        t_cmd=(stdbuf -oL -eL trace-cmd record -P "$wpid" -c
          -e raw_syscalls:sys_enter -e raw_syscalls:sys_exit -o "$trace_dat")
        ready_pat="Hit Ctrl" ;;
      ftrace:sched_pid)
        t_cmd=(stdbuf -oL -eL trace-cmd record -P "$wpid" -c
          -e sched:sched_wakeup -e sched:sched_switch -o "$trace_dat")
        ready_pat="Hit Ctrl" ;;
      ftrace:irq)
        t_cmd=(stdbuf -oL -eL trace-cmd record
          -e irq:irq_handler_entry -e irq:irq_handler_exit -o "$trace_dat")
        ready_pat="Hit Ctrl" ;;
      strace:default)
        t_cmd=(strace -f -T -p "$wpid" -o "$strace_log")
        ready_pat="attached" ;;
      *) echo "ERROR: unknown tracer/variant '$tracer:$variant'" >&2; exit 1 ;;
    esac

    local t0_ns t1_ns
    t0_ns="$(date +%s%N)"
    /usr/bin/time -f "%U,%S,%M" -o "$t_time" "${t_cmd[@]}" >"$t_out" 2>"$t_err" &
    ACTIVE_TIME_PID=$!

    wait_for_tracer_ready "$ready_pat" "$t_out" "$t_err" "$ACTIVE_TIME_PID"
    t1_ns="$(date +%s%N)"
    startup_ms="$(((t1_ns - t0_ns) / 1000000))"
    ACTIVE_TRACER_PID="$(find_child_pid "$ACTIVE_TIME_PID")"
  fi

  kill -USR1 "$wpid"
  wait "$ACTIVE_WORKLOAD_PID"
  ACTIVE_WORKLOAD_PID=""

  if [ "$tracer" != "baseline" ]; then
    # Allow user-space ring-buffer consumers to drain queued events before stopping.
    case "$tracer" in
      bpftrace) sleep 0.25 ;;
      ftrace) sleep 0.10 ;;
    esac

    if [ -z "$ACTIVE_TRACER_PID" ] && [ -n "$ACTIVE_TIME_PID" ]; then
      ACTIVE_TRACER_PID="$(find_child_pid "$ACTIVE_TIME_PID")"
    fi
    if [ -n "$ACTIVE_TRACER_PID" ] && kill -0 "$ACTIVE_TRACER_PID" 2>/dev/null; then
      kill -INT "$ACTIVE_TRACER_PID" 2>/dev/null || true
    fi
    wait "$ACTIVE_TIME_PID" 2>/dev/null || true
    ACTIVE_TIME_PID=""
    ACTIVE_TRACER_PID=""
    if [ "$tracer" = "ftrace" ]; then
      trace-cmd reset >/dev/null 2>&1 || true
    fi

    read -r t_user t_sys t_rss < <(
      awk -F',' '/^[0-9]+(\.[0-9]+)?,[0-9]+(\.[0-9]+)?,[0-9]+$/ {u=$1; s=$2; m=$3}
      END {printf "%s %s %s\n", (u=="" ? "0.00" : u), (s=="" ? "0.00" : s), (m=="" ? "0" : m)}' \
        "$t_time" 2>/dev/null || echo "0.00 0.00 0"
    )
    dropped="$(parse_dropped_events "$tracer" "$t_out" "$t_err" "$trace_dat")"
    case "$tracer" in
      bpftrace) [ -f "$t_out" ] && data_bytes="$(stat -c%s "$t_out")" ;;
      ftrace) [ -f "$trace_dat" ] && data_bytes="$(stat -c%s "$trace_dat")" ;;
      strace) [ -f "$strace_log" ] && data_bytes="$(stat -c%s "$strace_log")" ;;
    esac
  fi

  local _m w_sc w_wall w_user w_sys w_sn w_min w_p50 w_p95 w_p99 w_p999 w_max w_miss w_rt
  IFS=',' read -r _m w_sc w_wall w_user w_sys w_sn w_min w_p50 w_p95 w_p99 w_p999 w_max w_miss w_rt < "$w_out"
  printf '%s,%s,%s,%s,%d,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s\n' \
    "$(date -u +%Y-%m-%dT%H:%M:%SZ)" "$mode" "$tracer" "$variant" "$rep" \
    "$w_sc" "$w_wall" "$w_user" "$w_sys" "$t_user" "$t_sys" "$t_rss" "$startup_ms" "$data_bytes" "$dropped" \
    "$w_sn" "$w_min" "$w_p50" "$w_p95" "$w_p99" "$w_p999" "$w_max" "$w_miss" "$w_rt" >> "$sum_csv"

  if [ "$mode" != "syscall" ] && [ -f "$w_samp" ]; then
    awk -F',' -v m="$mode" -v t="$tracer" -v v="$variant" -v r="$rep" \
      'NR>1 {printf "%s,%s,%s,%d,%s,%s\n", m, t, v, r, $1, $2}' "$w_samp" >> "$samp_csv"
  fi
}

main() {
  parse_args "$@"
  preflight_checks
  mkdir -p "$OUT_DIR"
  TMP_DIR="$(mktemp -d)"
  chmod 0700 "$TMP_DIR"

  STAGING_SUM="$OUT_DIR/summary.csv.tmp.$$"
  STAGING_SAMP="$OUT_DIR/jitter_samples.csv.tmp.$$"
  STAGING_META="$OUT_DIR/env_metadata.json.tmp.$$"

  printf '%s\n' "timestamp_utc,mode,tracer,variant,repeat_idx,syscalls_executed,workload_wall_ms,workload_user_s,workload_sys_s,tracer_user_s,tracer_sys_s,tracer_peak_rss_kb,startup_ms,data_bytes,dropped_events,samples_n,min_ns,p50_ns,p95_ns,p99_ns,p999_ns,max_ns,deadline_misses,rt_active" > "$STAGING_SUM"
  printf '%s\n' "mode,tracer,variant,repeat_idx,sample_idx,jitter_ns" > "$STAGING_SAMP"
  write_env_metadata "$STAGING_META"

  local rep
  for rep in $(seq 1 "$REPEATS"); do
    echo "[bench] repeat $rep/$REPEATS: syscall mode"
    run_case syscall baseline default "$rep" "$STAGING_SUM" "$STAGING_SAMP"
    run_case syscall bpftrace in_kernel "$rep" "$STAGING_SUM" "$STAGING_SAMP"
    run_case syscall bpftrace streaming "$rep" "$STAGING_SUM" "$STAGING_SAMP"
    run_case syscall ftrace syscall_pid "$rep" "$STAGING_SUM" "$STAGING_SAMP"
    run_case syscall strace default "$rep" "$STAGING_SUM" "$STAGING_SAMP"

    echo "[bench] repeat $rep/$REPEATS: periodic mode (IRQ focus)"
    run_case periodic baseline default "$rep" "$STAGING_SUM" "$STAGING_SAMP"
    run_case periodic bpftrace irq "$rep" "$STAGING_SUM" "$STAGING_SAMP"
    run_case periodic ftrace irq "$rep" "$STAGING_SUM" "$STAGING_SAMP"

    echo "[bench] repeat $rep/$REPEATS: mixed mode (RT jitter under syscall load)"
    run_case mixed baseline default "$rep" "$STAGING_SUM" "$STAGING_SAMP"
    run_case mixed bpftrace sched_wakeup "$rep" "$STAGING_SUM" "$STAGING_SAMP"
    run_case mixed bpftrace in_kernel "$rep" "$STAGING_SUM" "$STAGING_SAMP"
    run_case mixed ftrace sched_pid "$rep" "$STAGING_SUM" "$STAGING_SAMP"
    run_case mixed ftrace syscall_pid "$rep" "$STAGING_SUM" "$STAGING_SAMP"
    run_case mixed strace default "$rep" "$STAGING_SUM" "$STAGING_SAMP"
  done

  mv "$STAGING_SUM" "$OUT_DIR/summary.csv"
  mv "$STAGING_SAMP" "$OUT_DIR/jitter_samples.csv"
  mv "$STAGING_META" "$OUT_DIR/env_metadata.json"

  if [ -n "${SUDO_UID:-}" ] && [ -n "${SUDO_GID:-}" ]; then
    chown "${SUDO_UID}:${SUDO_GID}" \
      "$OUT_DIR" "$OUT_DIR/summary.csv" "$OUT_DIR/jitter_samples.csv" "$OUT_DIR/env_metadata.json" \
      2>/dev/null || true
  fi
  echo "[bench] complete -> $OUT_DIR/{summary.csv,jitter_samples.csv,env_metadata.json}"
}

main "$@"
