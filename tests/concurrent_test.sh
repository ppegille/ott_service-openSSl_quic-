#!/bin/bash
# ============================================================================
# HOFLIX - Concurrent Access Test Script
# Version: 1.2
# Description: Tests simultaneous user connections for video streaming
# Changes: v1.2 - Added curl timeout (prevent CI/CD hangs)
# ============================================================================

# NOTE: Do NOT use 'set -e' in test scripts - tests may fail and we need to continue

# Configuration
BASE_URL="${BASE_URL:-https://localhost}"
QUIC_URL="${QUIC_URL:-https://localhost:8443}"
NUM_USERS="${NUM_USERS:-2}"
TEST_DURATION="${TEST_DURATION:-30}"
LOG_DIR="./test_logs"
# --connect-timeout: max time for connection, --max-time: total max time
CURL_OPTS="--insecure --silent --connect-timeout 10 --max-time 30"

# Colors for output
RED='\033[0;31m'
GREEN='\033[0;32m'
YELLOW='\033[1;33m'
NC='\033[0m' # No Color

# Test users (must exist in database)
declare -a USERS=("testuser:password123" "admin:admin1234")

# ============================================================================
# Helper Functions
# ============================================================================

log_info() {
    echo -e "${GREEN}[INFO]${NC} $1"
}

log_warn() {
    echo -e "${YELLOW}[WARN]${NC} $1"
}

log_error() {
    echo -e "${RED}[ERROR]${NC} $1"
}

cleanup() {
    log_info "Cleaning up test sessions..."
    # Kill any background processes (compatible with both Linux and macOS)
    local pids=$(jobs -p 2>/dev/null)
    if [ -n "$pids" ]; then
        echo "$pids" | xargs kill 2>/dev/null || true
    fi
    # Remove temporary files
    rm -f /tmp/hoflix_test_* 2>/dev/null || true
}

trap cleanup EXIT

# ============================================================================
# Test Functions
# ============================================================================

# Test 1: Login Test
test_login() {
    local username=$1
    local password=$2
    local user_id=$3

    log_info "Testing login for user: $username"

    local response=$(curl $CURL_OPTS -X POST "$BASE_URL/api/login" \
        -H "Content-Type: application/json" \
        -d "{\"username\":\"$username\",\"password\":\"$password\"}" \
        -c "/tmp/hoflix_test_cookies_$user_id" \
        -w "\n%{http_code}")

    local http_code=$(echo "$response" | tail -n1)
    local body=$(echo "$response" | head -n-1)

    if [ "$http_code" = "200" ]; then
        log_info "Login successful for $username (HTTP $http_code)"
        return 0
    else
        log_error "Login failed for $username (HTTP $http_code): $body"
        return 1
    fi
}

# Test 2: Video List Test
test_video_list() {
    local user_id=$1

    log_info "Testing video list for user $user_id"

    local response=$(curl $CURL_OPTS -X GET "$BASE_URL/api/videos" \
        -b "/tmp/hoflix_test_cookies_$user_id" \
        -w "\n%{http_code}")

    local http_code=$(echo "$response" | tail -n1)
    local body=$(echo "$response" | head -n-1)

    if [ "$http_code" = "200" ]; then
        local video_count=$(echo "$body" | grep -o '"id"' | wc -l)
        log_info "Video list retrieved: $video_count videos found"
        return 0
    else
        log_error "Video list failed (HTTP $http_code)"
        return 1
    fi
}

# Test 3: Concurrent API Access
test_concurrent_api() {
    local num_users=$1

    log_info "Testing concurrent API access with $num_users users"

    # Start concurrent requests
    for i in $(seq 1 $num_users); do
        (
            curl $CURL_OPTS -X GET "$BASE_URL/api/videos" \
                -b "/tmp/hoflix_test_cookies_$i" \
                -o "/tmp/hoflix_test_result_$i" \
                -w "%{http_code}" > "/tmp/hoflix_test_status_$i"
        ) &
    done

    # Wait for all requests to complete
    wait

    # Check results
    local success_count=0
    for i in $(seq 1 $num_users); do
        local status=$(cat "/tmp/hoflix_test_status_$i" 2>/dev/null || echo "000")
        if [ "$status" = "200" ]; then
            success_count=$((success_count + 1))
        fi
    done

    if [ $success_count -eq $num_users ]; then
        log_info "Concurrent API test PASSED: $success_count/$num_users requests succeeded"
        return 0
    else
        log_error "Concurrent API test FAILED: $success_count/$num_users requests succeeded"
        return 1
    fi
}

