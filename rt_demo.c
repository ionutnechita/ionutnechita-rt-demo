// The Bazel build passes these on the command line as well
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <pthread.h>
#include <time.h>
#include <sched.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/utsname.h>
#include <string.h>
#include <strings.h>
#include <signal.h>
#include <errno.h>
#include <limits.h>

#define NSEC_PER_SEC 1000000000L
#define SAMPLES_PER_SEC 1000        // the measurement thread wakes up every 1 ms
#define PERIOD_NS (NSEC_PER_SEC / SAMPLES_PER_SEC)
#define MAX_BUFFER_SECONDS 3600     // longest run that is recorded in full
#define LOAD_THREADS 4
#define MAX_CPUS 256
#define MAX_DURATION 86400

typedef struct {
    long long *latency_samples;     // allocated in main() for the requested duration
    int sample_capacity;
    int sample_count;
    long long max_latency;
    long long min_latency;
    long long total_latency;
    long long missed_periods;       // periods that passed without a sample
    int late_wakeups;               // wake-ups that came a period or more late
    int rt_scheduled;   // 1 if the measurement ran with a real-time policy
} rt_stats_t;

typedef struct {
    int isolated_cpus[MAX_CPUS];
    int rcu_nocbs_cpus[MAX_CPUS];
    int nohz_full_cpus[MAX_CPUS];
    int isolated_count;
    int rcu_nocbs_count;
    int nohz_full_count;
    int total_cpus;
} cpu_config_t;

static rt_stats_t stats = {0};
static pthread_t load_threads[LOAD_THREADS];
// Flags shared between the threads and the signal handler; accessed only
// through the helpers below.
static int should_exit = 0;
static int rt_thread_done = 0;
static volatile sig_atomic_t received_signal = 0;
static cpu_config_t cpu_config = {0};
static int memory_locked = 0;
// Set by the unit tests to stand in for the machine's last CPU number
static int last_cpu_override = -1;

// Function declarations
int last_cpu_in_list(const char* list);
int last_possible_cpu(void);
void parse_cpu_list(const char* cpu_list, int* cpu_array, int* count);
char* find_cmdline_param(const char* cmdline, const char* name);
void parse_rt_cmdline(const char* cmdline, cpu_config_t* config);
void detect_rt_cpu_config(void);
long long timespec_to_ns(struct timespec *ts);
void timespec_add_ns(struct timespec *ts, long long ns);
long long timespec_diff_ns(const struct timespec *a, const struct timespec *b);
long long next_period(struct timespec *wake, const struct timespec *now);
int set_cpu_affinity(int cpu);
void* load_thread(void* arg);
void* rt_thread(void* arg);
void signal_handler(int sig);
int setup_rt_environment(void);
int create_thread(pthread_t *thread, void *(*start)(void *), void *arg);
int sample_capacity_for(int duration);
void calculate_statistics(void);
void print_system_info(void);

static int flag_is_set(const int *flag) {
    return __atomic_load_n(flag, __ATOMIC_ACQUIRE);
}

static void set_flag(int *flag) {
    __atomic_store_n(flag, 1, __ATOMIC_RELEASE);
}

// Append a CPU to the list unless it is already there or the list is full
static void add_cpu(int cpu, int* cpu_array, int* count) {
    for (int i = 0; i < *count; i++) {
        if (cpu_array[i] == cpu) return;
    }
    if (*count < MAX_CPUS) {
        cpu_array[(*count)++] = cpu;
    }
}

// The highest CPU number named in a list such as "0-5" or "0,2-3" (the format
// of /sys/devices/system/cpu/possible), or -1 if there is none.
int last_cpu_in_list(const char* list) {
    long highest = -1;
    const char *p = list;
    
    while (*p) {
        if (*p >= '0' && *p <= '9') {
            char *end;
            errno = 0;
            long value = strtol(p, &end, 10);
            if (errno == 0 && value <= INT_MAX && value > highest) highest = value;
            p = end;
        } else {
            p++;
        }
    }
    
    return (int)highest;
}

