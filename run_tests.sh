#!/bin/bash

# SPDX-License-Identifier: MIT
# Copyright (c) 2025 archive_r Team
# archive_r Test Runner Script
# Usage: ./run_tests.sh [--all] [--perf-archive <path>]

echo "DEBUG: run_tests.sh started"

set -e
set -o pipefail

detect_timeout_cmd() {
    if command -v timeout >/dev/null 2>&1; then
        echo "timeout"
    elif command -v gtimeout >/dev/null 2>&1; then
        echo "gtimeout"
    else
        echo ""
    fi
}

# Helper to find executable (Unix or Windows/MSVC)
find_executable() {
    local name="$1"
    if [ -x "$BUILD_DIR/$name.exe" ]; then
        echo "$BUILD_DIR/$name.exe"
    elif [ -x "$BUILD_DIR/core/$name.exe" ]; then
        echo "$BUILD_DIR/core/$name.exe"
    elif [ -x "$BUILD_DIR/Release/$name.exe" ]; then
        echo "$BUILD_DIR/Release/$name.exe"
    elif [ -x "$BUILD_DIR/core/Release/$name.exe" ]; then
        echo "$BUILD_DIR/core/Release/$name.exe"
    elif [ -x "$BUILD_DIR/$name" ]; then
        echo "$BUILD_DIR/$name"
    elif [ -f "$BUILD_DIR/$name.exe" ]; then
        echo "$BUILD_DIR/$name.exe"
    elif [ -f "$BUILD_DIR/core/$name.exe" ]; then
        echo "$BUILD_DIR/core/$name.exe"
    elif [ -f "$BUILD_DIR/Release/$name.exe" ]; then
        echo "$BUILD_DIR/Release/$name.exe"
    elif [ -f "$BUILD_DIR/core/Release/$name.exe" ]; then
        echo "$BUILD_DIR/core/Release/$name.exe"
    elif [ -f "$BUILD_DIR/$name" ]; then
        echo "$BUILD_DIR/$name"
    else
        echo ""
    fi
}

# === Configuration ===
ROOT_DIR="$(cd "$(dirname "$0")" && pwd)"
cd "$ROOT_DIR" || exit 1
BUILD_DIR="$ROOT_DIR/build"
TEST_DATA_DIR="$ROOT_DIR/test_data"
EXECUTABLE=$(find_executable "find_and_traverse")
if [ -z "$EXECUTABLE" ]; then
    EXECUTABLE="$BUILD_DIR/find_and_traverse" # Fallback for error message
fi
echo "Using test executable: $EXECUTABLE"
TIMEOUT=20
ALL_TESTS=0
WRAPPER_TIMEOUT_DEFAULT=600
WRAPPER_TIMEOUT="${RUN_TESTS_WRAPPER_TIMEOUT:-$WRAPPER_TIMEOUT_DEFAULT}"
ORIGINAL_ARGS=("$@")
PERF_RAW_AVG=""
PERF_TRAVERSER_AVG=""
PERF_RATIO=""
PERF_ARCHIVE_PATH="$TEST_DATA_DIR/test_perf.zip"
# Color codes
RED='\033[0;31m'
GREEN='\033[0;32m'
BLUE='\033[0;34m'
CYAN='\033[0;36m'
NC='\033[0m'

