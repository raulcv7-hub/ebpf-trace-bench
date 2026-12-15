#ifndef LINUX_TRACING_BENCH_RUNNER_H
#define LINUX_TRACING_BENCH_RUNNER_H

#include "config.h"
#include "stats.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * @brief Result produced by a complete workload execution.
 */
struct runner_result {
    uint64_t syscalls_executed;
    double wall_ms;
    double user_s;
    double sys_s;
    bool rt_active;
    struct stats_summary jitter_stats;
    uint64_t *raw_samples;
    size_t raw_samples_count;
};

/**
 * @brief Block until SIGUSR1 arrives after signaling readiness on stderr.
 *
 * Masks SIGUSR1 prior to printing READY <pid> to eliminate startup races
 * when an external harness attaches a tracer before releasing execution.
 *
 * @return true on clean signal receipt, false on POSIX signal setup error.
 */
bool runner_wait_for_start(void);

/**
 * @brief Execute the configured workload and populate @p out.
 *
 * Caller owns @p out->raw_samples (when non-NULL) and must free it with
 * runner_result_free(). Diagnostics and RT fallback warnings go to stderr.
 *
 * @param cfg Validated configuration struct.
 * @param out Destination result structure.
 * @return true on success, false on fatal OS or allocation error.
 */
bool runner_execute(const struct workload_config *cfg, struct runner_result *out);

/**
 * @brief Release dynamically allocated sample buffers held by @p result.
 *
 * @param result Result structure to clean up (safe on NULL or zeroed struct).
 */
void runner_result_free(struct runner_result *result);

#endif