// The highest CPU number the kernel can have on this machine: what "N" means
// in a kernel CPU list.
int last_possible_cpu(void) {
    if (last_cpu_override >= 0) return last_cpu_override;
    
    int last = -1;
    FILE *fp = fopen("/sys/devices/system/cpu/possible", "r");
    if (fp) {
        char line[256];
        if (fgets(line, sizeof(line), fp)) {
            last = last_cpu_in_list(line);
        }
        fclose(fp);
    }
    if (last < 0) {
        last = (int)sysconf(_SC_NPROCESSORS_CONF) - 1;
    }
    
    return last < 0 ? 0 : last;
}

// Read one number of a CPU list at p: decimal digits, or "N" for the last
// CPU. Returns 1 and sets *end past it, or 0 if there is no valid number.
static int cpu_list_number(const char* p, const char** end, long last_cpu, long* value) {
    *end = p;
    if (*p == 'N') {
        *value = last_cpu;
        *end = p + 1;
        return 1;
    }
    if (*p < '0' || *p > '9') return 0;
    
    char *num_end;
    errno = 0;
    *value = strtol(p, &num_end, 10);
    *end = num_end;
    return errno == 0;
}

// Parse a kernel CPU list such as "2-5,8,10-15:2/4" into cpu_array. As in
// the kernel, "N" stands for the last CPU ("2-N") and "all" for every CPU.
// Elements that are not CPU numbers - the isolcpus flags (managed_irq,
// domain, nohz) - are skipped. CPU numbers are limited to what a cpu_set_t
// can describe.
void parse_cpu_list(const char* cpu_list, int* cpu_array, int* count) {
    if (!cpu_list || !cpu_array || !count) return;
    
    *count = 0;
    const char *p = cpu_list;
    long last_cpu = last_possible_cpu();
    
    while (*p) {
        const char *end = p;
        long start = 0, last = 0;
        long used = 1, group = 1;
        int is_range = 0;
        int valid;
        
        if (strncasecmp(p, "all", 3) == 0 &&
            (p[3] == '\0' || p[3] == ',' || p[3] == ':')) {
            last = last_cpu;
            end = p + 3;
            is_range = 1;
            valid = 1;
        } else {
            valid = cpu_list_number(p, &end, last_cpu, &start);
            last = start;
            if (valid && *end == '-') {
                // Range (e.g., 14-15)
                valid = cpu_list_number(end + 1, &end, last_cpu, &last);
                is_range = 1;
            }
        }
        if (valid && is_range && *end == ':') {
            // Stride: "used" CPUs out of every "group" (0-15:2/4)
            valid = cpu_list_number(end + 1, &end, last_cpu, &used) && *end == '/' &&
                    cpu_list_number(end + 1, &end, last_cpu, &group) &&
                    used > 0 && group > 0 && used <= group;
        }
        if (*end != '\0' && *end != ',') valid = 0;
        
        if (valid && start <= last && last < CPU_SETSIZE) {
            for (long cpu = start; cpu <= last; cpu++) {
                if ((cpu - start) % group < used) {
                    add_cpu((int)cpu, cpu_array, count);
                }
            }
        }
        
        p = end;
        while (*p && *p != ',') p++;
        if (*p == ',') p++;
    }
}

// Compare two kernel parameter names the way the kernel does (parameqn() in
// kernel/params.c): '-' and '_' are the same character.
static int param_name_equal(const char* a, const char* b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        char x = (a[i] == '-') ? '_' : a[i];
        char y = (b[i] == '-') ? '_' : b[i];
        if (x != y) return 0;
    }
    return 1;
}

// Find the parameter "name=value" on a kernel command line and return a
// copy of the value (to be freed by the caller), or NULL if it is absent.
// The name has to match a whole parameter, not the tail of another one;
// "rcu-nocbs" and "rcu_nocbs" are the same name.
char* find_cmdline_param(const char* cmdline, const char* name) {
    size_t name_len = strlen(name);
    const char *p = cmdline;
    
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == '\n') p++;
        const char *token = p;
        while (*p && *p != ' ' && *p != '\t' && *p != '\n') p++;
        size_t token_len = (size_t)(p - token);
        
        if (token_len > name_len && token[name_len] == '=' &&
            param_name_equal(token, name, name_len)) {
            return strndup(token + name_len + 1, token_len - name_len - 1);
        }
    }
    
    return NULL;
}

