#include "config.h"
#include "runner.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void print_help(void);
static void log_effective_config(const struct workload_config *cfg);
static void emit_csv(const struct workload_config *cfg, const struct runner_result *res);
static void emit_json(const struct workload_config *cfg, const struct runner_result *res);
static bool write_samples_csv(const char *path, const uint64_t *samples, size_t count);

int main(int argc, char **argv) {
    struct workload_config cfg;
    char err[256];
    config_parse_status_t st = config_parse(argc, argv, &cfg, err, sizeof(err));

    switch (st) {
    case CONFIG_PARSE_HELP:
        print_help();
        return 0;
    case CONFIG_PARSE_VERSION:
        printf("workload %s\n", WORKLOAD_VERSION);
        return 0;
    case CONFIG_PARSE_ERROR:
        fprintf(stderr, "ERROR: %s\nUse --help for usage.\n", err);
        return 2;
    case CONFIG_PARSE_OK:
        break;
    }

    if (cfg.verbose) {
        log_effective_config(&cfg);
    }

    if (cfg.wait_start && !runner_wait_for_start()) {
        return 1;
    }

    struct runner_result res;
    if (!runner_execute(&cfg, &res)) {
        return 1;
    }

    if (cfg.samples_out_path != NULL && res.raw_samples_count > 0U) {
        if (!write_samples_csv(cfg.samples_out_path, res.raw_samples, res.raw_samples_count)) {
            runner_result_free(&res);
            return 1;
        }
    }

    if (cfg.format == OUTPUT_FORMAT_JSON) {
        emit_json(&cfg, &res);
    } else {
        emit_csv(&cfg, &res);
    }

    runner_result_free(&res);
    return 0;
}

static void print_help(void) {
    printf("Usage: workload [options]\n\n"
           "Deterministic Linux syscall and periodic RT jitter generator.\n\n"
           "Options:\n"
           "  --mode <syscall|periodic|mixed>  Execution mode (default: periodic)\n"
           "  --syscalls <N>                   Syscall burst count (default: 200000)\n"
           "  --samples <N>                    Periodic wakeup samples (default: 2000)\n"
           "  --warmup <W>                     Warmup cycles discarded (default: 100)\n"
           "  --period-us <P>                  Timer period in microseconds (default: 1000)\n"
           "  --deadline-us <D>                Jitter miss threshold in us (default: 100)\n"
           "  --cpu <id>                       Pin main thread to CPU (-1 = unpinned)\n"
           "  --worker-cpu <id>                Pin mixed-mode worker thread to CPU\n"
           "  --rt <prio>                      Request SCHED_FIFO priority 1..99 (default: 0)\n"
           "  --strict-rt                      Fail instead of falling back on EPERM\n"
           "  --wait-start                     Print READY <pid> to stderr, wait for SIGUSR1\n"
           "  --samples-out <path>             Write raw sample_idx,jitter_ns CSV\n"
           "  --format <csv|json>              Output format on stdout (default: csv)\n"
           "  --no-header                      Omit CSV header row\n"
           "  -v, --verbose                    Log effective configuration to stderr\n"
           "  -h, --help                       Show help (exit 0)\n"
           "  -V, --version                    Show version (exit 0)\n\n"
           "Exit codes: 0 success, 1 runtime error, 2 invalid CLI arguments.\n");
}

static void log_effective_config(const struct workload_config *cfg) {
    fprintf(stderr,
            "INFO: mode=%s syscalls=%llu samples=%zu warmup=%zu period_us=%llu "
            "deadline_us=%llu cpu=%d worker_cpu=%d rt=%d strict_rt=%d format=%s\n",
            config_mode_str(cfg->mode), (unsigned long long)cfg->syscalls, cfg->samples,
            cfg->warmup, (unsigned long long)cfg->period_us, (unsigned long long)cfg->deadline_us,
            cfg->cpu, cfg->worker_cpu, cfg->rt_prio, cfg->strict_rt ? 1 : 0,
            config_format_str(cfg->format));
}

static void emit_csv(const struct workload_config *cfg, const struct runner_result *res) {
    if (!cfg->no_header) {
        printf("mode,syscalls_executed,workload_wall_ms,workload_user_s,workload_sys_s,"
               "samples_n,min_ns,p50_ns,p95_ns,p99_ns,p999_ns,max_ns,deadline_misses,rt_active\n");
    }
    printf(
        "%s,%llu,%.3f,%.6f,%.6f,%zu,%llu,%llu,%llu,%llu,%llu,%llu,%zu,%d\n",
        config_mode_str(cfg->mode), (unsigned long long)res->syscalls_executed, res->wall_ms,
        res->user_s, res->sys_s, res->jitter_stats.count,
        (unsigned long long)res->jitter_stats.min_ns, (unsigned long long)res->jitter_stats.p50_ns,
        (unsigned long long)res->jitter_stats.p95_ns, (unsigned long long)res->jitter_stats.p99_ns,
        (unsigned long long)res->jitter_stats.p999_ns, (unsigned long long)res->jitter_stats.max_ns,
        res->jitter_stats.deadline_misses, res->rt_active ? 1 : 0);
}

static void emit_json(const struct workload_config *cfg, const struct runner_result *res) {
    printf(
        "{\"mode\":\"%s\",\"syscalls_executed\":%llu,\"workload_wall_ms\":%.3f,"
        "\"workload_user_s\":%.6f,\"workload_sys_s\":%.6f,\"samples_n\":%zu,"
        "\"min_ns\":%llu,\"p50_ns\":%llu,\"p95_ns\":%llu,\"p99_ns\":%llu,"
        "\"p999_ns\":%llu,\"max_ns\":%llu,\"deadline_misses\":%zu,\"rt_active\":%s}\n",
        config_mode_str(cfg->mode), (unsigned long long)res->syscalls_executed, res->wall_ms,
        res->user_s, res->sys_s, res->jitter_stats.count,
        (unsigned long long)res->jitter_stats.min_ns, (unsigned long long)res->jitter_stats.p50_ns,
        (unsigned long long)res->jitter_stats.p95_ns, (unsigned long long)res->jitter_stats.p99_ns,
        (unsigned long long)res->jitter_stats.p999_ns, (unsigned long long)res->jitter_stats.max_ns,
        res->jitter_stats.deadline_misses, res->rt_active ? "true" : "false");
}

static bool write_samples_csv(const char *path, const uint64_t *samples, size_t count) {
    char tmp_path[512];
    int n = snprintf(tmp_path, sizeof(tmp_path), "%s.tmp.%ld", path, (long)getpid());
    if (n < 0 || (size_t)n >= sizeof(tmp_path)) {
        fprintf(stderr, "ERROR: --samples-out path too long\n");
        return false;
    }

    FILE *fp = fopen(tmp_path, "w");
    if (fp == NULL) {
        fprintf(stderr, "ERROR: cannot open '%s': %s\n", tmp_path, strerror(errno));
        return false;
    }

    if (fprintf(fp, "sample_idx,jitter_ns\n") < 0) {
        fclose(fp);
        remove(tmp_path);
        return false;
    }
    for (size_t i = 0; i < count; ++i) {
        if (fprintf(fp, "%zu,%llu\n", i, (unsigned long long)samples[i]) < 0) {
            fclose(fp);
            remove(tmp_path);
            return false;
        }
    }
    if (fclose(fp) != 0) {
        remove(tmp_path);
        return false;
    }
    if (rename(tmp_path, path) != 0) {
        fprintf(stderr, "ERROR: rename '%s' -> '%s' failed: %s\n", tmp_path, path, strerror(errno));
        remove(tmp_path);
        return false;
    }
    return true;
}
