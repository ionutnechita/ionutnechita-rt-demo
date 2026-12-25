#!/bin/bash
# Build script for RT Demo using Bazel

set -e

# Colors
GREEN='\033[0;32m'
YELLOW='\033[1;33m'
RED='\033[0;31m'
NC='\033[0m'

# Run from the project directory, wherever the script is called from
cd "$(dirname "${BASH_SOURCE[0]}")"

# Default configuration
CONFIG="release"
VERBOSE=()
CLEAN=""
TARGET=""

# Bazel launcher: $BAZEL if set, else bazel, else bazelisk
if [[ -z "${BAZEL:-}" ]]; then
    if command -v bazel &> /dev/null; then
        BAZEL=bazel
    elif command -v bazelisk &> /dev/null; then
        BAZEL=bazelisk
    else
        echo -e "${RED}Neither bazel nor bazelisk found in PATH${NC}" >&2
        echo "Install one of them (https://bazel.build/install) or set BAZEL=/path/to/bazel" >&2
        exit 1
    fi
fi

# Usage function
usage() {
    cat << EOF
Usage: $0 [OPTIONS] [TARGET]

Build RT Demo application using Bazel

OPTIONS:
    -c, --config CONFIG    Build configuration (debug, release, rt, asan, tsan)
    -v, --verbose         Verbose output
    --clean              Clean before build
    -h, --help           Show this help

TARGETS:
    rt_demo              Standard build (default)
    rt_demo_debug        Debug build with symbols
    rt_demo_release      Optimized release build
    rt_demo_profile      Build with profiling support
    rt_demo_asan         Build with AddressSanitizer
    rt_demo_tsan         Build with ThreadSanitizer
    all                  Build all variants
    test                 Run tests (interactive choice: basic/full/both)
    test-basic           Run basic tests only (no root required)
    test-full            Run full RT tests only (requires sudo)
    docs                 Generate documentation
    analysis             Run static analysis (gcc -fanalyzer)

EXAMPLES:
    $0                           # Build release version
    $0 --config debug rt_demo    # Build debug version
    $0 --clean all               # Clean and build all variants
    $0 test                      # Run tests
EOF
}

# Parse command line arguments
while [[ $# -gt 0 ]]; do
    case $1 in
        -c|--config)
            if [[ $# -lt 2 ]]; then
                echo "Option $1 needs a value"
                usage
                exit 1
            fi
            CONFIG="$2"
            shift 2
            ;;
        -v|--verbose)
            VERBOSE=(--verbose_failures --sandbox_debug)
            shift
            ;;
        --clean)
            CLEAN="yes"
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        -*)
            echo "Unknown option $1"
            usage
            exit 1
            ;;
        *)
            TARGET="$1"
            shift
            ;;
    esac
done

# Set default target
TARGET=${TARGET:-rt_demo}

echo -e "${GREEN}=== Building RT Demo with Bazel ===${NC}"
echo "Configuration: $CONFIG"
echo "Target: $TARGET"
echo ""

# Clean if requested
if [[ "$CLEAN" == "yes" ]]; then
    echo -e "${YELLOW}Cleaning previous builds...${NC}"
    "$BAZEL" clean --expunge
    echo ""
fi

# Validate configuration
case $CONFIG in
    debug|release|rt|asan|tsan|msan|ubsan|coverage)
        ;;
    *)
        echo -e "${RED}Invalid configuration: $CONFIG${NC}"
        echo "Valid configurations: debug, release, rt, asan, tsan, msan, ubsan, coverage"
        exit 1
        ;;
esac

# Build function
build_target() {
    local target=$1
    local config=$2
    
    echo -e "${YELLOW}Building $target with $config configuration...${NC}"
    
    if "$BAZEL" build --config="$config" "${VERBOSE[@]}" "//:$target"; then
        echo -e "${GREEN}✓ Successfully built $target${NC}"
        
        # Show binary location. The bazel-bin symlink follows the
        # configuration of the build that just ran.
        binary_path=./bazel-bin/$target
        if [[ -f "$binary_path" ]]; then
            echo "Binary location: $binary_path"
            ls -la "$binary_path"
        fi
    else
        echo -e "${RED}✗ Failed to build $target${NC}"
        return 1
    fi
}

# Whether the compiler can link a program with the given sanitizer, that is,
# whether the sanitizer's runtime library is installed
sanitizer_available() {
    local sanitizer=$1
    local probe status=0
    
    probe=$(mktemp)
    echo 'int main(void) { return 0; }' |
        "${CC:-gcc}" "-fsanitize=$sanitizer" -x c - -o "$probe" > /dev/null 2>&1 || status=1
    rm -f "$probe"
    return $status
}

# Copy the built binary next to the test scripts, which expect ./rt_demo
stage_binary() {
    install -m 755 ./bazel-bin/rt_demo ./rt_demo
}