// Fill in the CPU lists of config from a kernel command line
void parse_rt_cmdline(const char* cmdline, cpu_config_t* config) {
    const struct {
        const char *name;
        int *cpus;
        int *count;
    } params[] = {
        { "isolcpus",  config->isolated_cpus,  &config->isolated_count },
        { "rcu_nocbs", config->rcu_nocbs_cpus, &config->rcu_nocbs_count },
        { "nohz_full", config->nohz_full_cpus, &config->nohz_full_count },
    };
    
    for (size_t i = 0; i < sizeof(params) / sizeof(params[0]); i++) {
        *params[i].count = 0;
        char *value = find_cmdline_param(cmdline, params[i].name);
        if (value) {
            parse_cpu_list(value, params[i].cpus, params[i].count);
            free(value);
        }
    }
}

static int cpu_in_list(int cpu, const int* cpu_array, int count) {
    for (int i = 0; i < count; i++) {
        if (cpu_array[i] == cpu) return 1;
    }
    return 0;
}

static void print_cpu_list(const char* label, const int* cpu_array, int count) {
    if (count == 0) return;
    
    printf("%s: ", label);
    for (int i = 0; i < count; i++) {
        printf("%d%s", cpu_array[i], (i < count - 1) ? "," : "");
    }
    printf(" (total: %d)\n", count);
}

// Function to detect RT CPU configuration
void detect_rt_cpu_config(void) {
    FILE *fp;
    char *cmdline = NULL;
    size_t cmdline_size = 0;
    
    cpu_config.total_cpus = (int)sysconf(_SC_NPROCESSORS_ONLN);
    
    printf("=== RT CPU CONFIGURATION ===\n");
    
    // Read /proc/cmdline for RT parameters
    fp = fopen("/proc/cmdline", "r");
    if (fp) {
        if (getline(&cmdline, &cmdline_size, fp) > 0) {
            cmdline[strcspn(cmdline, "\n")] = '\0';
            printf("Kernel cmdline: %s\n\n", cmdline);
            
            parse_rt_cmdline(cmdline, &cpu_config);
            print_cpu_list("Isolated CPUs (isolcpus)", cpu_config.isolated_cpus,
                           cpu_config.isolated_count);
            print_cpu_list("RCU no-callbacks CPUs", cpu_config.rcu_nocbs_cpus,
                           cpu_config.rcu_nocbs_count);
            print_cpu_list("NO_HZ full CPUs", cpu_config.nohz_full_cpus,
                           cpu_config.nohz_full_count);
        }
        free(cmdline);
        fclose(fp);
    } else {
        perror("/proc/cmdline");
    }
    
    // Determine best CPU for RT
    if (cpu_config.isolated_count > 0) {
        int cpu = cpu_config.isolated_cpus[0];
        printf("\nRecommended for RT: CPU %d (isolated%s%s)\n", cpu,
               cpu_in_list(cpu, cpu_config.rcu_nocbs_cpus, cpu_config.rcu_nocbs_count) ? " + nocb" : "",
               cpu_in_list(cpu, cpu_config.nohz_full_cpus, cpu_config.nohz_full_count) ? " + nohz" : "");
    } else if (cpu_config.rcu_nocbs_count > 0) {
        printf("\nRecommended for RT: CPU %d (nocb)\n", 
               cpu_config.rcu_nocbs_cpus[0]);
    } else {
        printf("\nNo specially configured RT CPUs found\n");
    }
    
    printf("\n");
}

// Function to convert timespec to nanoseconds
long long timespec_to_ns(struct timespec *ts) {
    return (long long)ts->tv_sec * NSEC_PER_SEC + ts->tv_nsec;
}

// Move ts forward by ns (not negative), keeping tv_nsec below one second
void timespec_add_ns(struct timespec *ts, long long ns) {
    long long nsec = ts->tv_nsec + ns % NSEC_PER_SEC;
    
    ts->tv_sec += (time_t)(ns / NSEC_PER_SEC);
    if (nsec >= NSEC_PER_SEC) {
        nsec -= NSEC_PER_SEC;
        ts->tv_sec++;
    }
    ts->tv_nsec = (long)nsec;
}

