#!/bin/bash
# Test for "build.sh all": a sanitizer variant is skipped only when the
# sanitizer runtime is missing; a build that fails for any other reason
# fails the run. Uses stand-ins for Bazel and the compiler, so it needs
# neither.

set -u

cd "$(dirname "${BASH_SOURCE[0]}")"

WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

# Stand-in for Bazel: logs its arguments, fails for the targets in FAKE_BAZEL_FAIL
cat > "$WORK/bazel" << 'STUB'
#!/bin/bash
echo "$*" >> "$FAKE_LOG"
for target in ${FAKE_BAZEL_FAIL:-}; do
    case " $* " in *" //:$target "*) exit 1 ;; esac
done
exit 0
STUB

# Stand-in for the compiler: links only the sanitizers in FAKE_CC_SANITIZERS
cat > "$WORK/cc" << 'STUB'
#!/bin/bash
cat > /dev/null
for arg in "$@"; do
    case $arg in
        -fsanitize=*)
            case " ${FAKE_CC_SANITIZERS:-} " in
                *" ${arg#-fsanitize=} "*) ;;
                *) exit 1 ;;
            esac
            ;;
    esac
done
exit 0
STUB
chmod +x "$WORK/bazel" "$WORK/cc"

export BAZEL="$WORK/bazel" CC="$WORK/cc" FAKE_LOG="$WORK/log"
failures=0

# run NAME WANT_STATUS: run "build.sh all" with the current FAKE_* settings
run() {
    local name=$1 want=$2 status=0
    : > "$FAKE_LOG"
    ./build.sh all > "$WORK/output" 2>&1 || status=$?
    if [[ $want == fail && $status -eq 0 ]] || [[ $want == pass && $status -ne 0 ]]; then
        echo "FAIL $name: exit status $status, expected to $want"
        failures=$((failures + 1))
        return 1
    fi
}

# expect NAME yes|no FILE PATTERN
expect() {
    local name=$1 want=$2 file=$3 pattern=$4 found=no
    grep -q -e "$pattern" "$file" && found=yes
    if [[ $found != "$want" ]]; then
        echo "FAIL $name: '$pattern' in $(basename "$file"): $found, expected $want"
        failures=$((failures + 1))
        return 1
    fi
}

name="runtimes missing: sanitizer variants skipped"
FAKE_CC_SANITIZERS="" FAKE_BAZEL_FAIL="" run "$name" pass &&
    expect "$name" yes "$WORK/output" "Skipping rt_demo_asan" &&
    expect "$name" yes "$WORK/output" "Skipping rt_demo_tsan" &&
    expect "$name" no "$FAKE_LOG" "rt_demo_asan" &&
    expect "$name" yes "$FAKE_LOG" "rt_demo_profile" &&
    echo "ok   $name"

name="only libtsan missing: asan built, tsan skipped"
FAKE_CC_SANITIZERS="address" FAKE_BAZEL_FAIL="" run "$name" pass &&
    expect "$name" yes "$FAKE_LOG" "//:rt_demo_asan" &&
    expect "$name" no "$FAKE_LOG" "//:rt_demo_tsan" &&
    expect "$name" yes "$WORK/output" "Skipping rt_demo_tsan" &&
    echo "ok   $name"

name="runtimes present: sanitizer variants built"
FAKE_CC_SANITIZERS="address thread" FAKE_BAZEL_FAIL="" run "$name" pass &&
    expect "$name" yes "$FAKE_LOG" "//:rt_demo_asan" &&
    expect "$name" yes "$FAKE_LOG" "//:rt_demo_tsan" &&
    expect "$name" no "$WORK/output" "Skipping" &&
    echo "ok   $name"

name="runtime present, asan build fails: run fails"
FAKE_CC_SANITIZERS="address thread" FAKE_BAZEL_FAIL="rt_demo_asan" run "$name" fail &&
    expect "$name" yes "$WORK/output" "Failed to build rt_demo_asan" &&
    expect "$name" no "$WORK/output" "Skipping" &&
    expect "$name" no "$WORK/output" "Build completed" &&
    echo "ok   $name"

name="runtime present, tsan build fails: run fails"
FAKE_CC_SANITIZERS="address thread" FAKE_BAZEL_FAIL="rt_demo_tsan" run "$name" fail &&
    expect "$name" yes "$WORK/output" "Failed to build rt_demo_tsan" &&
    echo "ok   $name"

if [[ $failures -ne 0 ]]; then
    echo "$failures test(s) failed"
    exit 1
fi
echo "All build.sh tests passed"