# Test 4: Session Persistence
test_session_persistence() {
    local user_id=$1

    log_info "Testing session persistence for user $user_id"

    # Make multiple requests with same session
    for i in {1..3}; do
        local response=$(curl $CURL_OPTS -X GET "$BASE_URL/api/videos" \
            -b "/tmp/hoflix_test_cookies_$user_id" \
            -w "%{http_code}")

        local http_code=$(echo "$response" | tail -n1)

        if [ "$http_code" != "200" ]; then
            log_error "Session lost after $i requests"
            return 1
        fi

        sleep 1
    done

    log_info "Session persistence test PASSED"
    return 0
}

# Test 5: Watch History Update
test_watch_history() {
    local user_id=$1
    local video_id="${2:-1}"
    local position="${3:-120}"

    log_info "Testing watch history update for user $user_id, video $video_id"

    local response=$(curl $CURL_OPTS -X POST "$BASE_URL/api/history/$video_id" \
        -H "Content-Type: application/json" \
        -b "/tmp/hoflix_test_cookies_$user_id" \
        -d "{\"position\":$position,\"duration\":3600}" \
        -w "\n%{http_code}")

    local http_code=$(echo "$response" | tail -n1)

    if [ "$http_code" = "200" ]; then
        log_info "Watch history update PASSED"
        return 0
    else
        log_error "Watch history update FAILED (HTTP $http_code)"
        return 1
    fi
}

# Test 6: Recommendations API
test_recommendations() {
    local user_id=$1

    log_info "Testing recommendations API for user $user_id"

    local response=$(curl $CURL_OPTS -X GET "$BASE_URL/api/recommendations" \
        -b "/tmp/hoflix_test_cookies_$user_id" \
        -w "\n%{http_code}")

    local http_code=$(echo "$response" | tail -n1)

    if [ "$http_code" = "200" ]; then
        log_info "Recommendations test PASSED"
        return 0
    else
        log_error "Recommendations test FAILED (HTTP $http_code)"
        return 1
    fi
}

# Test 7: Logout
test_logout() {
    local user_id=$1

    log_info "Testing logout for user $user_id"

    local response=$(curl $CURL_OPTS -X POST "$BASE_URL/api/logout" \
        -b "/tmp/hoflix_test_cookies_$user_id" \
        -c "/tmp/hoflix_test_cookies_$user_id" \
        -w "\n%{http_code}")

    local http_code=$(echo "$response" | tail -n1)

    if [ "$http_code" = "200" ]; then
        log_info "Logout PASSED"
        return 0
    else
        log_error "Logout FAILED (HTTP $http_code)"
        return 1
    fi
}

# ============================================================================
# Main Test Suite
# ============================================================================