# Test function
run_tests() {
    echo -e "${YELLOW}Running tests...${NC}"
    
    echo -e "${YELLOW}Note: RT tests require root privileges for optimal results${NC}"
    echo -e "${YELLOW}Choose test method:${NC}"
    echo "1) Run basic test (no root required, limited functionality)"
    echo "2) Run full RT test with sudo (complete RT capabilities)"
    echo "3) Run both"
    
    local choice=""
    read -r -p "Enter choice (1-3) [default: 2]: " choice || true
    choice=${choice:-2}
    
    local failed=0
    case $choice in
        1)
            echo -e "${YELLOW}Running basic test (no root required)...${NC}"
            ./test_basic.sh || failed=1
            ;;
        2)
            echo -e "${YELLOW}Running full RT test with sudo...${NC}"
            sudo ./test_rt_demo.sh || failed=1
            ;;
        3)
            echo -e "${YELLOW}Running basic test first...${NC}"
            ./test_basic.sh || failed=1
            
            echo -e "\n${YELLOW}Now running full RT test with sudo...${NC}"
            sudo ./test_rt_demo.sh || failed=1
            ;;
        *)
            echo -e "${RED}Invalid choice, running basic test...${NC}"
            ./test_basic.sh || failed=1
            ;;
    esac
    
    if [[ $failed -eq 0 ]]; then
        echo -e "${GREEN}✓ Tests completed successfully${NC}"
    else
        echo -e "${RED}✗ Some tests failed${NC}"
        return 1
    fi
}

# Documentation function
generate_docs() {
    echo -e "${YELLOW}Generating documentation...${NC}"
    
    if "$BAZEL" build "${VERBOSE[@]}" //:docs; then
        echo -e "${GREEN}✓ Documentation generated${NC}"
        docs_path=./bazel-bin/rt_demo_docs.html
        echo "Documentation: $docs_path"
    else
        echo -e "${RED}✗ Failed to generate documentation${NC}"
        return 1
    fi
}

# Static analysis function
static_analysis() {
    echo -e "${YELLOW}Running static analysis...${NC}"
    
    if "$BAZEL" build "${VERBOSE[@]}" //:static_analysis; then
        echo -e "${GREEN}✓ Static analysis completed${NC}"
        report_path=./bazel-bin/analysis_report.txt
        if [[ -f "$report_path" ]]; then
            echo "Analysis report: $report_path"
            echo "--- Report Preview ---"
            head -20 "$report_path"
        fi
    else
        echo -e "${RED}✗ Static analysis failed${NC}"
        return 1
    fi
}

# Main build logic
case $TARGET in
    rt_demo|rt_demo_debug|rt_demo_release|rt_demo_profile|rt_demo_asan|rt_demo_tsan)
        build_target "$TARGET" "$CONFIG"
        ;;
    all)
        echo -e "${YELLOW}Building all variants...${NC}"
        build_target "rt_demo" "$CONFIG"
        build_target "rt_demo_debug" "debug"
        build_target "rt_demo_release" "release"
        build_target "rt_demo_profile" "$CONFIG"
        # The sanitizer variants need the compiler's sanitizer runtimes
        # (libasan, libtsan), which are often not installed. Skip a variant
        # only for that reason: any other build failure is a real one.
        for variant in asan tsan; do
            case $variant in
                asan) sanitizer=address ;;
                tsan) sanitizer=thread ;;
            esac
            if sanitizer_available "$sanitizer"; then
                build_target "rt_demo_$variant" "$variant"
            else
                echo -e "${YELLOW}Skipping rt_demo_$variant: ${CC:-gcc} cannot link with" \
                    "-fsanitize=$sanitizer (lib$variant is not installed)${NC}"
            fi
        done
        ;;
    test)
        build_target "rt_demo" "$CONFIG"
        stage_binary
        run_tests
        ;;
    test-basic)
        build_target "rt_demo" "$CONFIG"
        stage_binary
        echo -e "${YELLOW}Running basic tests (no root required)...${NC}"
        ./test_basic.sh
        ;;
    test-full)
        build_target "rt_demo" "$CONFIG"
        stage_binary
        echo -e "${YELLOW}Running full RT tests (requires sudo)...${NC}"
        sudo ./test_rt_demo.sh
        ;;
    docs)
        generate_docs
        ;;
    analysis)
        static_analysis
        ;;
    *)
        echo -e "${RED}Unknown target: $TARGET${NC}"
        usage
        exit 1
        ;;
esac

echo -e "\n${GREEN}Build completed!${NC}"

# Show usage instructions
if [[ "$TARGET" == "rt_demo" || "$TARGET" == "all" ]]; then
    echo -e "\n${YELLOW}Usage instructions:${NC}"
    echo "To run the application:"
    echo "  sudo ./bazel-bin/rt_demo 30"
    echo ""
    echo "To install:"
    echo "  sudo cp ./bazel-bin/rt_demo /usr/local/bin/"
fi
