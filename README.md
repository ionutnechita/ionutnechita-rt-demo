# RT Demo - Real-Time Kernel Demonstration

A comprehensive application to demonstrate and benchmark PREEMPT_RT kernel capabilities, featuring automatic CPU isolation detection and real-time latency measurement.

## Features

- **Automatic RT CPU Detection**: Parses kernel cmdline to detect isolated CPUs, RCU no-callbacks, and NO_HZ configurations
- **Real-Time Latency Measurement**: High-precision latency measurement using CLOCK_MONOTONIC
- **Intelligent CPU Affinity**: Automatically pins RT threads to isolated CPUs and load threads to normal CPUs
- **Comprehensive Statistics**: Min/max/average/percentile latency analysis
- **Multiple Build Configurations**: Debug, release, profiling, and sanitizer builds

## System Requirements

- Linux kernel with PREEMPT_RT patch (recommended)
- GCC or Clang compiler
- pthread and rt libraries
- Root privileges for real-time scheduling and locked memory. Without them the
  program still runs, but measures under the normal scheduler and says so.

## Building with Make

```bash
make          # builds ./rt_demo
make check    # unit tests, test_basic.sh and test_build_sh.sh; no root required
make clean
```

## Building with Bazel

### Prerequisites

The build is written for Bazel 9 with Bzlmod (`MODULE.bazel`); the exact version
is pinned in `.bazelversion`. The simplest way to get it is
[Bazelisk](https://github.com/bazelbuild/bazelisk), which downloads the pinned
version on first use:
```bash
curl -L -o ~/.local/bin/bazel \
  https://github.com/bazelbuild/bazelisk/releases/latest/download/bazelisk-linux-amd64
chmod +x ~/.local/bin/bazel

# Or install Bazel itself: https://bazel.build/install
```

`build.sh` uses `bazel` if it is in `PATH`, otherwise `bazelisk`; set `BAZEL` to
use another launcher.

### Quick Build

```bash
# Standard build
./build.sh

# Debug build
./build.sh --config debug

# Optimized build with RT configuration
./build.sh --config rt rt_demo

# Build all variants
./build.sh all
```

### Manual Bazel Commands

```bash
# Standard build
bazel build //:rt_demo

# Debug build
bazel build --config=debug //:rt_demo_debug

# Release build with optimizations
bazel build --config=release //:rt_demo_release

# Build with AddressSanitizer
bazel build --config=asan //:rt_demo_asan

# Build with ThreadSanitizer
bazel build --config=tsan //:rt_demo_tsan
```

The sanitizer targets need the compiler's runtime libraries (`libasan`,
`libtsan`), which most distributions package separately.

## Available Targets

| Target | Description |
|--------|-------------|
| `rt_demo` | Standard optimized build |
| `rt_demo_debug` | Debug build with symbols |
| `rt_demo_release` | Highly optimized release build |
| `rt_demo_profile` | Build with gprof profiling support |
| `rt_demo_asan` | AddressSanitizer build for memory debugging |
| `rt_demo_tsan` | ThreadSanitizer build for race condition detection |

## Running the Application

```bash
# Run for 30 seconds (requires root for RT privileges)
sudo ./bazel-bin/rt_demo 30

# Run with default 10 seconds
sudo ./bazel-bin/rt_demo

# Stop early with Ctrl+C
sudo ./bazel-bin/rt_demo 60

# Usage
./bazel-bin/rt_demo --help
```

The measurement thread runs with `SCHED_RR` priority 99 and wakes up every
millisecond. It sleeps until absolute points in time that are exactly 1 ms
apart (`clock_nanosleep()` with `TIMER_ABSTIME` on `CLOCK_MONOTONIC`), and the
latency of a sample is the time at which the thread is running again minus the
time it asked to be woken at, as in `cyclictest`. A wake-up that comes a
period or more late is one sample; the periods that passed in the meantime are
skipped, so such a run has fewer than 1000 samples per second. The statistics
say how many were skipped (`Periods missed:`), and in how many late wake-ups.

Versions before this used a relative `nanosleep()` and restarted the period
after every wake-up, so the period was 1 ms plus the latency plus the time the
loop took, and a run had fewer samples than milliseconds. The latency of a
single wake-up means the same in both, but sample counts and averages of older
runs are not directly comparable with new ones.

Every sample is kept for the statistics: the sample buffer is
sized for the requested duration (1000 samples per second, about 8 kB per
second of run time) and is allocated before the measurement starts. The buffer
stops growing at one hour (3601000 samples, about 27 MiB), so a run longer than
3600 seconds ends after about an hour, when the buffer is full.

