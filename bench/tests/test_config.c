#include "config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures = 0;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                        \
            ++g_failures;                                                                          \
            return;                                                                                \
        }                                                                                          \
    } while (0)

static void test_defaults_on_empty_cli(void) {
    char *argv[] = {"workload"};
    struct workload_config cfg;
    char err[128];

    CHECK(config_parse(1, argv, &cfg, err, sizeof(err)) == CONFIG_PARSE_OK);
    CHECK(cfg.mode == WORKLOAD_MODE_PERIODIC);
    CHECK(cfg.syscalls == WORKLOAD_DEFAULT_SYSCALLS);
    CHECK(cfg.samples == WORKLOAD_DEFAULT_SAMPLES);
    CHECK(cfg.warmup == WORKLOAD_DEFAULT_WARMUP);
    CHECK(cfg.period_us == WORKLOAD_DEFAULT_PERIOD_US);
    CHECK(cfg.deadline_us == WORKLOAD_DEFAULT_DEADLINE_US);
    CHECK(cfg.cpu == WORKLOAD_CPU_UNPINNED);
    CHECK(cfg.worker_cpu == WORKLOAD_CPU_UNPINNED);
    CHECK(cfg.rt_prio == 0);
    CHECK(!cfg.strict_rt);
    CHECK(!cfg.wait_start);
    CHECK(cfg.samples_out_path == NULL);
    CHECK(cfg.format == OUTPUT_FORMAT_CSV);
    CHECK(!cfg.no_header);
    CHECK(!cfg.verbose);
    CHECK(strcmp(config_mode_str(cfg.mode), "periodic") == 0);
    CHECK(strcmp(config_format_str(cfg.format), "csv") == 0);
}

static void test_help_and_version_short_circuit(void) {
    char *argv_help[] = {"workload", "--mode", "mixed", "-h"};
    char *argv_ver[] = {"workload", "--version"};
    struct workload_config cfg;
    char err[128];

    CHECK(config_parse(4, argv_help, &cfg, err, sizeof(err)) == CONFIG_PARSE_HELP);
    CHECK(config_parse(2, argv_ver, &cfg, err, sizeof(err)) == CONFIG_PARSE_VERSION);
}

static void test_valid_full_overrides(void) {
    char *argv[] = {"workload",
                    "--mode",
                    "mixed",
                    "--syscalls",
                    "10000",
                    "--samples",
                    "50",
                    "--warmup",
                    "10",
                    "--period-us",
                    "250",
                    "--deadline-us",
                    "75",
                    "--cpu",
                    "0",
                    "--worker-cpu",
                    "2",
                    "--rt",
                    "50",
                    "--strict-rt",
                    "--wait-start",
                    "--samples-out",
                    "out.csv",
                    "--format",
                    "json",
                    "--no-header",
                    "-v"};
    int argc = (int)(sizeof(argv) / sizeof(argv[0]));
    struct workload_config cfg;
    char err[128];

    CHECK(config_parse(argc, argv, &cfg, err, sizeof(err)) == CONFIG_PARSE_OK);
    CHECK(cfg.mode == WORKLOAD_MODE_MIXED);
    CHECK(cfg.syscalls == 10000U);
    CHECK(cfg.samples == 50U);
    CHECK(cfg.warmup == 10U);
    CHECK(cfg.period_us == 250U);
    CHECK(cfg.deadline_us == 75U);
    CHECK(cfg.cpu == 0);
    CHECK(cfg.worker_cpu == 2);
    CHECK(cfg.rt_prio == 50);
    CHECK(cfg.strict_rt);
    CHECK(cfg.wait_start);
    CHECK(cfg.samples_out_path != NULL && strcmp(cfg.samples_out_path, "out.csv") == 0);
    CHECK(cfg.format == OUTPUT_FORMAT_JSON);
    CHECK(cfg.no_header);
    CHECK(cfg.verbose);
}

static void test_rejects_bad_numbers_and_bounds(void) {
    struct workload_config cfg;
    char err[128];

    char *neg_sys[] = {"workload", "--syscalls", "-5"};
    char *suffix_samp[] = {"workload", "--samples", "100ms"};
    char *zero_samp[] = {"workload", "--samples", "0"};
    char *low_period[] = {"workload", "--period-us", "9"};
    char *high_rt[] = {"workload", "--rt", "100"};
    char *bad_cpu[] = {"workload", "--cpu", "-2"};
    char *huge_sys[] = {"workload", "--syscalls", "999999999999999999999999"};
    char *strict_no_rt[] = {"workload", "--strict-rt"};

    CHECK(config_parse(3, neg_sys, &cfg, err, sizeof(err)) == CONFIG_PARSE_ERROR);
    CHECK(config_parse(3, suffix_samp, &cfg, err, sizeof(err)) == CONFIG_PARSE_ERROR);
    CHECK(config_parse(3, zero_samp, &cfg, err, sizeof(err)) == CONFIG_PARSE_ERROR);
    CHECK(config_parse(3, low_period, &cfg, err, sizeof(err)) == CONFIG_PARSE_ERROR);
    CHECK(config_parse(3, high_rt, &cfg, err, sizeof(err)) == CONFIG_PARSE_ERROR);
    CHECK(config_parse(3, bad_cpu, &cfg, err, sizeof(err)) == CONFIG_PARSE_ERROR);
    CHECK(config_parse(3, huge_sys, &cfg, err, sizeof(err)) == CONFIG_PARSE_ERROR);
    CHECK(config_parse(2, strict_no_rt, &cfg, err, sizeof(err)) == CONFIG_PARSE_ERROR);
}

static void test_rejects_unknown_missing_and_invalid_enums(void) {
    struct workload_config cfg;
    char err[128];

    char *missing_val[] = {"workload", "--mode"};
    char *bad_mode[] = {"workload", "--mode", "fast"};
    char *bad_fmt[] = {"workload", "--format", "xml"};
    char *empty_out[] = {"workload", "--samples-out", ""};
    char *unknown_opt[] = {"workload", "--bogus"};
    char *positional[] = {"workload", "extra"};

    CHECK(config_parse(2, missing_val, &cfg, err, sizeof(err)) == CONFIG_PARSE_ERROR);
    CHECK(err[0] != '\0');
    CHECK(config_parse(3, bad_mode, &cfg, err, sizeof(err)) == CONFIG_PARSE_ERROR);
    CHECK(config_parse(3, bad_fmt, &cfg, err, sizeof(err)) == CONFIG_PARSE_ERROR);
    CHECK(config_parse(3, empty_out, &cfg, err, sizeof(err)) == CONFIG_PARSE_ERROR);
    CHECK(config_parse(2, unknown_opt, &cfg, err, sizeof(err)) == CONFIG_PARSE_ERROR);
    CHECK(config_parse(2, positional, &cfg, err, sizeof(err)) == CONFIG_PARSE_ERROR);
    CHECK(config_parse(1, NULL, &cfg, err, sizeof(err)) == CONFIG_PARSE_ERROR);
}

int main(void) {
    test_defaults_on_empty_cli();
    test_help_and_version_short_circuit();
    test_valid_full_overrides();
    test_rejects_bad_numbers_and_bounds();
    test_rejects_unknown_missing_and_invalid_enums();

    if (g_failures != 0) {
        fprintf(stderr, "test_config: %d test(s) failed\n", g_failures);
        return EXIT_FAILURE;
    }

    printf("test_config: all 5 tests passed\n");
    return EXIT_SUCCESS;
}