// a - b in nanoseconds
long long timespec_diff_ns(const struct timespec *a, const struct timespec *b) {
    return (long long)(a->tv_sec - b->tv_sec) * NSEC_PER_SEC +
           (a->tv_nsec - b->tv_nsec);
}

// Move the wake-up time on to the next period. If the thread woke up (at
// "now") so late that whole periods have already passed, those are skipped:
// one long delay is one sample, not a burst of late ones. Returns the number
// of periods skipped.
long long next_period(struct timespec *wake, const struct timespec *now) {
    long long late = timespec_diff_ns(now, wake);
    long long missed = late > 0 ? late / PERIOD_NS : 0;
    
    timespec_add_ns(wake, (missed + 1) * PERIOD_NS);
    return missed;
}

// Function to set CPU affinity
int set_cpu_affinity(int cpu) {
    cpu_set_t cpuset;
    CPU_ZERO(&cpuset);
    if (cpu < 0 || cpu >= CPU_SETSIZE) {
        errno = EINVAL;
        perror("sched_setaffinity");
        return -1;
    }
    CPU_SET((size_t)cpu, &cpuset);
    
    if (sched_setaffinity(0, sizeof(cpuset), &cpuset) == -1) {
        perror("sched_setaffinity");
        return -1;
    }
    
    return 0;
}

// Load thread to simulate system activity
void* load_thread(void* arg) {
    int thread_id = *(int*)arg;
    
    printf("Load thread %d started\n", thread_id);
    
    // Set load thread to run on normal CPUs (not isolated ones)
    cpu_set_t cpuset;
    CPU_ZERO(&cpuset);
    
    // Add all CPUs except isolated ones
    int usable_cpus = 0;
    for (int cpu = 0; cpu < cpu_config.total_cpus && cpu < CPU_SETSIZE; cpu++) {
        if (!cpu_in_list(cpu, cpu_config.isolated_cpus, cpu_config.isolated_count)) {
            CPU_SET((size_t)cpu, &cpuset);
            usable_cpus++;
        }
    }
    
    if (cpu_config.isolated_count > 0 && usable_cpus > 0) {
        if (sched_setaffinity(0, sizeof(cpuset), &cpuset) == 0) {
            printf("Load thread %d avoiding isolated CPUs\n", thread_id);
        } else {
            printf("Warning: Load thread %d could not avoid isolated CPUs: %s\n",
                   thread_id, strerror(errno));
        }
    }
    
    // Per-thread random state: rand() is not safe to share between threads
    unsigned int seed = (unsigned int)thread_id + (unsigned int)time(NULL);
    
    while (!flag_is_set(&should_exit)) {
        // CPU intensive operations
        for (int i = 0; i < 100000; i++) {
            volatile double result = (rand_r(&seed) % 1000) * 3.14159;
            result = result / ((rand_r(&seed) % 1000) + 1);
            (void)result; // avoid unused warning
        }
        
        // I/O operations - replace usleep with nanosleep
        struct timespec delay = {0, (rand_r(&seed) % 1000) * 1000}; // 0-1000 microseconds
        nanosleep(&delay, NULL);
    }
    
    printf("Load thread %d finished\n", thread_id);
    return NULL;
}