Run without root, the program warns that it could not lock memory or get
real-time priority and measures under `SCHED_OTHER` instead; the statistics are
then marked as not being real-time latencies.

## Testing

```bash
# Tests that need no privileges: command line parsing unit tests and a
# short unprivileged run
bazel test //:cpu_list_test //:rt_demo_basic_test
./build.sh test-basic

# Full suite (asks which tests to run; the full one uses sudo)
./build.sh test
./build.sh test-full

# The full suite as a Bazel target (tagged manual, meant to be run as root)
bazel test //:rt_demo_test
```

## Configuration Options

### Bazel Configurations

- `debug`: Debug symbols, no optimization
- `release`: Maximum optimization, stripped binaries
- `rt`: Real-time optimized build
- `asan`: AddressSanitizer for memory error detection
- `tsan`: ThreadSanitizer for race condition detection
- `coverage`: Code coverage analysis

### Build Script Options

```bash
./build.sh [OPTIONS] [TARGET]

OPTIONS:
  -c, --config CONFIG    Build configuration (debug, release, rt, asan, tsan)
  -v, --verbose         Verbose output
  --clean              Clean before build
  -h, --help           Show help

TARGETS:
  rt_demo              Standard build (default)
  rt_demo_debug, rt_demo_release, rt_demo_profile, rt_demo_asan, rt_demo_tsan
  all                  Build all variants (a sanitizer variant is skipped
                       if its runtime library is missing; any other build
                       failure fails the run)
  test                 Run tests (asks: basic, full, or both)
  test-basic           Run basic tests only (no root required)
  test-full            Run full RT tests only (uses sudo)
  docs                 Generate documentation
  analysis             Run static analysis (gcc -fanalyzer)
```

## Example Output

The layout of the output; the latency values are illustrative, not a recorded
run.

```
=== PREEMPT_RT KERNEL DEMO ===
Test duration: 30 seconds

=== RT CPU CONFIGURATION ===
Kernel cmdline: BOOT_IMAGE=/boot/vmlinuz-6.16.0-rc6-lowlatency-sunlight1 ...
Isolated CPUs (isolcpus): 14,15 (total: 2)
RCU no-callbacks CPUs: 14,15 (total: 2)
NO_HZ full CPUs: 14,15 (total: 2)

Recommended for RT: CPU 14 (isolated + nocb + nohz)

=== SYSTEM INFORMATION ===
Kernel: Linux version 6.16.0-rc6-lowlatency-sunlight1 ... SMP PREEMPT_RT
RT Kernel: PREEMPT_RT in kernel version
RT Kernel: Active (/sys/kernel/realtime = 1)
CPU cores: 16

Starting 4 load threads...
Starting RT measurement thread...

RT thread using isolated CPU 14
RT thread pinned to CPU 14
RT thread started with priority 99 on CPU 14

=== LATENCY STATISTICS ===
Samples collected: 30000
Periods missed: 0 (in 0 wake-ups that came a period or more late)
Scheduling: SCHED_RR, priority 99
Minimum latency: 1234 ns (1.23 μs)
Average latency: 3456 ns (3.46 μs)
Maximum latency: 12789 ns (12.79 μs)
95th percentile: 8765 ns (8.77 μs)
99th percentile: 11234 ns (11.23 μs)
Performance: EXCELLENT for real-time
```

## Performance Interpretation

- **< 100μs max latency**: EXCELLENT for real-time applications
- **< 1ms max latency**: GOOD for real-time applications
- **> 1ms max latency**: POOR for real-time applications

## Kernel Configuration

### Optimal RT Setup

For best results, configure your kernel cmdline with:

```bash
isolcpus=managed_irq,domain,14,15
rcu_nocbs=14,15
nohz_full=14,15
irqaffinity=0-13
skew_tick=1
rcu_nocb_poll
nohz=on
```

### CPU Isolation Benefits

- **isolcpus**: Prevents normal scheduler from using specified CPUs
- **rcu_nocbs**: Moves RCU callbacks away from isolated CPUs
- **nohz_full**: Eliminates periodic timer interrupts on isolated CPUs
- **irqaffinity**: Routes hardware interrupts to non-isolated CPUs

The program reads `isolcpus=`, `rcu_nocbs=` and `nohz_full=` the way the kernel
does: lists and ranges (`2-5,8`), strides (`0-15:2/4`), `N` for the last CPU
(`2-N`) and `all` for every CPU. Dashes and underscores in the parameter names
are interchangeable (`rcu-nocbs=` is `rcu_nocbs=`).

