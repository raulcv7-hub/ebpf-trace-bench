#include "config.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void set_defaults(struct workload_config *cfg);
static config_parse_status_t parse_option(int argc, char *const *argv, int *idx,
                                          struct workload_config *cfg, char *err_buf,
                                          size_t err_len);
static config_parse_status_t parse_numeric_option(int argc, char *const *argv, int *idx,
                                                  struct workload_config *cfg, char *err_buf,
                                                  size_t err_len);
static bool validate_config(const struct workload_config *cfg, char *err_buf, size_t err_len);
static bool require_next_arg(int argc, char *const *argv, int *idx, const char *opt,
                             const char **val, char *err_buf, size_t err_len);
static bool parse_mode(const char *val, workload_mode_t *out);
static bool parse_format(const char *val, output_format_t *out);
static bool parse_u64_range(const char *s, uint64_t min_v, uint64_t max_v, uint64_t *out);
static bool parse_i32_range(const char *s, int32_t min_v, int32_t max_v, int32_t *out);
static void write_error(char *err_buf, size_t err_len, const char *fmt, ...);

config_parse_status_t config_parse(int argc, char *const *argv, struct workload_config *out,
                                   char *err_buf, size_t err_buf_len) {
    if (err_buf != NULL && err_buf_len > 0U) {
        err_buf[0] = '\0';
    }
    if (out == NULL || argv == NULL || argc < 1) {
        write_error(err_buf, err_buf_len, "invalid parser arguments");
        return CONFIG_PARSE_ERROR;
    }

    set_defaults(out);

    for (int i = 1; i < argc; ++i) {
        config_parse_status_t st = parse_option(argc, argv, &i, out, err_buf, err_buf_len);
        if (st != CONFIG_PARSE_OK) {
            return st;
        }
    }

    if (!validate_config(out, err_buf, err_buf_len)) {
        return CONFIG_PARSE_ERROR;
    }
    return CONFIG_PARSE_OK;
}

const char *config_mode_str(workload_mode_t mode) {
    switch (mode) {
    case WORKLOAD_MODE_SYSCALL:
        return "syscall";
    case WORKLOAD_MODE_PERIODIC:
        return "periodic";
    case WORKLOAD_MODE_MIXED:
        return "mixed";
    }
    return "unknown";
}

const char *config_format_str(output_format_t format) {
    switch (format) {
    case OUTPUT_FORMAT_CSV:
        return "csv";
    case OUTPUT_FORMAT_JSON:
        return "json";
    }
    return "unknown";
}

static void set_defaults(struct workload_config *cfg) {
    cfg->mode = WORKLOAD_MODE_PERIODIC;
    cfg->syscalls = WORKLOAD_DEFAULT_SYSCALLS;
    cfg->samples = WORKLOAD_DEFAULT_SAMPLES;
    cfg->warmup = WORKLOAD_DEFAULT_WARMUP;
    cfg->period_us = WORKLOAD_DEFAULT_PERIOD_US;
    cfg->deadline_us = WORKLOAD_DEFAULT_DEADLINE_US;
    cfg->cpu = WORKLOAD_CPU_UNPINNED;
    cfg->worker_cpu = WORKLOAD_CPU_UNPINNED;
    cfg->rt_prio = 0;
    cfg->strict_rt = false;
    cfg->wait_start = false;
    cfg->samples_out_path = NULL;
    cfg->format = OUTPUT_FORMAT_CSV;
    cfg->no_header = false;
    cfg->verbose = false;
}