// Real-time thread for latency measurement
void* rt_thread(void* arg) {
    (void)arg; // avoid unused parameter warning
    struct timespec next_wake, now;
    long long latency;
    int priority = 99;
    struct sched_param param;
    int rt_cpu = -1;
    
    // Choose best CPU for RT
    if (cpu_config.isolated_count > 0) {
        rt_cpu = cpu_config.isolated_cpus[0];
        printf("RT thread using isolated CPU %d\n", rt_cpu);
    } else if (cpu_config.rcu_nocbs_count > 0) {
        rt_cpu = cpu_config.rcu_nocbs_cpus[0];
        printf("RT thread using RCU no-callbacks CPU %d\n", rt_cpu);
    } else {
        rt_cpu = cpu_config.total_cpus - 1; // last CPU
        printf("RT thread using last CPU %d\n", rt_cpu);
    }
    
    // Set CPU affinity
    if (set_cpu_affinity(rt_cpu) == 0) {
        printf("RT thread pinned to CPU %d\n", rt_cpu);
    } else {
        printf("Warning: Could not pin RT thread to CPU %d\n", rt_cpu);
    }
    
    // Set real-time priority. Without the privilege to do so, keep going
    // under the normal scheduler: the numbers are then not real-time
    // latencies, but the rest of the program can still be exercised.
    param.sched_priority = priority;
    if (sched_setscheduler(0, SCHED_RR, &param) == -1) {
        perror("sched_setscheduler");
        printf("Warning: Could not get real-time priority; measuring under the normal\n");
        printf("         scheduler (SCHED_OTHER). Run as root, or raise the rtprio limit\n");
        printf("         (ulimit -r), for real-time results.\n");
        stats.rt_scheduled = 0;
        printf("RT thread started without real-time priority on CPU %d\n", rt_cpu);
    } else {
        stats.rt_scheduled = 1;
        printf("RT thread started with priority %d on CPU %d\n", priority, rt_cpu);
    }
    
    stats.min_latency = LLONG_MAX;
    stats.max_latency = 0;
    
    // Wake up at fixed points in time, one period apart, and measure how
    // long after each of them the thread is running again. Sleeping until an
    // absolute time keeps the period exact: the time the loop itself takes,
    // and the latency of earlier wake-ups, do not push the later ones back.
    clock_gettime(CLOCK_MONOTONIC, &next_wake);
    timespec_add_ns(&next_wake, PERIOD_NS);
    
    while (!flag_is_set(&should_exit) && stats.sample_count < stats.sample_capacity) {
        int err = clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next_wake, NULL);
        if (err == EINTR) {
            // Interrupted by a signal: sleep on until the same wake-up time
            continue;
        }
        if (err != 0) {
            printf("clock_nanosleep: %s\n", strerror(err));
            break;
        }
        
        clock_gettime(CLOCK_MONOTONIC, &now);
        latency = timespec_diff_ns(&now, &next_wake);
        if (latency < 0) latency = 0;
        
        stats.latency_samples[stats.sample_count] = latency;
        stats.total_latency += latency;
        
        if (latency > stats.max_latency) {
            stats.max_latency = latency;
        }
        if (latency < stats.min_latency) {
            stats.min_latency = latency;
        }
        
        stats.sample_count++;
        
        // Show progress every 1000 samples
        if (stats.sample_count % 1000 == 0) {
            printf("Samples collected: %d, current latency: %lld ns\n", 
                   stats.sample_count, latency);
        }
        
        // A wake-up that came a period or more late is one sample; the
        // periods it ran over are counted, so the statistics can say that
        // samples are missing
        long long missed = next_period(&next_wake, &now);
        if (missed > 0) {
            stats.missed_periods += missed;
            stats.late_wakeups++;
        }
    }
    
    if (stats.sample_count >= stats.sample_capacity) {
        printf("Sample buffer full (%d samples), measurement complete\n",
               stats.sample_capacity);
    }
    printf("RT thread finished\n");
    set_flag(&rt_thread_done);
    return NULL;
}

// Signal handler: only records the request. printf() is not safe to call
// here; main() reports the signal once it wakes up.
void signal_handler(int sig) {
    received_signal = sig;
    set_flag(&should_exit);
}

// Setup for real-time execution
int setup_rt_environment(void) {
    struct rlimit rlim;
    
    // Raise the limit for locked memory first: mlockall() is checked against it
    rlim.rlim_cur = RLIM_INFINITY;
    rlim.rlim_max = RLIM_INFINITY;
    if (setrlimit(RLIMIT_MEMLOCK, &rlim) == -1) {
        perror("setrlimit");
        printf("Warning: Could not set memory lock limit\n");
    }
    
    // Lock memory to avoid page faults
    if (mlockall(MCL_CURRENT | MCL_FUTURE) == -1) {
        perror("mlockall");
        printf("Warning: Could not lock memory\n");
    } else {
        memory_locked = 1;
    }
    
    return 0;
}