## Development Workflow

### 1. Build and Test

```bash
# Clean build with tests
./build.sh --clean test

# Development cycle
./build.sh --config debug rt_demo_debug
sudo ./bazel-bin/rt_demo_debug 10
```

### 2. Performance Analysis

```bash
# Build with profiling
./build.sh --config release rt_demo_profile
sudo ./bazel-bin/rt_demo_profile 30

# Analyze with gprof
gprof ./bazel-bin/rt_demo_profile gmon.out > profile_report.txt
```

### 3. Memory Debugging

```bash
# Address sanitizer
./build.sh --config asan rt_demo_asan
sudo ./bazel-bin/rt_demo_asan 10

# Thread sanitizer
./build.sh --config tsan rt_demo_tsan
sudo ./bazel-bin/rt_demo_tsan 10
```

### 4. Static Analysis

```bash
# Generate analysis report
./build.sh analysis
cat ./bazel-bin/analysis_report.txt
```

## Troubleshooting

### Common Issues

1. **"Operation not permitted" warnings, `Scheduling: SCHED_OTHER`**
   ```bash
   # The run had no real-time privileges. Solution: run with sudo
   sudo ./bazel-bin/rt_demo 30
   ```

2. **RT Scheduling Failed**
   ```bash
   # Check RT limits
   ulimit -r
   
   # Set in /etc/security/limits.conf
   * hard rtprio 99
   * soft rtprio 99
   ```

3. **High Latencies**
   - Verify PREEMPT_RT kernel
   - Check CPU isolation configuration
   - Disable unnecessary services
   - Verify IRQ affinity

4. **Build Failures**
   ```bash
   # Clean and rebuild
   bazel clean --expunge
   ./build.sh --clean rt_demo
   ```

### System Optimization

For optimal RT performance:

```bash
# Disable CPU frequency scaling
echo performance | sudo tee /sys/devices/system/cpu/cpu*/cpufreq/scaling_governor

# Disable CPU idle states on isolated CPUs
echo 1 | sudo tee /sys/devices/system/cpu/cpu14/cpuidle/state*/disable
echo 1 | sudo tee /sys/devices/system/cpu/cpu15/cpuidle/state*/disable

# Set RT throttling
echo -1 | sudo tee /proc/sys/kernel/sched_rt_runtime_us
```

## Advanced Usage

### Custom CPU Configuration

The measurement thread pins itself: to the first CPU of `isolcpus=`, else the
first CPU of `rcu_nocbs=`, else the last CPU. Because it sets its own affinity,
starting the program under `taskset` does not move it; to measure on another
CPU, change the selection at the top of `rt_thread()` in `rt_demo.c`.

### Benchmarking Different Configurations

```bash
# Test on standard kernel
./bazel-bin/rt_demo 60 > standard_kernel.log

# Test on RT kernel
sudo ./bazel-bin/rt_demo 60 > rt_kernel.log

# Compare results
grep "Maximum latency" *.log
```

### Integration with Other Tools

```bash
# Use with cyclictest for comparison
sudo cyclictest -t1 -p99 -i1000 -l10000 -q &
sudo ./bazel-bin/rt_demo 30
```

## File Structure

```
rt_demo/
├── BUILD.bazel            # Build targets and rules
├── MODULE.bazel           # Bazel module and dependencies (Bzlmod)
├── MODULE.bazel.lock      # Locked dependency versions
├── .bazelversion          # Bazel version used by Bazelisk
├── .bazelrc               # Bazel configuration options
├── build.sh               # Build automation script
├── test_basic.sh          # Tests that need no root
├── test_build_sh.sh       # Test of build.sh, with stand-ins for Bazel and gcc
├── test_rt_demo.sh        # Full test suite (run as root)
├── test_cpu_list.c        # Unit tests for the kernel cmdline parsing
├── rt_demo.c              # Main application source
├── Makefile               # Traditional make support
└── README.md              # This file
```

## Contributing

### Code Style

- Follow Linux kernel coding style
- Use meaningful variable names
- Add comments for complex logic
- Ensure thread safety

### Testing

Before submitting changes:

```bash
# Run full test suite
./build.sh test

# Check with sanitizers
./build.sh --config asan rt_demo_asan
./build.sh --config tsan rt_demo_tsan

# Verify static analysis
./build.sh analysis
```

### Performance Validation

Ensure changes don't regress performance:

