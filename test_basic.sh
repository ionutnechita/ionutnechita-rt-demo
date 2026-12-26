#!/bin/bash
# Basic test for RT Demo (no root required)

set -e

echo "=== RT Demo Basic Test (No Root Required) ==="

RT_DEMO="./rt_demo"
OUTPUT=$(mktemp)
trap 'rm -f "$OUTPUT"' EXIT

# Test 1: Binary exists and is executable
echo "Test 1: Binary check..."
if [[ -x "$RT_DEMO" ]]; then
    echo "✓ Binary exists and is executable"
else
    echo "✗ Binary not found or not executable"
    exit 1
fi

# Test 2: A one-second run has to finish on its own and exit 0
echo "Test 2: Basic execution..."
status=0
timeout 20 "$RT_DEMO" 1 > "$OUTPUT" 2>&1 || status=$?

if [[ $status -eq 0 ]] && grep -q "PREEMPT_RT KERNEL DEMO" "$OUTPUT"; then
    echo "✓ Application runs and exits cleanly"
else
    echo "✗ Application failed (exit status $status)"
    cat "$OUTPUT"
    exit 1
fi

# Test 3: CPU configuration detection
echo "Test 3: CPU configuration detection..."
if grep -q "RT CPU CONFIGURATION" "$OUTPUT"; then
    echo "✓ CPU configuration detection works"
else
    echo "✗ CPU configuration detection failed"
    exit 1
fi

# Test 4: System information
echo "Test 4: System information..."
if grep -q "SYSTEM INFORMATION" "$OUTPUT"; then
    echo "✓ System information detection works"
else
    echo "✗ System information detection failed"
    exit 1
fi

# Test 5: Check for expected warnings (normal without root)
echo "Test 5: Expected warnings check..."
if grep -q "Warning.*Could not.*memory.*limit\|Operation not permitted" "$OUTPUT"; then
    echo "✓ Expected warnings present (normal without root privileges)"
else
    echo "⚠ No permission warnings found (might be running with elevated privileges)"
fi

# Test 6: Latency measurement works without privileges too
echo "Test 6: Latency statistics..."
if grep -q "LATENCY STATISTICS" "$OUTPUT" && grep -q "Maximum latency:" "$OUTPUT"; then
    echo "✓ Latency statistics reported"
else
    echo "✗ No latency statistics"
    cat "$OUTPUT"
    exit 1
fi

# Test 7: Command line handling
echo "Test 7: Command line handling..."
if "$RT_DEMO" --help | grep -q "Usage:"; then
    echo "✓ --help prints usage"
else
    echo "✗ --help failed"
    exit 1
fi
status=0
"$RT_DEMO" not-a-number > /dev/null 2>&1 || status=$?
if [[ $status -eq 2 ]]; then
    echo "✓ Invalid duration rejected"
else
    echo "✗ Invalid duration gave exit status $status, expected 2"
    exit 1
fi

# Test 8: Periods that pass without a sample are reported. The process is
# stopped for a while in the middle of a run, so the measurement thread
# wakes up hundreds of periods late.
echo "Test 8: Missed periods..."
"$RT_DEMO" 2 > "$OUTPUT" 2>&1 &
pid=$!
sleep 1
kill -STOP "$pid"
sleep 0.4
kill -CONT "$pid"
status=0
wait "$pid" || status=$?
missed=$(sed -n 's/^Periods missed: \([0-9]*\) .*/\1/p' "$OUTPUT")
if [[ $status -eq 0 && -n "$missed" && "$missed" -ge 200 ]]; then
    echo "✓ Missed periods reported ($missed)"
else
    echo "✗ Missed periods not reported (exit status $status, missed: '${missed}')"
    cat "$OUTPUT"
    exit 1
fi

echo "=== Basic Test Summary ==="
echo "✓ All basic tests passed!"
echo "Note: For full RT testing, run with root privileges using:"
echo "  sudo ./test_rt_demo.sh"

exit 0