// Create a thread, giving up the memory lock if that is what prevents it.
// With MCL_FUTURE every new thread stack is locked and counted against
// RLIMIT_MEMLOCK; when the limit could not be raised (no root), the stack
// does not fit and pthread_create() fails with EAGAIN.
// Returns 0 or an errno value, like pthread_create().
int create_thread(pthread_t *thread, void *(*start)(void *), void *arg) {
    int err = pthread_create(thread, NULL, start, arg);
    
    if (err == EAGAIN && memory_locked) {
        munlockall();
        memory_locked = 0;
        printf("Warning: Memory lock limit too low for the thread stacks; "
               "continuing without locked memory\n");
        err = pthread_create(thread, NULL, start, arg);
    }
    
    return err;
}

// Number of samples to make room for: every sample of a run of the given
// duration. There is one sample per period, so at most SAMPLES_PER_SEC of
// them per second; the extra second covers the time the
// threads take to start and stop. Runs longer than MAX_BUFFER_SECONDS get
// the largest buffer (about 27 MiB) and end when it is full.
int sample_capacity_for(int duration) {
    if (duration < 1) duration = 1;
    if (duration > MAX_BUFFER_SECONDS) duration = MAX_BUFFER_SECONDS;
    return (duration + 1) * SAMPLES_PER_SEC;
}

static int compare_latency(const void* a, const void* b) {
    long long x = *(const long long*)a;
    long long y = *(const long long*)b;
    return (x > y) - (x < y);
}

// Calculate statistics
void calculate_statistics(void) {
    if (stats.sample_count == 0) {
        printf("No samples collected\n");
        return;
    }
    
    // Sort samples to calculate percentiles
    qsort(stats.latency_samples, (size_t)stats.sample_count,
          sizeof(stats.latency_samples[0]), compare_latency);
    
    long long avg = stats.total_latency / stats.sample_count;
    long long p95 = stats.latency_samples[(int)(stats.sample_count * 0.95)];
    long long p99 = stats.latency_samples[(int)(stats.sample_count * 0.99)];
    
    printf("\n=== LATENCY STATISTICS ===\n");
    printf("Samples collected: %d\n", stats.sample_count);
    printf("Periods missed: %lld (in %d wake-ups that came a period or more late)\n",
           stats.missed_periods, stats.late_wakeups);
    printf("Scheduling: %s\n", stats.rt_scheduled ? "SCHED_RR, priority 99"
                                                  : "SCHED_OTHER (no real-time priority)");
    printf("Minimum latency: %lld ns (%.2f μs)\n", stats.min_latency, (double)stats.min_latency / 1000.0);
    printf("Average latency: %lld ns (%.2f μs)\n", avg, (double)avg / 1000.0);
    printf("Maximum latency: %lld ns (%.2f μs)\n", stats.max_latency, (double)stats.max_latency / 1000.0);
    printf("95th percentile: %lld ns (%.2f μs)\n", p95, (double)p95 / 1000.0);
    printf("99th percentile: %lld ns (%.2f μs)\n", p99, (double)p99 / 1000.0);
    
    // Performance classification
    if (stats.max_latency < 100000) { // < 100μs
        printf("Performance: EXCELLENT for real-time\n");
    } else if (stats.max_latency < 1000000) { // < 1ms
        printf("Performance: GOOD for real-time\n");
    } else {
        printf("Performance: POOR for real-time\n");
    }
    if (!stats.rt_scheduled) {
        printf("Note: measured without real-time priority; these are not real-time latencies\n");
    }
}

// Print a resource limit, spelling out "unlimited"
static void print_rlimit(const char* label, int resource, const char* unit) {
    struct rlimit rlim;
    
    if (getrlimit(resource, &rlim) != 0) return;
    
    printf("%s: ", label);
    if (rlim.rlim_cur == RLIM_INFINITY) {
        printf("unlimited");
    } else {
        printf("%llu%s", (unsigned long long)rlim.rlim_cur, unit);
    }
    if (rlim.rlim_max == RLIM_INFINITY) {
        printf(" (max: unlimited)\n");
    } else {
        printf(" (max: %llu%s)\n", (unsigned long long)rlim.rlim_max, unit);
    }
}

