#include "stats.h"

#include <stdlib.h>
#include <string.h>

static int compare_u64(const void *lhs, const void *rhs);
static uint64_t nearest_rank(const uint64_t *sorted, size_t count, size_t num, size_t den);
static int is_valid_timespec(struct timespec ts);

stats_status_t stats_compute(const uint64_t *samples, size_t count, uint64_t *scratch,
                             uint64_t deadline_ns, struct stats_summary *out) {
    if (samples == NULL || scratch == NULL || out == NULL) {
        return STATS_ERR_NULL_ARG;
    }
    if (count == 0) {
        return STATS_ERR_EMPTY;
    }
    if (samples == scratch) {
        return STATS_ERR_ALIAS;
    }
    if (count > SIZE_MAX / sizeof(uint64_t)) {
        return STATS_ERR_OVERFLOW;
    }

    memcpy(scratch, samples, count * sizeof(uint64_t));
    qsort(scratch, count, sizeof(uint64_t), compare_u64);

    size_t misses = 0;
    for (size_t i = 0; i < count; ++i) {
        if (scratch[i] > deadline_ns) {
            ++misses;
        }
    }

    out->count = count;
    out->min_ns = scratch[0];
    out->p50_ns = nearest_rank(scratch, count, 50U, 100U);
    out->p95_ns = nearest_rank(scratch, count, 95U, 100U);
    out->p99_ns = nearest_rank(scratch, count, 99U, 100U);
    out->p999_ns = nearest_rank(scratch, count, 999U, 1000U);
    out->max_ns = scratch[count - 1U];
    out->deadline_misses = misses;

    return STATS_OK;
}

stats_status_t stats_timespec_diff_ns(struct timespec start, struct timespec end,
                                      uint64_t *out_ns) {
    if (out_ns == NULL) {
        return STATS_ERR_NULL_ARG;
    }
    if (!is_valid_timespec(start) || !is_valid_timespec(end)) {
        return STATS_ERR_INVALID_ARG;
    }
    if (end.tv_sec < start.tv_sec || (end.tv_sec == start.tv_sec && end.tv_nsec <= start.tv_nsec)) {
        *out_ns = 0U;
        return STATS_OK;
    }

    uint64_t sec_diff = (uint64_t)end.tv_sec - (uint64_t)start.tv_sec;
    int64_t nsec_diff = (int64_t)end.tv_nsec - (int64_t)start.tv_nsec;
    if (nsec_diff < 0) {
        sec_diff -= 1U;
        nsec_diff += 1000000000LL;
    }

    uint64_t ns_part = (uint64_t)nsec_diff;
    if (sec_diff > (UINT64_MAX - ns_part) / 1000000000ULL) {
        return STATS_ERR_OVERFLOW;
    }

    *out_ns = sec_diff * 1000000000ULL + ns_part;
    return STATS_OK;
}

const char *stats_status_str(stats_status_t status) {
    switch (status) {
    case STATS_OK:
        return "ok";
    case STATS_ERR_NULL_ARG:
        return "null argument";
    case STATS_ERR_EMPTY:
        return "empty sample set";
    case STATS_ERR_ALIAS:
        return "samples and scratch must not alias";
    case STATS_ERR_INVALID_ARG:
        return "invalid argument";
    case STATS_ERR_OVERFLOW:
        return "integer overflow";
    }
    return "unknown status";
}

static int compare_u64(const void *lhs, const void *rhs) {
    uint64_t a = *(const uint64_t *)lhs;
    uint64_t b = *(const uint64_t *)rhs;
    /* Branching avoids subtraction overflow when comparing large 64-bit values. */
    if (a < b) {
        return -1;
    }
    if (a > b) {
        return 1;
    }
    return 0;
}

static uint64_t nearest_rank(const uint64_t *sorted, size_t count, size_t num, size_t den) {
    /* Split into quotient and remainder to compute ceil(count * num / den) without overflow. */
    size_t q = count / den;
    size_t r = count % den;
    size_t rank = q * num + (r * num + den - 1U) / den;
    return sorted[rank - 1U];
}

static int is_valid_timespec(struct timespec ts) {
    return ts.tv_sec >= 0 && ts.tv_nsec >= 0 && ts.tv_nsec < 1000000000L;
}
