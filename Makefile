SHELL := /bin/bash
.SHELLFLAGS := -eu -o pipefail -c
.DEFAULT_GOAL := help

CC := gcc
CFLAGS := -std=c11 -O2 -Wall -Wextra -Werror -Wpedantic -Wconversion -D_GNU_SOURCE -fstack-protector-strong
BUILD_DIR := build
SRC_DIR := bench/src
TEST_DIR := bench/tests

C_FILES := $(wildcard $(SRC_DIR)/*.c $(SRC_DIR)/*.h $(TEST_DIR)/*.c)

.PHONY: help build fmt fmt-check lint test-unit check prep clean _check-c-tools

help: ## Show available targets
	@awk 'BEGIN {FS = ":.*## "; printf "Usage: make <target>\n\nTargets:\n"} \
		/^[a-zA-Z0-9_-]+:.*## / {printf "  %-12s %s\n", $$1, $$2}' $(MAKEFILE_LIST)

_check-c-tools:
	@command -v $(CC) >/dev/null 2>&1 || { echo "ERROR: $(CC) not found" >&2; exit 1; }
	@command -v clang-format >/dev/null 2>&1 || { echo "ERROR: clang-format not found" >&2; exit 1; }

$(BUILD_DIR):
	@mkdir -p $(BUILD_DIR)

fmt: _check-c-tools ## Format C source and header files in place
	@if [ -n "$(C_FILES)" ]; then \
		clang-format -i $(C_FILES); \
		echo "Formatted: $(C_FILES)"; \
	else \
		echo "fmt: no C files to format yet"; \
	fi

fmt-check: _check-c-tools ## Verify C formatting without modifying files
	@if [ -n "$(C_FILES)" ]; then \
		clang-format --dry-run --Werror $(C_FILES); \
	else \
		echo "fmt-check: no C files to check yet"; \
	fi

lint: fmt-check ## Run static checks for C codebase
	@if [ -z "$(C_FILES)" ]; then \
		echo "lint: no C files to lint yet"; \
	fi

build: _check-c-tools | $(BUILD_DIR) ## Compile C binaries (grows under demand)
	@echo "build: no C sources to compile yet"

test-unit: ## Run unprivileged unit tests (Tier 1)
	@echo "test-unit: no unit tests defined yet"

check: fmt-check lint build test-unit ## Run all Tier 1 checks

prep: fmt check ## Format code and run all checks

clean: ## Remove build artifacts
	@rm -rf $(BUILD_DIR)