void print_system_info(void) {
    FILE *fp;
    char *line = NULL;
    size_t line_size = 0;
    int rt_detected = 0;
    
    printf("=== SYSTEM INFORMATION ===\n");
    
    // Kernel version; an RT kernel carries PREEMPT_RT in its version string
    fp = fopen("/proc/version", "r");
    if (fp) {
        if (getline(&line, &line_size, fp) > 0) {
            line[strcspn(line, "\n")] = '\0';
            printf("Kernel: %s\n", line);
            if (strstr(line, "PREEMPT_RT") != NULL) {
                printf("RT Kernel: PREEMPT_RT in kernel version\n");
                rt_detected = 1;
            }
        }
        fclose(fp);
    }
    
    // Check /sys/kernel/realtime (present on PREEMPT_RT kernels only)
    fp = fopen("/sys/kernel/realtime", "r");
    if (fp) {
        if (getline(&line, &line_size, fp) > 0) {
            int rt_value = atoi(line);
            if (rt_value == 1) {
                printf("RT Kernel: Active (/sys/kernel/realtime = 1)\n");
                rt_detected = 1;
            } else {
                printf("RT Kernel: Inactive (/sys/kernel/realtime = %d)\n", rt_value);
            }
        }
        fclose(fp);
    }
    
    // Check the kernel config installed in /boot
    struct utsname uts;
    if (uname(&uts) == 0) {
        char config_path[sizeof(uts.release) + 32];
        snprintf(config_path, sizeof(config_path), "/boot/config-%s", uts.release);
        fp = fopen(config_path, "r");
        if (fp) {
            while (getline(&line, &line_size, fp) > 0) {
                if (strncmp(line, "CONFIG_PREEMPT_RT=y", 19) == 0) {
                    printf("RT Kernel: CONFIG_PREEMPT_RT=y in %s\n", config_path);
                    rt_detected = 1;
                    break;
                }
            }
            fclose(fp);
        }
    }
    
    free(line);
    
    if (!rt_detected) {
        printf("RT Kernel: PREEMPT_RT not detected\n");
        printf("Note: On a kernel without PREEMPT_RT the latencies below are not bounded;\n");
        printf("      expect occasional large maximum values\n");
    }
    
    // Number of cores
    printf("CPU cores: %ld\n", sysconf(_SC_NPROCESSORS_ONLN));
    
    // Check real-time limits
    print_rlimit("RT priority limit", RLIMIT_RTPRIO, "");
    print_rlimit("RT time limit", RLIMIT_RTTIME, " μs");
    
    printf("\n");
}

static void print_usage(FILE* out, const char* program) {
    fprintf(out, "Usage: %s [DURATION]\n", program);
    fprintf(out, "\n");
    fprintf(out, "Measure wake-up latency of a 1 ms periodic real-time thread while\n");
    fprintf(out, "%d load threads keep the other CPUs busy.\n", LOAD_THREADS);
    fprintf(out, "\n");
    fprintf(out, "  DURATION    seconds to run, 1-%d (default: 10). Every sample is kept\n", MAX_DURATION);
    fprintf(out, "              for the statistics; a run longer than %d seconds ends\n", MAX_BUFFER_SECONDS);
    fprintf(out, "              once %d samples are collected (about %d seconds).\n",
            sample_capacity_for(MAX_DURATION), MAX_BUFFER_SECONDS);
    fprintf(out, "  -h, --help  show this help\n");
    fprintf(out, "\n");
    fprintf(out, "Run as root for real-time priority and locked memory.\n");
}