static config_parse_status_t parse_option(int argc, char *const *argv, int *idx,
                                          struct workload_config *cfg, char *err_buf,
                                          size_t err_len) {
    const char *arg = argv[*idx];
    const char *val = NULL;

    if (strcmp(arg, "-h") == 0 || strcmp(arg, "--help") == 0) {
        return CONFIG_PARSE_HELP;
    }
    if (strcmp(arg, "-V") == 0 || strcmp(arg, "--version") == 0) {
        return CONFIG_PARSE_VERSION;
    }
    if (strcmp(arg, "--strict-rt") == 0) {
        cfg->strict_rt = true;
        return CONFIG_PARSE_OK;
    }
    if (strcmp(arg, "--wait-start") == 0) {
        cfg->wait_start = true;
        return CONFIG_PARSE_OK;
    }
    if (strcmp(arg, "--no-header") == 0) {
        cfg->no_header = true;
        return CONFIG_PARSE_OK;
    }
    if (strcmp(arg, "-v") == 0 || strcmp(arg, "--verbose") == 0) {
        cfg->verbose = true;
        return CONFIG_PARSE_OK;
    }
    if (strcmp(arg, "--mode") == 0) {
        if (!require_next_arg(argc, argv, idx, arg, &val, err_buf, err_len)) {
            return CONFIG_PARSE_ERROR;
        }
        if (!parse_mode(val, &cfg->mode)) {
            write_error(err_buf, err_len, "invalid mode '%s' (expected syscall|periodic|mixed)",
                        val);
            return CONFIG_PARSE_ERROR;
        }
        return CONFIG_PARSE_OK;
    }
    if (strcmp(arg, "--format") == 0) {
        if (!require_next_arg(argc, argv, idx, arg, &val, err_buf, err_len)) {
            return CONFIG_PARSE_ERROR;
        }
        if (!parse_format(val, &cfg->format)) {
            write_error(err_buf, err_len, "invalid format '%s' (expected csv|json)", val);
            return CONFIG_PARSE_ERROR;
        }
        return CONFIG_PARSE_OK;
    }
    if (strcmp(arg, "--samples-out") == 0) {
        if (!require_next_arg(argc, argv, idx, arg, &val, err_buf, err_len)) {
            return CONFIG_PARSE_ERROR;
        }
        if (val[0] == '\0') {
            write_error(err_buf, err_len, "--samples-out path cannot be empty");
            return CONFIG_PARSE_ERROR;
        }
        cfg->samples_out_path = val;
        return CONFIG_PARSE_OK;
    }
    return parse_numeric_option(argc, argv, idx, cfg, err_buf, err_len);
}

static config_parse_status_t parse_numeric_option(int argc, char *const *argv, int *idx,
                                                  struct workload_config *cfg, char *err_buf,
                                                  size_t err_len) {
    const char *arg = argv[*idx];
    const char *val = NULL;
    uint64_t u64 = 0U;

    if (strcmp(arg, "--syscalls") == 0) {
        if (!require_next_arg(argc, argv, idx, arg, &val, err_buf, err_len) ||
            !parse_u64_range(val, 1U, WORKLOAD_MAX_SYSCALLS, &cfg->syscalls)) {
            write_error(err_buf, err_len, "invalid --syscalls (expected 1..%llu)",
                        (unsigned long long)WORKLOAD_MAX_SYSCALLS);
            return CONFIG_PARSE_ERROR;
        }
        return CONFIG_PARSE_OK;
    }
    if (strcmp(arg, "--samples") == 0) {
        if (!require_next_arg(argc, argv, idx, arg, &val, err_buf, err_len) ||
            !parse_u64_range(val, 1U, (uint64_t)WORKLOAD_MAX_SAMPLES, &u64)) {
            write_error(err_buf, err_len, "invalid --samples (expected 1..%zu)",
                        WORKLOAD_MAX_SAMPLES);
            return CONFIG_PARSE_ERROR;
        }
        cfg->samples = (size_t)u64;
        return CONFIG_PARSE_OK;
    }
    if (strcmp(arg, "--warmup") == 0) {
        if (!require_next_arg(argc, argv, idx, arg, &val, err_buf, err_len) ||
            !parse_u64_range(val, 0U, (uint64_t)WORKLOAD_MAX_WARMUP, &u64)) {
            write_error(err_buf, err_len, "invalid --warmup (expected 0..%zu)",
                        WORKLOAD_MAX_WARMUP);
            return CONFIG_PARSE_ERROR;
        }
        cfg->warmup = (size_t)u64;
        return CONFIG_PARSE_OK;
    }
    if (strcmp(arg, "--period-us") == 0) {
        if (!require_next_arg(argc, argv, idx, arg, &val, err_buf, err_len) ||
            !parse_u64_range(val, WORKLOAD_MIN_PERIOD_US, WORKLOAD_MAX_PERIOD_US,
                             &cfg->period_us)) {
            write_error(err_buf, err_len, "invalid --period-us (expected %llu..%llu)",
                        (unsigned long long)WORKLOAD_MIN_PERIOD_US,
                        (unsigned long long)WORKLOAD_MAX_PERIOD_US);
            return CONFIG_PARSE_ERROR;
        }
        return CONFIG_PARSE_OK;
    }
    if (strcmp(arg, "--deadline-us") == 0) {
        if (!require_next_arg(argc, argv, idx, arg, &val, err_buf, err_len) ||
            !parse_u64_range(val, 1U, WORKLOAD_MAX_DEADLINE_US, &cfg->deadline_us)) {
            write_error(err_buf, err_len, "invalid --deadline-us (expected 1..%llu)",
                        (unsigned long long)WORKLOAD_MAX_DEADLINE_US);
            return CONFIG_PARSE_ERROR;
        }
        return CONFIG_PARSE_OK;
    }
    if (strcmp(arg, "--cpu") == 0) {
        if (!require_next_arg(argc, argv, idx, arg, &val, err_buf, err_len) ||
            !parse_i32_range(val, WORKLOAD_CPU_UNPINNED, WORKLOAD_MAX_CPU_ID, &cfg->cpu)) {
            write_error(err_buf, err_len, "invalid --cpu (expected -1..%d)", WORKLOAD_MAX_CPU_ID);
            return CONFIG_PARSE_ERROR;
        }
        return CONFIG_PARSE_OK;
    }
    if (strcmp(arg, "--worker-cpu") == 0) {
        if (!require_next_arg(argc, argv, idx, arg, &val, err_buf, err_len) ||
            !parse_i32_range(val, WORKLOAD_CPU_UNPINNED, WORKLOAD_MAX_CPU_ID, &cfg->worker_cpu)) {
            write_error(err_buf, err_len, "invalid --worker-cpu (expected -1..%d)",
                        WORKLOAD_MAX_CPU_ID);
            return CONFIG_PARSE_ERROR;
        }
        return CONFIG_PARSE_OK;
    }
    if (strcmp(arg, "--rt") == 0) {
        if (!require_next_arg(argc, argv, idx, arg, &val, err_buf, err_len) ||
            !parse_i32_range(val, 0, WORKLOAD_MAX_RT_PRIO, &cfg->rt_prio)) {
            write_error(err_buf, err_len, "invalid --rt (expected 0..%d)", WORKLOAD_MAX_RT_PRIO);
            return CONFIG_PARSE_ERROR;
        }
        return CONFIG_PARSE_OK;
    }

    write_error(err_buf, err_len,
                arg[0] == '-' ? "unknown option '%s'" : "unexpected positional argument '%s'", arg);
    return CONFIG_PARSE_ERROR;
}