# === Argument Parsing ===
print_usage() {
    cat <<USAGE
Usage: ./run_tests.sh [--all] [--perf-archive <path>]
Options:
  --all                  Run core, Ruby and Python tests and report all test items.
  --perf-archive <path>  Use the specified archive for performance_compare test.
                         Relative paths are resolved against the repository root.
  --wrapper-timeout <s>  Override global timeout (seconds). Use 0 to disable.
USAGE
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --all) ALL_TESTS=1 ;;
        --perf-archive)
            shift
            if [[ -z "$1" ]]; then
                echo "Error: --perf-archive requires a path" >&2
                exit 1
            fi
            if [[ "$1" = /* ]]; then
                PERF_ARCHIVE_PATH="$1"
            else
                PERF_ARCHIVE_PATH="$ROOT_DIR/$1"
            fi
            ;;
        --wrapper-timeout)
            shift
            if [[ -z "$1" ]]; then
                echo "Error: --wrapper-timeout requires seconds" >&2
                exit 1
            fi
            WRAPPER_TIMEOUT="$1"
            ;;
        -h|--help)
            print_usage
            exit 0
            ;;
        *)
            echo "Warning: Unknown argument '$1'" >&2
            ;;
    esac
    shift
done

validate_wrapper_timeout() {
    local value="$1"
    if [[ -z "$value" ]]; then
        echo "Error: wrapper timeout value is empty" >&2
        exit 1
    fi
    if ! [[ "$value" =~ ^[0-9]+$ ]]; then
        echo "Error: wrapper timeout must be a non-negative integer" >&2
        exit 1
    fi
}

validate_wrapper_timeout "$WRAPPER_TIMEOUT"

if [[ -z "$RUN_TESTS_TIMEOUT_ACTIVE" ]] && [[ "$WRAPPER_TIMEOUT" -gt 0 ]]; then
    TIMEOUT_CMD_GLOBAL=$(detect_timeout_cmd)
    if [ -n "$TIMEOUT_CMD_GLOBAL" ]; then
        export RUN_TESTS_TIMEOUT_ACTIVE=1
        export RUN_TESTS_WRAPPER_TIMEOUT="$WRAPPER_TIMEOUT"
        exec "$TIMEOUT_CMD_GLOBAL" "$WRAPPER_TIMEOUT" "$ROOT_DIR/run_tests.sh" "${ORIGINAL_ARGS[@]}"
    else
        echo "Warning: 'timeout' command not found; continuing without global timeout" >&2
    fi
fi

export RUN_TESTS_TIMEOUT_ACTIVE=1

LOG_DIR="$BUILD_DIR/logs"
mkdir -p "$LOG_DIR"
CORE_LOG="$LOG_DIR/core-items.log"
: > "$CORE_LOG"
groups=(core)
report_options=(--partial)
if [ "$ALL_TESTS" -eq 1 ]; then
    groups+=(ruby python)
    report_options=()
    : > "$LOG_DIR/ruby-items.log"
    : > "$LOG_DIR/python-items.log"
    : > "$LOG_DIR/test-items.csv"
else
    : > "$LOG_DIR/core-items.csv"
fi
PYTHON=python3
if ! command -v python3 >/dev/null 2>&1; then
    PYTHON=python
fi

# === Test Counters ===
TESTS_RUN=0
TESTS_PASSED=0
TESTS_FAILED=0
TESTS_MISSING=0

# === Utility Functions ===

TIMEOUT_CMD=$(detect_timeout_cmd)

run_with_timeout_cmd() {
    local duration="$1"
    shift
    if [ -n "$TIMEOUT_CMD" ]; then
        "$TIMEOUT_CMD" "$duration" "$@"
    else
        "$@"
    fi
}

run_core_suite() {
    local suite="$1" status=0
    shift
    ARCHIVE_R_CASE_LOG=build/logs/core-items.log ARCHIVE_R_CASE_SUITE="$suite" run_with_timeout_cmd "$@" || status=$?
    printf 'exit\t%s\t%s\n' "$suite" "$status" >> "$CORE_LOG"
    return "$status"
}

log_info() {
    echo -e "${BLUE}▶${NC} $1"
}

log_success() {
    echo -e "${GREEN}✓${NC} $1"
}

log_error() {
    echo -e "${RED}✗${NC} $1"
}

log_test_header() {
    echo ""
    echo -e "${CYAN}========================================${NC}"
    echo -e "${CYAN}  TEST: $1${NC}"
    echo -e "${CYAN}========================================${NC}"
}

# === Test Function ===
run_test() {
    local test_file="$1"
    local test_name
    test_name=$(basename "$test_file" .tar.gz)

    log_test_header "$test_name"

    if [ ! -f "$EXECUTABLE" ]; then
        log_error "Test NOT RUN: missing $EXECUTABLE"
        TESTS_MISSING=$((TESTS_MISSING + 1))
        return 1
    fi
    TESTS_RUN=$((TESTS_RUN + 1))

    if [ ! -f "$test_file" ]; then
        log_error "Test file not found: $test_file"
        TESTS_FAILED=$((TESTS_FAILED + 1))
        return 1
    fi
    
    log_info "Running: $EXECUTABLE \"$test_file\""
    
    if run_with_timeout_cmd "$TIMEOUT" "$EXECUTABLE" "$test_file"; then
        printf 'passed\tsample\t%s\n' "$(basename "$test_file")" >> "$CORE_LOG"
        log_success "Test PASSED: $test_name"
        TESTS_PASSED=$((TESTS_PASSED + 1))
        return 0
    else
        local exit_code=$?
        printf 'failed\tsample\t%s\n' "$(basename "$test_file")" >> "$CORE_LOG"
        if [ $exit_code -eq 124 ]; then
            log_error "Test TIMEOUT: $test_name (exceeded ${TIMEOUT}s)"
        else
            log_error "Test FAILED: $test_name (exit code: $exit_code)"
        fi
        TESTS_FAILED=$((TESTS_FAILED + 1))
        return 1
    fi
}

# === Main Test Execution ===
if [ ! -d "$TEST_DATA_DIR" ]; then
    log_error "Test data directory not found: $TEST_DATA_DIR"
    "$PYTHON" test/report_items.py "${report_options[@]}" "${groups[@]}" || true
    exit 1
fi
log_info "archive_r Test Runner Starting..."
log_info "Executable: $EXECUTABLE"
log_info "Test Data:  $TEST_DATA_DIR"
echo ""

# Phase 1 Tests (Archive traversal)
run_test "$TEST_DATA_DIR/multi_volume_test.tar.gz" || true
run_test "$TEST_DATA_DIR/nested_with_multi_volume.tar.gz" || true
run_test "$TEST_DATA_DIR/deeply_nested.tar.gz" || true
run_test "$TEST_DATA_DIR/deeply_nested_multi_volume.tar.gz" || true
run_test "$TEST_DATA_DIR/stress_test_ultimate.tar.gz" || true

# A missing executable is a configuration error, not a successful test.
run_suite() {
    local target="$1" duration="$2" name="${1#test_}" exe
    shift 2
    case "$target" in
        test_directory_container) name=directory_container_basic ;;
        test_directory_navigation) name=directory_navigation_state ;;
    esac
    log_test_header "$name"
    exe=$(find_executable "$target")
    if [ -z "$exe" ]; then
        log_error "Test NOT RUN: missing $target"
        TESTS_MISSING=$((TESTS_MISSING + 1))
        return
    fi

    TESTS_RUN=$((TESTS_RUN + 1))
    if run_core_suite "$target" "$duration" "$exe" "$@"; then
        log_success "Test PASSED: $name"
        TESTS_PASSED=$((TESTS_PASSED + 1))
    else
        log_error "Test FAILED: $name (exit code: $?)"
        TESTS_FAILED=$((TESTS_FAILED + 1))
    fi
}

run_suite test_simple_count "$TIMEOUT" "$TEST_DATA_DIR/deeply_nested.tar.gz"
run_suite test_iterator "$TIMEOUT" "$TEST_DATA_DIR/deeply_nested.tar.gz"
run_suite test_descent "$TIMEOUT" "$TEST_DATA_DIR/deeply_nested.tar.gz"
run_suite test_skip_descent "$TIMEOUT" "$TEST_DATA_DIR/deeply_nested.tar.gz"
run_suite test_entry_read "$TIMEOUT"
run_suite test_nested_root_acceptance "$TIMEOUT" "$TEST_DATA_DIR/deeply_nested.tar.gz"
run_suite test_error_handling_step0 "$TIMEOUT"
run_suite test_custom_root_stream "$TIMEOUT"
run_suite test_threaded_traverser "$TIMEOUT"
run_suite test_multi_volume_functionality "$TIMEOUT" "$TEST_DATA_DIR/multi_volume_test.tar.gz"
run_suite test_multi_volume_ordering "$TIMEOUT"
run_suite test_multi_volume_traversal_regression "$TIMEOUT"
run_suite test_multi_volume_entry_persistence "$TIMEOUT"
run_suite test_root_file_multi_volume "$TIMEOUT"
run_suite test_multi_volume_input "$TIMEOUT" "$TEST_DATA_DIR/test_input.tar.gz.part00"
run_suite test_multi_volume_iterator "$TIMEOUT" "$TEST_DATA_DIR/multi_volume_test.tar.gz"
run_suite test_multi_volume_debug "$TIMEOUT" "$TEST_DATA_DIR/test_input.tar.gz.part00"
run_suite test_multi_volume_retry "$TIMEOUT"
run_suite test_data_source_reader_read "$TIMEOUT"
run_suite test_stress_ultimate_verification 60 "$TEST_DATA_DIR/stress_test_ultimate.tar.gz"
run_suite test_stress_multi_volume_source 60 "$TEST_DATA_DIR/stress_test_ultimate.tar.gz.part001"
run_suite test_metadata_options "$TIMEOUT" "$TEST_DATA_DIR/deeply_nested.tar.gz" "$TEST_DATA_DIR/no_uid.zip"
run_suite test_metadata_filesystem "$TIMEOUT" "$TEST_DATA_DIR/directory_test"
run_suite test_traverser_invalid_args "$TIMEOUT"
run_suite test_path_hierarchy_utils "$TIMEOUT"
run_suite test_data_stream_defaults "$TIMEOUT"
run_suite test_multi_volume_stream_base_defaults "$TIMEOUT"
run_suite test_system_file_stream_io "$TIMEOUT"
run_suite test_simple_profiler "$TIMEOUT"
run_suite test_archive_metadata_keys "$TIMEOUT" "$TEST_DATA_DIR/no_uid.zip"
run_suite test_archive_type_error_paths "$TIMEOUT"
run_suite test_archive_current_entry_metadata "$TIMEOUT"
run_suite test_archive_stack_cursor "$TIMEOUT"
run_suite test_find_and_traverse "$TIMEOUT"
run_suite test_entry_impl_copy_and_faults "$TIMEOUT"
run_suite test_oom_operator_new "$TIMEOUT"
run_suite test_traverser_iterator_semantics "$TIMEOUT"
run_suite test_traverser_pending_multi_volume_fault "$TIMEOUT"
run_suite test_orchestrator_multivolume_skip_to_eof "$TIMEOUT"
run_suite test_traverser_unsupported_format "$TIMEOUT"
run_suite test_traverser_format_samples "$TIMEOUT"
run_suite test_archive_entry_metadata_branches "$TIMEOUT"
run_suite test_system_file_stream_metadata "$TIMEOUT"
run_suite test_entry_fault_paths "$TIMEOUT"
run_suite test_entry_name_and_copy "$TIMEOUT"
run_suite test_error_utilities_and_orchestrator_paths "$TIMEOUT"
run_suite test_directory_container "$TIMEOUT" "$TEST_DATA_DIR/directory_test"
run_suite test_directory_navigation "$TIMEOUT" "$TEST_DATA_DIR/directory_test"
run_suite test_multi_root_traversal "$TIMEOUT" "$TEST_DATA_DIR/deeply_nested.tar.gz" "$TEST_DATA_DIR/directory_test"

log_info "Running performance comparison archive: $PERF_ARCHIVE_PATH"
TEST_EXE=$(find_executable "test_performance_compare")
if [ -n "$TEST_EXE" ]; then
    log_test_header "performance_compare"
    TESTS_RUN=$((TESTS_RUN + 1))
    if [ ! -f "$PERF_ARCHIVE_PATH" ]; then
        log_error "Performance archive not found: $PERF_ARCHIVE_PATH"
        TESTS_FAILED=$((TESTS_FAILED + 1))
        echo ""
    else
        perf_tmp="$(mktemp)"
        if run_core_suite test_performance_compare "$TIMEOUT" "$TEST_EXE" "$PERF_ARCHIVE_PATH" | tee "$perf_tmp"; then
            log_success "Test PASSED: performance_compare"
            TESTS_PASSED=$((TESTS_PASSED + 1))
            raw_avg=$(sed -n 's/.*libarchive (raw) avg: \([0-9.]*\) s/\1/p' "$perf_tmp" | tail -n 1)
            traverser_avg=$(sed -n 's/.*archive_r Traverser avg: \([0-9.]*\) s/\1/p' "$perf_tmp" | tail -n 1)
            if [ -n "$raw_avg" ] && [ -n "$traverser_avg" ]; then
                log_info "performance_compare summary → libarchive=${raw_avg}s, archive_r=${traverser_avg}s"
                PERF_RAW_AVG="$raw_avg"
                PERF_TRAVERSER_AVG="$traverser_avg"
                PERF_RATIO=$(awk -v traverser="$traverser_avg" -v raw="$raw_avg" 'BEGIN { if (raw > 0) printf "%.3f", traverser / raw }')
                if [ -n "$PERF_RATIO" ]; then
                    log_info "performance_compare ratio → archive_r/libarchive=${PERF_RATIO}x"
                fi
            fi
        else
            log_error "Test FAILED: performance_compare"
            TESTS_FAILED=$((TESTS_FAILED + 1))
        fi
        rm -f "$perf_tmp"
    fi
    echo ""
else
    log_error "Test NOT RUN: missing test_performance_compare"
    TESTS_MISSING=$((TESTS_MISSING + 1))
fi

# The default remains core-only. A full run uses freshly produced logs,
# never a wheel or gem log left over from another invocation.
report_status=0
"$PYTHON" -B test/test_report_items.py || report_status=1
if [ "$ALL_TESTS" -eq 1 ]; then
    ./bindings/ruby/run_binding_tests.sh || report_status=1
    ./bindings/python/run_binding_tests.sh || report_status=1
fi
"$PYTHON" test/report_items.py "${report_options[@]}" "${groups[@]}" || report_status=1

# === Summary ===
echo ""
echo -e "${CYAN}========================================${NC}"
echo -e "${CYAN}  CORE EXECUTION SUMMARY${NC}"
echo -e "${CYAN}========================================${NC}"
echo "Planned execution units: $((TESTS_RUN + TESTS_MISSING))"
echo "Not run (missing executable): $TESTS_MISSING"
echo -e "Total:  $TESTS_RUN"
echo -e "${GREEN}Passed: $TESTS_PASSED${NC}"
echo -e "${RED}Failed: $TESTS_FAILED${NC}"
echo ""

if [ -n "$PERF_RATIO" ]; then
    echo -e "Performance ratio (archive_r/libarchive): ${PERF_RATIO}x"
fi

if [ "$report_status" -eq 0 ] && [ $TESTS_FAILED -eq 0 ] && [ $TESTS_MISSING -eq 0 ]; then
    log_success "All tests passed!"
    exit 0
else
    log_error "Some tests failed or did not run"
    exit 1
fi
