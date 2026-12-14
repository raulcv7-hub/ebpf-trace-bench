#include "stats.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int g_failures = 0;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                        \
            ++g_failures;                                                                          \
            return;                                                                                \
        }                                                                                          \
    } while (0)

static void test_rejects_invalid_inputs(void) {
    uint64_t buf[2] = {10U, 20U};
    uint64_t scratch[2] = {0U, 0U};
    struct stats_summary out;

    CHECK(stats_compute(NULL, 2U, scratch, 100U, &out) == STATS_ERR_NULL_ARG);
    CHECK(stats_compute(buf, 2U, NULL, 100U, &out) == STATS_ERR_NULL_ARG);
    CHECK(stats_compute(buf, 2U, scratch, 100U, NULL) == STATS_ERR_NULL_ARG);
    CHECK(stats_compute(buf, 0U, scratch, 100U, &out) == STATS_ERR_EMPTY);
    CHECK(stats_compute(buf, 2U, buf, 100U, &out) == STATS_ERR_ALIAS);
    CHECK(strcmp(stats_status_str(STATS_OK), "ok") == 0);
}

static void test_single_sample_boundaries(void) {
    uint64_t sample[1] = {500U};
    uint64_t scratch[1] = {0U};
    struct stats_summary out;

    CHECK(stats_compute(sample, 1U, scratch, 500U, &out) == STATS_OK);
    CHECK(out.count == 1U);
    CHECK(out.min_ns == 500U);
    CHECK(out.p50_ns == 500U);
    CHECK(out.p95_ns == 500U);
    CHECK(out.p99_ns == 500U);
    CHECK(out.p999_ns == 500U);
    CHECK(out.max_ns == 500U);
    CHECK(out.deadline_misses == 0U);

    CHECK(stats_compute(sample, 1U, scratch, 499U, &out) == STATS_OK);
    CHECK(out.deadline_misses == 1U);
}

static void test_unsorted_percentiles_preserve_input(void) {
    const uint64_t input[10] = {900U, 100U, 500U, 200U, 800U, 300U, 700U, 400U, 600U, 1000U};
    uint64_t scratch[10];
    struct stats_summary out;

    CHECK(stats_compute(input, 10U, scratch, 750U, &out) == STATS_OK);
    CHECK(out.min_ns == 100U);
    CHECK(out.p50_ns == 500U);
    CHECK(out.p95_ns == 1000U);
    CHECK(out.p99_ns == 1000U);
    CHECK(out.p999_ns == 1000U);
    CHECK(out.max_ns == 1000U);
    CHECK(out.deadline_misses == 3U);

    CHECK(input[0] == 900U);
    CHECK(input[9] == 1000U);
}

static void test_thousand_samples_exact_p999(void) {
    uint64_t input[1000];
    uint64_t scratch[1000];
    struct stats_summary out;

    for (size_t i = 0; i < 1000U; ++i) {
        input[i] = (uint64_t)(1000U - i);
    }

    CHECK(stats_compute(input, 1000U, scratch, 995U, &out) == STATS_OK);
    CHECK(out.min_ns == 1U);
    CHECK(out.p50_ns == 500U);
    CHECK(out.p95_ns == 950U);
    CHECK(out.p99_ns == 990U);
    CHECK(out.p999_ns == 999U);
    CHECK(out.max_ns == 1000U);
    CHECK(out.deadline_misses == 5U);
}

static void test_large_u64_comparison_no_overflow(void) {
    const uint64_t input[3] = {UINT64_MAX, 0U, UINT64_MAX - 1U};
    uint64_t scratch[3];
    struct stats_summary out;

    CHECK(stats_compute(input, 3U, scratch, 100U, &out) == STATS_OK);
    CHECK(out.min_ns == 0U);
    CHECK(out.p50_ns == UINT64_MAX - 1U);
    CHECK(out.max_ns == UINT64_MAX);
    CHECK(out.deadline_misses == 2U);
}

static void test_timespec_diff_cases(void) {
    uint64_t diff = 0U;
    struct timespec t0 = {.tv_sec = 10, .tv_nsec = 900000000L};
    struct timespec t1 = {.tv_sec = 11, .tv_nsec = 100000000L};
    struct timespec bad_nsec = {.tv_sec = 1, .tv_nsec = 1000000000L};
    struct timespec neg_sec = {.tv_sec = -1, .tv_nsec = 0L};
    struct timespec huge_sec = {.tv_sec = (time_t)20000000000LL, .tv_nsec = 0L};

    CHECK(stats_timespec_diff_ns(t0, t1, &diff) == STATS_OK);
    CHECK(diff == 200000000ULL);

    CHECK(stats_timespec_diff_ns(t1, t0, &diff) == STATS_OK);
    CHECK(diff == 0U);

    CHECK(stats_timespec_diff_ns(t0, t1, NULL) == STATS_ERR_NULL_ARG);
    CHECK(stats_timespec_diff_ns(t0, bad_nsec, &diff) == STATS_ERR_INVALID_ARG);
    CHECK(stats_timespec_diff_ns(neg_sec, t1, &diff) == STATS_ERR_INVALID_ARG);
    CHECK(stats_timespec_diff_ns(t0, huge_sec, &diff) == STATS_ERR_OVERFLOW);
}

int main(void) {
    test_rejects_invalid_inputs();
    test_single_sample_boundaries();
    test_unsorted_percentiles_preserve_input();
    test_thousand_samples_exact_p999();
    test_large_u64_comparison_no_overflow();
    test_timespec_diff_cases();

    if (g_failures != 0) {
        fprintf(stderr, "test_stats: %d test(s) failed\n", g_failures);
        return EXIT_FAILURE;
    }

    printf("test_stats: all 6 tests passed\n");
    return EXIT_SUCCESS;
}