static bool validate_config(const struct workload_config *cfg, char *err_buf, size_t err_len) {
    if (cfg->strict_rt && cfg->rt_prio == 0) {
        write_error(err_buf, err_len, "--strict-rt requires --rt <1..%d>", WORKLOAD_MAX_RT_PRIO);
        return false;
    }
    return true;
}

static bool require_next_arg(int argc, char *const *argv, int *idx, const char *opt,
                             const char **val, char *err_buf, size_t err_len) {
    if (*idx + 1 >= argc) {
        write_error(err_buf, err_len, "missing value for %s", opt);
        return false;
    }
    *idx += 1;
    *val = argv[*idx];
    return true;
}

static bool parse_mode(const char *val, workload_mode_t *out) {
    if (strcmp(val, "syscall") == 0) {
        *out = WORKLOAD_MODE_SYSCALL;
        return true;
    }
    if (strcmp(val, "periodic") == 0) {
        *out = WORKLOAD_MODE_PERIODIC;
        return true;
    }
    if (strcmp(val, "mixed") == 0) {
        *out = WORKLOAD_MODE_MIXED;
        return true;
    }
    return false;
}

static bool parse_format(const char *val, output_format_t *out) {
    if (strcmp(val, "csv") == 0) {
        *out = OUTPUT_FORMAT_CSV;
        return true;
    }
    if (strcmp(val, "json") == 0) {
        *out = OUTPUT_FORMAT_JSON;
        return true;
    }
    return false;
}

static bool parse_u64_range(const char *s, uint64_t min_v, uint64_t max_v, uint64_t *out) {
    /* Reject leading whitespace, signs, or empty strings before strtoull wraps negatives. */
    if (s == NULL || s[0] < '0' || s[0] > '9') {
        return false;
    }
    errno = 0;
    char *end = NULL;
    unsigned long long parsed = strtoull(s, &end, 10);
    if (errno == ERANGE || end == s || *end != '\0') {
        return false;
    }
    if (parsed < min_v || parsed > max_v) {
        return false;
    }
    *out = (uint64_t)parsed;
    return true;
}

static bool parse_i32_range(const char *s, int32_t min_v, int32_t max_v, int32_t *out) {
    if (s == NULL || s[0] == '\0') {
        return false;
    }
    bool valid_prefix = (s[0] == '-') ? (s[1] >= '0' && s[1] <= '9') : (s[0] >= '0' && s[0] <= '9');
    if (!valid_prefix) {
        return false;
    }
    errno = 0;
    char *end = NULL;
    long long parsed = strtoll(s, &end, 10);
    if (errno == ERANGE || end == s || *end != '\0') {
        return false;
    }
    if (parsed < (long long)min_v || parsed > (long long)max_v) {
        return false;
    }
    *out = (int32_t)parsed;
    return true;
}

static void write_error(char *err_buf, size_t err_len, const char *fmt, ...) {
    if (err_buf == NULL || err_len == 0U) {
        return;
    }
    va_list args;
    va_start(args, fmt);
    vsnprintf(err_buf, err_len, fmt, args);
    va_end(args);
}
