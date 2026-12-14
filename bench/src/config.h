#ifndef LINUX_TRACING_BENCH_CONFIG_H
#define LINUX_TRACING_BENCH_CONFIG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define WORKLOAD_VERSION "0.1.0"

#define WORKLOAD_DEFAULT_SYSCALLS UINT64_C(200000)
#define WORKLOAD_MAX_SYSCALLS UINT64_C(100000000)

#define WORKLOAD_DEFAULT_SAMPLES ((size_t)2000U)
#define WORKLOAD_MAX_SAMPLES ((size_t)1000000U)

#define WORKLOAD_DEFAULT_WARMUP ((size_t)100U)
#define WORKLOAD_MAX_WARMUP ((size_t)100000U)

#define WORKLOAD_DEFAULT_PERIOD_US UINT64_C(1000)
#define WORKLOAD_MIN_PERIOD_US UINT64_C(10)
#define WORKLOAD_MAX_PERIOD_US UINT64_C(10000000)

#define WORKLOAD_DEFAULT_DEADLINE_US UINT64_C(100)
#define WORKLOAD_MAX_DEADLINE_US UINT64_C(10000000)

#define WORKLOAD_CPU_UNPINNED ((int32_t)-1)
#define WORKLOAD_MAX_CPU_ID ((int32_t)1023)
#define WORKLOAD_MAX_RT_PRIO ((int32_t)99)

/**
 * @brief Execution mode selected for the benchmark workload.
 */
typedef enum {
    WORKLOAD_MODE_SYSCALL = 0,
    WORKLOAD_MODE_PERIODIC,
    WORKLOAD_MODE_MIXED
} workload_mode_t;

/**
 * @brief Machine-readable output format emitted to stdout.
 */
typedef enum { OUTPUT_FORMAT_CSV = 0, OUTPUT_FORMAT_JSON } output_format_t;

/**
 * @brief Result of parsing command-line arguments.
 */
typedef enum {
    CONFIG_PARSE_OK = 0,
    CONFIG_PARSE_HELP,
    CONFIG_PARSE_VERSION,
    CONFIG_PARSE_ERROR
} config_parse_status_t;

/**
 * @brief Fully validated workload configuration parsed once at startup.
 */
struct workload_config {
    workload_mode_t mode;
    uint64_t syscalls;
    size_t samples;
    size_t warmup;
    uint64_t period_us;
    uint64_t deadline_us;
    int32_t cpu;
    int32_t worker_cpu;
    int32_t rt_prio;
    bool strict_rt;
    bool wait_start;
    const char *samples_out_path;
    output_format_t format;
    bool no_header;
    bool verbose;
};

/**
 * @brief Parse and validate CLI arguments into a typed configuration struct.
 *
 * Performs strict bounded integer parsing independent of locale. When returning
 * CONFIG_PARSE_ERROR, writes a human-readable diagnostic into @p err_buf.
 *
 * @param argc         Argument count from main().
 * @param argv         Argument vector from main().
 * @param out          Destination configuration struct (initialized to defaults).
 * @param err_buf      Optional buffer for parse error messages.
 * @param err_buf_len  Size of @p err_buf in bytes.
 * @return CONFIG_PARSE_OK, CONFIG_PARSE_HELP, CONFIG_PARSE_VERSION, or CONFIG_PARSE_ERROR.
 */
config_parse_status_t config_parse(int argc, char *const *argv, struct workload_config *out,
                                   char *err_buf, size_t err_buf_len);

/**
 * @brief Return the canonical string name for a workload mode.
 *
 * @param mode Mode enum value.
 * @return Static null-terminated mode string.
 */
const char *config_mode_str(workload_mode_t mode);

/**
 * @brief Return the canonical string name for an output format.
 *
 * @param format Format enum value.
 * @return Static null-terminated format string.
 */
const char *config_format_str(output_format_t format);

#endif