run_full_test_suite() {
    log_info "=========================================="
    log_info "HOFLIX Concurrent Access Test Suite"
    log_info "=========================================="
    log_info "Base URL: $BASE_URL"
    log_info "QUIC URL: $QUIC_URL"
    log_info "Number of users: $NUM_USERS"
    log_info ""

    mkdir -p "$LOG_DIR"

    local total_tests=0
    local passed_tests=0
    local failed_tests=0

    # Phase 1: Login all users
    log_info "--- Phase 1: User Authentication ---"
    for i in $(seq 1 $NUM_USERS); do
        if [ $i -le ${#USERS[@]} ]; then
            IFS=':' read -r username password <<< "${USERS[$((i-1))]}"
        else
            username="testuser"
            password="password123"
        fi

        ((total_tests++))
        if test_login "$username" "$password" "$i"; then
            ((passed_tests++))
        else
            ((failed_tests++))
        fi
    done
    echo ""

    # Phase 2: Individual API Tests
    log_info "--- Phase 2: Individual API Tests ---"
    for i in $(seq 1 $NUM_USERS); do
        ((total_tests++))
        if test_video_list "$i"; then
            ((passed_tests++))
        else
            ((failed_tests++))
        fi
    done
    echo ""

    # Phase 3: Concurrent Access Test
    log_info "--- Phase 3: Concurrent Access ---"
    ((total_tests++))
    if test_concurrent_api $NUM_USERS; then
        ((passed_tests++))
    else
        ((failed_tests++))
    fi
    echo ""

    # Phase 4: Session Persistence
    log_info "--- Phase 4: Session Persistence ---"
    ((total_tests++))
    if test_session_persistence 1; then
        ((passed_tests++))
    else
        ((failed_tests++))
    fi
    echo ""

    # Phase 5: Watch History
    log_info "--- Phase 5: Watch History ---"
    for i in $(seq 1 $NUM_USERS); do
        ((total_tests++))
        if test_watch_history "$i" "1" "$((i * 60))"; then
            ((passed_tests++))
        else
            ((failed_tests++))
        fi
    done
    echo ""

    # Phase 6: Recommendations
    log_info "--- Phase 6: Recommendations API ---"
    ((total_tests++))
    if test_recommendations 1; then
        ((passed_tests++))
    else
        ((failed_tests++))
    fi
    echo ""

    # Phase 7: Logout
    log_info "--- Phase 7: User Logout ---"
    for i in $(seq 1 $NUM_USERS); do
        ((total_tests++))
        if test_logout "$i"; then
            ((passed_tests++))
        else
            ((failed_tests++))
        fi
    done
    echo ""

    # Summary
    log_info "=========================================="
    log_info "Test Summary"
    log_info "=========================================="
    log_info "Total Tests: $total_tests"
    log_info "Passed: $passed_tests"
    log_info "Failed: $failed_tests"

    if [ $failed_tests -eq 0 ]; then
        log_info "=========================================="
        echo -e "${GREEN}ALL TESTS PASSED!${NC}"
        log_info "=========================================="
        return 0
    else
        log_error "=========================================="
        echo -e "${RED}SOME TESTS FAILED!${NC}"
        log_error "=========================================="
        return 1
    fi
}

# ============================================================================
# Quick Test (for CI/CD)
# ============================================================================

run_quick_test() {
    log_info "Running quick smoke test..."

    # Test 1: Health check
    local response=$(curl $CURL_OPTS -o /dev/null -w "%{http_code}" "$BASE_URL/")
    if [ "$response" = "200" ]; then
        log_info "Health check: PASSED"
    else
        log_error "Health check: FAILED (HTTP $response)"
        return 1
    fi

    # Test 2: API available
    response=$(curl $CURL_OPTS -o /dev/null -w "%{http_code}" "$BASE_URL/api/videos")
    if [ "$response" = "401" ]; then
        log_info "API authentication: PASSED (401 as expected for unauthenticated)"
    elif [ "$response" = "200" ]; then
        log_info "API available: PASSED"
    else
        log_error "API check: FAILED (HTTP $response)"
        return 1
    fi

    log_info "Quick test: PASSED"
    return 0
}

# ============================================================================
# Entry Point
# ============================================================================

show_usage() {
    echo "Usage: $0 [OPTIONS]"
    echo ""
    echo "Options:"
    echo "  --full          Run full test suite (default)"
    echo "  --quick         Run quick smoke test"
    echo "  --users N       Number of concurrent users (default: 2)"
    echo "  --url URL       Base URL (default: https://localhost)"
    echo "  --help          Show this help"
    echo ""
    echo "Environment Variables:"
    echo "  BASE_URL        Base URL for API tests"
    echo "  QUIC_URL        QUIC server URL"
    echo "  NUM_USERS       Number of concurrent users"
}

main() {
    local test_mode="full"

    while [[ $# -gt 0 ]]; do
        case $1 in
            --full)
                test_mode="full"
                shift
                ;;
            --quick)
                test_mode="quick"
                shift
                ;;
            --users)
                NUM_USERS="$2"
                shift 2
                ;;
            --url)
                BASE_URL="$2"
                shift 2
                ;;
            --help)
                show_usage
                exit 0
                ;;
            *)
                log_error "Unknown option: $1"
                show_usage
                exit 1
                ;;
        esac
    done

    case $test_mode in
        full)
            run_full_test_suite
            ;;
        quick)
            run_quick_test
            ;;
    esac
}

main "$@"