int main(int argc, char *argv[]) {
    pthread_t rt_thread_id;
    int thread_ids[LOAD_THREADS];
    int duration = 10; // seconds
    
    if (argc > 2) {
        print_usage(stderr, argv[0]);
        return 2;
    }
    if (argc == 2) {
        if (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0) {
            print_usage(stdout, argv[0]);
            return 0;
        }
        
        char *end;
        errno = 0;
        long value = strtol(argv[1], &end, 10);
        if (errno != 0 || end == argv[1] || *end != '\0' ||
            value < 1 || value > MAX_DURATION) {
            fprintf(stderr, "%s: invalid duration '%s' (expected 1-%d seconds)\n",
                    argv[0], argv[1], MAX_DURATION);
            print_usage(stderr, argv[0]);
            return 2;
        }
        duration = (int)value;
    }
    
    printf("=== PREEMPT_RT KERNEL DEMO ===\n");
    printf("Test duration: %d seconds\n", duration);
    printf("To stop early, press Ctrl+C\n\n");
    
    // Detect RT CPU configuration
    detect_rt_cpu_config();
    
    // Display system information
    print_system_info();
    
    // Room for every sample of the run. Allocated and written to here, before
    // the memory is locked and the measurement starts, so that the
    // measurement thread never takes a page fault on it.
    stats.sample_capacity = sample_capacity_for(duration);
    size_t samples_size = (size_t)stats.sample_capacity * sizeof(stats.latency_samples[0]);
    stats.latency_samples = malloc(samples_size);
    if (!stats.latency_samples) {
        fprintf(stderr, "%s: cannot allocate %zu bytes for the samples: %s\n",
                argv[0], samples_size, strerror(errno));
        return 1;
    }
    memset(stats.latency_samples, 0, samples_size);
    
    // Setup RT environment
    setup_rt_environment();
    
    // Register signal handlers
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = signal_handler;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    
    // Have the signals delivered to the main thread only, so they do not cut
    // short the timed sleeps in the measurement thread. New threads inherit
    // the mask set here.
    sigset_t stop_signals, previous_mask;
    sigemptyset(&stop_signals);
    sigaddset(&stop_signals, SIGINT);
    sigaddset(&stop_signals, SIGTERM);
    pthread_sigmask(SIG_BLOCK, &stop_signals, &previous_mask);
    
    // Start load threads
    printf("Starting %d load threads...\n", LOAD_THREADS);
    for (int i = 0; i < LOAD_THREADS; i++) {
        thread_ids[i] = i;
        int err = create_thread(&load_threads[i], load_thread, &thread_ids[i]);
        if (err != 0) {
            fprintf(stderr, "pthread_create load_thread: %s\n", strerror(err));
            set_flag(&should_exit);
            for (int j = 0; j < i; j++) {
                pthread_join(load_threads[j], NULL);
            }
            return 1;
        }
    }
    
    // Start real-time thread
    printf("Starting RT measurement thread...\n\n");
    int err = create_thread(&rt_thread_id, rt_thread, NULL);
    if (err != 0) {
        fprintf(stderr, "pthread_create rt_thread: %s\n", strerror(err));
        set_flag(&should_exit);
        for (int i = 0; i < LOAD_THREADS; i++) {
            pthread_join(load_threads[i], NULL);
        }
        return 1;
    }
    
    pthread_sigmask(SIG_SETMASK, &previous_mask, NULL);
    
    // Wait for the specified duration, a signal, or until all samples are
    // collected, whichever comes first
    struct timespec now, deadline;
    clock_gettime(CLOCK_MONOTONIC, &deadline);
    deadline.tv_sec += duration;
    while (!flag_is_set(&should_exit) && !flag_is_set(&rt_thread_done)) {
        clock_gettime(CLOCK_MONOTONIC, &now);
        if (timespec_to_ns(&now) >= timespec_to_ns(&deadline)) break;
        struct timespec poll_interval = {0, 50000000}; // 50ms
        nanosleep(&poll_interval, NULL);
    }
    if (received_signal) {
        printf("\nReceived signal %d, stopping...\n", (int)received_signal);
    }
    set_flag(&should_exit);
    
    // Wait for all threads to finish
    printf("Stopping threads...\n");
    pthread_join(rt_thread_id, NULL);
    
    for (int i = 0; i < LOAD_THREADS; i++) {
        pthread_join(load_threads[i], NULL);
    }
    
    // Calculate and display statistics
    calculate_statistics();
    free(stats.latency_samples);
    
    printf("\nTest completed.\n");
    return 0;
}