```bash
# Baseline measurement
sudo ./bazel-bin/rt_demo 60 > baseline.log

# After changes
sudo ./bazel-bin/rt_demo 60 > modified.log

# Compare results
diff baseline.log modified.log
```

### Sample test run

Recorded with an earlier version on a PREEMPT_RT kernel with CPUs 14 and 15
isolated; a few informational lines have changed wording since.

```
sudo ./test_rt_demo.sh 
=== RT Demo Test Suite ===
✓ Running as root - RT privileges available

Test 1: Basic functionality
Running basic test for 5 seconds...
✓ Basic test passed

Test 2: CPU configuration detection
✓ CPU configuration detection working

Test 3: RT kernel detection
✓ System information detection working

Test 4: Latency measurement
✓ Latency measurement working

Test 5: Signal handling
=== PREEMPT_RT KERNEL DEMO ===
Test duration: 30 seconds
To stop early, press Ctrl+C

=== RT CPU CONFIGURATION ===
Kernel cmdline: BOOT_IMAGE=/boot/vmlinuz-6.16.0-rc6-lowlatency-sunlight1 root=UUID=d1eec41d-ce10-4373-8fe7-c6409bc7aa79 skew_tick=1 rcu_nocb_poll rcu_nocbs=14,15 nohz=on nohz_full=14,15 kthread_cpus=14,15 irqaffinity=0,1,2,3,4,5,6,7,8,9,10,11,12,13 isolcpus=managed_irq,domain,14,15 splash=silent nouveau.modeset=0 clocksource=tsc tsc=reliable resume=/dev/disk/by-uuid/e782df8e-d971-41ff-bf58-f482b5dbe683 quiet security=apparmor mitigations=auto

Isolated CPUs (isolcpus): 14,15 (total: 2)
RCU no-callbacks CPUs: 14,15 (total: 2)
NO_HZ full CPUs: 14,15 (total: 2)

Recommended for RT: CPU 14 (isolated + nocb + nohz)

=== SYSTEM INFORMATION ===
Kernel: Linux version 6.16.0-rc6-lowlatency-sunlight1 (ionutnechita@ionutnechita-arz2022) (gcc (SUSE Linux) 15.1.1 20250714, GNU ld (GNU Binutils; openSUSE Tumbleweed) 2.43.1.20241209-9) #1 SMP PREEMPT_RT Sun Jul 20 15:14:21 EEST 2025
RT Kernel: CONFIG_PREEMPT_RT=y detected
CPU cores: 16
RT priority limit: 0 (max: 0)
RT time limit: -1 μs (max: -1 μs)

Starting 4 load threads...
Load thread 0 started
Load thread 0 avoiding isolated CPUs
Load thread 1 started
Load thread 1 avoiding isolated CPUs
Load thread 2 started
Load thread 2 avoiding isolated CPUs
Starting RT measurement thread...

Load thread 3 started
Load thread 3 avoiding isolated CPUs
RT thread using isolated CPU 14
RT thread pinned to CPU 14
RT thread started with priority 99 on CPU 14
Samples collected: 1000, current latency: 20373 ns

Received signal 2, stopping...
Stopping threads...
RT thread finished
Load thread 2 finished
Load thread 3 finished

=== LATENCY STATISTICS ===
Samples collected: 1939
Minimum latency: 18539 ns (18.54 μs)
Average latency: 20185 ns (20.18 μs)
Maximum latency: 32717 ns (32.72 μs)
95th percentile: 20523 ns (20.52 μs)
99th percentile: 24040 ns (24.04 μs)
Performance: EXCELLENT for real-time

Test completed.
✓ Signal handling working

Test 6: Performance validation
✓ Performance test passed (max latency: 1208033)

=== Test Summary ===
Tests passed: 6/6
✓ All tests passed!


```

## References

- [PREEMPT_RT Wiki](https://wiki.linuxfoundation.org/realtime/start)
- [Real-Time Linux Documentation](https://www.kernel.org/doc/html/latest/scheduler/sched-rt-group.html)
- [Bazel Build System](https://bazel.build/)
- [CPU Isolation Guide](https://access.redhat.com/documentation/en-us/red_hat_enterprise_linux_for_real_time/7/html/tuning_guide/isolating_cpus_using_tuned-profiles-realtime)

## License

This project is released under the MIT License. See LICENSE file for details.

## Authors

- Ionut Nechita - Initial implementation and RT optimization

---

**Note**: This application requires root privileges for real-time scheduling and may need specific kernel configurations for optimal performance. Without them it runs in a degraded mode that is useful only for checking that it works.
