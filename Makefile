SHELL := /bin/bash
.SHELLFLAGS := -eu -o pipefail -c
.DEFAULT_GOAL := help

CC := gcc
CFLAGS := -std=c11 -O2 -Wall -Wextra -Werror -Wpedantic -Wconversion -D_GNU_SOURCE -fstack-protector-strong -Ibench/src
SAN_CFLAGS := -std=c11 -O1 -g -fno-omit-frame-pointer -Wall -Wextra -Werror -Wpedantic -Wconversion -D_GNU_SOURCE -fsanitize=address,undefined -Ibench/src
LDFLAGS := -lpthread

BUILD_DIR := build
SRC_DIR := bench/src
TEST_DIR := bench/tests
SCRIPT_DIR := bench/scripts

C_FILES := $(wildcard $(SRC_DIR)/*.c $(SRC_DIR)/*.h $(TEST_DIR)/*.c)
SH_FILES := $(wildcard $(SCRIPT_DIR)/*.sh)
PY_FILES := $(wildcard $(SCRIPT_DIR)/*.py $(TEST_DIR)/*.py)
STATS_OBJ := $(BUILD_DIR)/stats.o
CONFIG_OBJ := $(BUILD_DIR)/config.o
RUNNER_OBJ := $(BUILD_DIR)/runner.o
WORKLOAD_BIN := $(BUILD_DIR)/workload
TEST_STATS_BIN := $(BUILD_DIR)/test_stats
TEST_CONFIG_BIN := $(BUILD_DIR)/test_config
SAN_TEST_STATS_BIN := $(BUILD_DIR)/test_stats_san
SAN_TEST_CONFIG_BIN := $(BUILD_DIR)/test_config_san
SAN_WORKLOAD_BIN := $(BUILD_DIR)/workload_san

.PHONY: help build fmt fmt-check lint test-unit test-sanitizers check prep bench plot clean \
	_check-c-tools _check-sh-tools _check-py-tools _check-bench-tools

help: ## Show available targets
	@awk 'BEGIN {FS = ":.*## "; printf "Usage: make <target>\n\nTargets:\n"} \
		/^[a-zA-Z0-9_-]+:.*## / {printf "  %-16s %s\n", $$1, $$2}' $(MAKEFILE_LIST)

_check-c-tools:
	@command -v $(CC) >/dev/null 2>&1 || { echo "ERROR: $(CC) not found" >&2; exit 1; }
	@command -v clang-format >/dev/null 2>&1 || { echo "ERROR: clang-format not found" >&2; exit 1; }

_check-sh-tools:
	@command -v shellcheck >/dev/null 2>&1 || { echo "ERROR: shellcheck not found" >&2; exit 1; }

_check-py-tools:
	@command -v python3 >/dev/null 2>&1 || { echo "ERROR: python3 not found" >&2; exit 1; }
	@python3 -c "import matplotlib" >/dev/null 2>&1 || \
		{ echo "ERROR: python3 matplotlib not found (install python3-matplotlib)" >&2; exit 1; }

_check-bench-tools:
	@for tool in bpftrace trace-cmd strace /usr/bin/time; do \
		command -v "$$tool" >/dev/null 2>&1 || { echo "ERROR: $$tool not found" >&2; exit 1; }; \
	done

$(STATS_OBJ): $(SRC_DIR)/stats.c $(SRC_DIR)/stats.h
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -c $(SRC_DIR)/stats.c -o $(STATS_OBJ)

$(CONFIG_OBJ): $(SRC_DIR)/config.c $(SRC_DIR)/config.h
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -c $(SRC_DIR)/config.c -o $(CONFIG_OBJ)

$(RUNNER_OBJ): $(SRC_DIR)/runner.c $(SRC_DIR)/runner.h $(SRC_DIR)/config.h $(SRC_DIR)/stats.h
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -c $(SRC_DIR)/runner.c -o $(RUNNER_OBJ)

$(WORKLOAD_BIN): $(SRC_DIR)/workload.c $(STATS_OBJ) $(CONFIG_OBJ) $(RUNNER_OBJ)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(SRC_DIR)/workload.c $(STATS_OBJ) $(CONFIG_OBJ) $(RUNNER_OBJ) -o $(WORKLOAD_BIN) $(LDFLAGS)

$(TEST_STATS_BIN): $(TEST_DIR)/test_stats.c $(STATS_OBJ)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(TEST_DIR)/test_stats.c $(STATS_OBJ) -o $(TEST_STATS_BIN)

$(TEST_CONFIG_BIN): $(TEST_DIR)/test_config.c $(CONFIG_OBJ)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(TEST_DIR)/test_config.c $(CONFIG_OBJ) -o $(TEST_CONFIG_BIN)

fmt: _check-c-tools ## Format C source and header files in place
	clang-format -i $(C_FILES)

fmt-check: _check-c-tools ## Verify C formatting without modifying files
	clang-format --dry-run --Werror $(C_FILES)

lint: fmt-check _check-c-tools _check-sh-tools _check-py-tools ## Run static checks on C, shell, and Python files
	$(CC) $(CFLAGS) -fsyntax-only $(SRC_DIR)/stats.c $(SRC_DIR)/config.c $(SRC_DIR)/runner.c $(SRC_DIR)/workload.c $(TEST_DIR)/test_stats.c $(TEST_DIR)/test_config.c
	shellcheck $(SH_FILES)
	python3 -m py_compile $(PY_FILES)

build: _check-c-tools $(WORKLOAD_BIN) ## Compile workload binary and object files

test-unit: _check-c-tools _check-py-tools $(TEST_STATS_BIN) $(TEST_CONFIG_BIN) ## Run unprivileged unit tests (Tier 1)
	./$(TEST_STATS_BIN)
	./$(TEST_CONFIG_BIN)
	python3 -m unittest discover -s $(TEST_DIR) -p "test_*.py" -v

test-sanitizers: _check-c-tools ## Run C tests and short workload under ASan and UBSan (Tier 2)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(SAN_CFLAGS) $(TEST_DIR)/test_stats.c $(SRC_DIR)/stats.c -o $(SAN_TEST_STATS_BIN)
	./$(SAN_TEST_STATS_BIN)
	$(CC) $(SAN_CFLAGS) $(TEST_DIR)/test_config.c $(SRC_DIR)/config.c -o $(SAN_TEST_CONFIG_BIN)
	./$(SAN_TEST_CONFIG_BIN)
	$(CC) $(SAN_CFLAGS) $(SRC_DIR)/workload.c $(SRC_DIR)/stats.c $(SRC_DIR)/config.c $(SRC_DIR)/runner.c -o $(SAN_WORKLOAD_BIN) $(LDFLAGS)
	./$(SAN_WORKLOAD_BIN) --mode mixed --syscalls 10000 --samples 50 --warmup 10 --period-us 200 --samples-out $(BUILD_DIR)/san_samples.csv --format json --verbose
	@rm -f $(BUILD_DIR)/san_samples.csv

bench: build _check-bench-tools ## Run full kernel tracing benchmark suite (requires sudo, Tier 3)
	sudo LC_ALL=C bash $(SCRIPT_DIR)/run_bench.sh

plot: _check-py-tools ## Generate comparison charts from bench/results CSVs
	python3 $(SCRIPT_DIR)/plot_results.py

check: fmt-check lint build test-unit ## Run all Tier 1 checks

prep: fmt check ## Format code and run all checks

clean: ## Remove build artifacts and Python caches
	@rm -rf $(BUILD_DIR) $(TEST_DIR)/__pycache__ $(SCRIPT_DIR)/__pycache__
