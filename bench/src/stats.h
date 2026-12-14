#ifndef LINUX_TRACING_BENCH_STATS_H
#define LINUX_TRACING_BENCH_STATS_H

#include <stddef.h>
#include <stdint.h>
#include <time.h>

/**
 * @brief Status codes returned by statistics and time helpers.
 */
typedef enum {
    STATS_OK = 0,
    STATS_ERR_NULL_ARG,
    STATS_ERR_EMPTY,
    STATS_ERR_ALIAS,
    STATS_ERR_INVALID_ARG,
    STATS_ERR_OVERFLOW
} stats_status_t;

/**
 * @brief Aggregated nanosecond latency summary computed over raw samples.
 */
struct stats_summary {
    size_t count;
    uint64_t min_ns;
    uint64_t p50_ns;
    uint64_t p95_ns;
    uint64_t p99_ns;
    uint64_t p999_ns;
    uint64_t max_ns;
    size_t deadline_misses;
};

/**
 * @brief Compute min, max, nearest-rank percentiles, and deadline misses.
 *
 * Copies @p samples into caller-provided @p scratch before sorting so the
 * original chronological sample order stays untouched. Performs no heap I/O.
 *
 * @param samples      Input array of latency samples in nanoseconds.
 * @param count        Number of elements in @p samples (must be > 0).
 * @param scratch      Writable buffer of at least @p count elements, distinct from @p samples.
 * @param deadline_ns  Threshold in nanoseconds; samples strictly greater count as misses.
 * @param out          Destination summary struct.
 * @return STATS_OK on success, or an explicit error status otherwise.
 */
stats_status_t stats_compute(const uint64_t *samples, size_t count, uint64_t *scratch,
                             uint64_t deadline_ns, struct stats_summary *out);

/**
 * @brief Compute elapsed nanoseconds between two non-negative monotonic timestamps.
 *
 * Clamps to 0 if @p end is earlier than or equal to @p start.
 *
 * @param start   Start timestamp (non-negative seconds, tv_nsec in [0, 999999999]).
 * @param end     End timestamp (non-negative seconds, tv_nsec in [0, 999999999]).
 * @param out_ns  Destination elapsed nanoseconds.
 * @return STATS_OK on success, STATS_ERR_NULL_ARG, STATS_ERR_INVALID_ARG, or STATS_ERR_OVERFLOW.
 */
stats_status_t stats_timespec_diff_ns(struct timespec start, struct timespec end, uint64_t *out_ns);

/**
 * @brief Return a static human-readable label for a status code.
 *
 * @param status Status enum value.
 * @return Null-terminated static error name.
 */
const char *stats_status_str(stats_status_t status);

#endif
