// Unit tests for the kernel command line parsing in rt_demo.c.
// The program is included as a whole, with its main() renamed out of the way.

#define main rt_demo_main
#include "rt_demo.c"
#undef main

static int failures = 0;

static void expect_cpus(const char *what, const int *got, int got_count,
                        const int *want, int want_count) {
    int ok = (got_count == want_count);
    for (int i = 0; ok && i < want_count; i++) {
        if (got[i] != want[i]) ok = 0;
    }
    if (ok) {
        printf("ok   %s\n", what);
        return;
    }
    failures++;
    printf("FAIL %s\n     got:", what);
    for (int i = 0; i < got_count; i++) printf(" %d", got[i]);
    printf("\n     want:");
    for (int i = 0; i < want_count; i++) printf(" %d", want[i]);
    printf("\n");
}

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))

static void check_list(const char *list, const int *want, int want_count) {
    int cpus[MAX_CPUS];
    int count = -1;
    char what[128];

    snprintf(what, sizeof(what), "cpu list \"%.100s\"", list);
    parse_cpu_list(list, cpus, &count);
    expect_cpus(what, cpus, count, want, want_count);
}

static void test_cpu_lists(void) {
    const int single[] = { 3 };
    const int pair[] = { 14, 15 };
    const int range[] = { 2, 3, 4, 5 };
    const int mixed[] = { 0, 2, 3, 4, 9 };
    const int stride[] = { 0, 1, 4, 5, 8, 9 };

    check_list("3", single, COUNT(single));
    check_list("14,15", pair, COUNT(pair));
    check_list("14-15", pair, COUNT(pair));
    check_list("14-15\n", NULL, 0);                     // callers strip the newline
    check_list("2-5", range, COUNT(range));
    check_list("0,2-4,9", mixed, COUNT(mixed));
    check_list("managed_irq,domain,14,15", pair, COUNT(pair));
    check_list("managed_irq,domain,2-5", range, COUNT(range));
    check_list("nohz,domain,14-15", pair, COUNT(pair));
    check_list("0-11:2/4", stride, COUNT(stride));
    check_list("2,2-5,3", range, COUNT(range));         // duplicates collapse
    check_list("", NULL, 0);
    check_list("5-2", NULL, 0);                         // reversed range
    check_list("1-", NULL, 0);
    check_list("0-3:0/2", NULL, 0);                     // bad stride
    check_list("99999999999999999999", NULL, 0);        // out of range
    check_list("0-99999", NULL, 0);                     // beyond cpu_set_t

    // "N" is the last CPU and "all" is every CPU, as in the kernel's lists.
    // The tests pretend to run on an 8-CPU machine.
    const int from2[] = { 2, 3, 4, 5, 6, 7 };
    const int last[] = { 7 };
    const int all8[] = { 0, 1, 2, 3, 4, 5, 6, 7 };
    const int even8[] = { 0, 2, 4, 6 };
    const int ends[] = { 0, 7 };
    const int single0[] = { 0 };

    last_cpu_override = 7;
    check_list("2-N", from2, COUNT(from2));
    check_list("N", last, COUNT(last));
    check_list("N-N", last, COUNT(last));
    check_list("0,N", ends, COUNT(ends));
    check_list("0-N:1/2", even8, COUNT(even8));
    check_list("all", all8, COUNT(all8));
    check_list("ALL", all8, COUNT(all8));               // the kernel ignores case here
    check_list("all:1/2", even8, COUNT(even8));
    check_list("managed_irq,domain,2-N", from2, COUNT(from2));
    check_list("nohz,all", all8, COUNT(all8));
    check_list("n", NULL, 0);                           // only the capital letter
    check_list("2-n", NULL, 0);
    check_list("N2", NULL, 0);
    check_list("allx", NULL, 0);
    check_list("9-N", NULL, 0);                         // starts after the last CPU
    check_list("3:1/2", NULL, 0);                       // a stride needs a range
    // Leading zeros are allowed and the number stays decimal, as in the
    // kernel: "010" is CPU 10, not 8.
    const int ten[] = { 10 };
    check_list("02-05", range, COUNT(range));
    check_list("010", ten, COUNT(ten));
    check_list("0-011:02/04", stride, COUNT(stride));
    // White space is not skipped anywhere. The kernel's parser skips it
    // around an element (" 2-5", as in the sysfs files that end in a
    // newline), but a list gets here only as the value of a parameter of
    // /proc/cmdline, which find_cmdline_param() cuts at white space: there
    // is none to skip.
    check_list(" 2-5", NULL, 0);
    check_list("\t2-5", NULL, 0);
    check_list("2-5 ", NULL, 0);
    check_list("0, 7", single0, COUNT(single0));
    // Numbers are digits only: no sign and no white space in front of
    // them, which strtol() would accept and the kernel does not
    check_list("2- 5", NULL, 0);
    check_list("2--5", NULL, 0);
    check_list("2-+5", NULL, 0);
    check_list("+2-5", NULL, 0);
    check_list("-5", NULL, 0);
    check_list("2-0x5", NULL, 0);
    check_list("0-7:+1/2", NULL, 0);
    check_list("0-7:1/+2", NULL, 0);
    check_list("0-7: 1/2", NULL, 0);
    check_list("0-7:1/ 2", NULL, 0);
    check_list("0,+3,7", ends, COUNT(ends));            // only the bad element is dropped
    check_list("0,2- 5,7", ends, COUNT(ends));
    last_cpu_override = 99999;
    check_list("0-N", NULL, 0);                         // beyond cpu_set_t
    last_cpu_override = -1;

    // Without the override the machine's own last CPU is used.
    {
        int own[MAX_CPUS];
        int own_count = 0;
        int want = last_possible_cpu();
        parse_cpu_list("N", own, &own_count);
        if (want >= 0 && own_count == 1 && own[0] == want) {
            printf("ok   cpu list \"N\" is CPU %d here\n", want);
        } else {
            failures++;
            printf("FAIL cpu list \"N\": count %d, last possible CPU %d\n", own_count, want);
        }
    }

    // A list longer than the table is cut at MAX_CPUS, not overrun.
    int cpus[MAX_CPUS];
    int count = 0;
    parse_cpu_list("0-1000", cpus, &count);
    if (count == MAX_CPUS && cpus[MAX_CPUS - 1] == MAX_CPUS - 1) {
        printf("ok   cpu list \"0-1000\" capped at %d\n", MAX_CPUS);
    } else {
        failures++;
        printf("FAIL cpu list \"0-1000\": count %d\n", count);
    }
}

static void check_param(const char *cmdline, const char *name, const char *want) {
    char *got = find_cmdline_param(cmdline, name);
    int ok = (got == NULL && want == NULL) ||
             (got != NULL && want != NULL && strcmp(got, want) == 0);

    if (ok) {
        printf("ok   %s in \"%.60s\"\n", name, cmdline);
    } else {
        failures++;
        printf("FAIL %s in \"%s\": got \"%s\", want \"%s\"\n", name, cmdline,
               got ? got : "(null)", want ? want : "(null)");
    }
    free(got);
}

static void check_last_cpu(const char *possible, int want) {
    int got = last_cpu_in_list(possible);

    if (got == want) {
        printf("ok   last CPU of \"%s\"\n", possible);
    } else {
        failures++;
        printf("FAIL last CPU of \"%s\": got %d, want %d\n", possible, got, want);
    }
}

// The format of /sys/devices/system/cpu/possible
static void test_last_cpu(void) {
    check_last_cpu("0-5\n", 5);
    check_last_cpu("0\n", 0);
    check_last_cpu("0-255", 255);
    check_last_cpu("0,2-3\n", 3);
    check_last_cpu("", -1);
    check_last_cpu("\n", -1);
    check_last_cpu("junk", -1);
}

static void test_params(void) {
    check_param("ro quiet isolcpus=2-5 splash", "isolcpus", "2-5");
    check_param("isolcpus=2-5 ro", "isolcpus", "2-5");
    check_param("ro nohz_full=14,15", "nohz_full", "14,15");      // last parameter
    check_param("ro nohz_full=14,15\n", "nohz_full", "14,15");    // as read from /proc
    check_param("ro quiet", "isolcpus", NULL);
    check_param("ro my_isolcpus=1 quiet", "isolcpus", NULL);      // not a whole name
    check_param("ro isolcpus quiet", "isolcpus", NULL);           // no value
    check_param("ro rcu_nocb_poll rcu_nocbs=3", "rcu_nocbs", "3");
    check_param("", "isolcpus", NULL);
    // The kernel treats '-' and '_' in parameter names as the same character.
    check_param("ro rcu-nocbs=3 quiet", "rcu_nocbs", "3");
    check_param("ro nohz-full=2-N", "nohz_full", "2-N");
    check_param("ro nohz_full=2-5", "nohz-full", "2-5");
    check_param("ro nohzXfull=2-5", "nohz_full", NULL);
    check_param("ro isolcpus=managed_irq,2-5", "isolcpus", "managed_irq,2-5");  // values keep their dashes
}

static void test_cmdline(void) {
    // The command line from the README, with nohz_full as the last parameter
    // and a CPU list longer than 64 characters.
    const char *cmdline =
        "BOOT_IMAGE=/boot/vmlinuz root=UUID=d1eec41d skew_tick=1 rcu_nocb_poll "
        "rcu_nocbs=14,15 nohz=on kthread_cpus=14,15 "
        "irqaffinity=0,1,2,3,4,5,6,7,8,9,10,11,12,13 "
        "isolcpus=managed_irq,domain,14,15 quiet "
        "nohz_full=0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29";
    const int pair[] = { 14, 15 };
    int all30[30];
    cpu_config_t config;

    for (int i = 0; i < 30; i++) all30[i] = i;
    memset(&config, 0, sizeof(config));
    parse_rt_cmdline(cmdline, &config);
    expect_cpus("cmdline: isolcpus", config.isolated_cpus, config.isolated_count, pair, 2);
    expect_cpus("cmdline: rcu_nocbs", config.rcu_nocbs_cpus, config.rcu_nocbs_count, pair, 2);
    expect_cpus("cmdline: nohz_full", config.nohz_full_cpus, config.nohz_full_count, all30, 30);

    const int from2[] = { 2, 3 };
    const int all4[] = { 0, 1, 2, 3 };
    last_cpu_override = 3;
    parse_rt_cmdline("ro isolcpus=domain,2-N rcu-nocbs=all nohz-full=2-N", &config);
    last_cpu_override = -1;
    expect_cpus("cmdline: isolcpus with N", config.isolated_cpus, config.isolated_count, from2, 2);
    expect_cpus("cmdline: rcu-nocbs=all", config.rcu_nocbs_cpus, config.rcu_nocbs_count, all4, 4);
    expect_cpus("cmdline: nohz-full with N", config.nohz_full_cpus, config.nohz_full_count, from2, 2);

    parse_rt_cmdline("ro quiet", &config);
    expect_cpus("cmdline: nothing configured", config.isolated_cpus,
                config.isolated_count + config.rcu_nocbs_count + config.nohz_full_count, NULL, 0);
}

static void check_capacity(int duration, int want) {
    int got = sample_capacity_for(duration);

    if (got == want) {
        printf("ok   sample buffer for %d s\n", duration);
    } else {
        failures++;
        printf("FAIL sample buffer for %d s: got %d samples, want %d\n", duration, got, want);
    }
}

// The sample buffer has room for the whole requested duration (one sample
// per millisecond plus a second of slack), up to an hour.
static void test_sample_capacity(void) {
    check_capacity(1, 2000);
    check_capacity(10, 11000);
    check_capacity(30, 31000);
    check_capacity(60, 61000);
    check_capacity(MAX_BUFFER_SECONDS, (MAX_BUFFER_SECONDS + 1) * 1000);
    check_capacity(MAX_BUFFER_SECONDS + 1, (MAX_BUFFER_SECONDS + 1) * 1000);
    check_capacity(MAX_DURATION, (MAX_BUFFER_SECONDS + 1) * 1000);
}

static void check_ns(const char *what, long long got, long long want) {
    if (got == want) {
        printf("ok   %s\n", what);
    } else {
        failures++;
        printf("FAIL %s: got %lld, want %lld\n", what, got, want);
    }
}

static void check_add(const char *what, time_t sec, long nsec, long long add,
                      time_t want_sec, long want_nsec) {
    struct timespec ts = { sec, nsec };

    timespec_add_ns(&ts, add);
    if (ts.tv_sec == want_sec && ts.tv_nsec == want_nsec) {
        printf("ok   %s\n", what);
    } else {
        failures++;
        printf("FAIL %s: got %lld.%09ld, want %lld.%09ld\n", what,
               (long long)ts.tv_sec, ts.tv_nsec, (long long)want_sec, want_nsec);
    }
}

// The measurement loop keeps an absolute wake-up time and advances it by
// one period per sample: the result has to stay normalised (0 <= tv_nsec <
// one second) and differences have to be right across second boundaries.
static void test_timespec(void) {
    check_add("add within a second", 5, 1000, 1000000, 5, 1001000);
    check_add("add up to a second boundary", 5, 999000000, 1000000, 6, 0);
    check_add("add across a second boundary", 5, 999500000, 1000000, 6, 500000);
    check_add("add more than a second", 5, 600000000, 2500000000LL, 8, 100000000);
    check_add("add nothing", 5, 999999999, 0, 5, 999999999);
    check_add("add at a large uptime", 4000000000LL, 999999999, 1, 4000000001LL, 0);

    struct timespec a = { 10, 100 }, b = { 9, 999999900 }, c = { 12, 50 };
    check_ns("difference across a second boundary", timespec_diff_ns(&a, &b), 200);
    check_ns("negative difference", timespec_diff_ns(&b, &a), -200);
    check_ns("difference of equal times", timespec_diff_ns(&a, &a), 0);
    check_ns("difference of more than a second", timespec_diff_ns(&c, &b), 2000000150LL);

    // A thousand 1 ms periods are exactly one second, with no drift
    struct timespec next = { 7, 123456789 };
    for (int i = 0; i < 1000; i++) timespec_add_ns(&next, PERIOD_NS);
    struct timespec first = { 7, 123456789 };
    check_ns("1000 periods", timespec_diff_ns(&next, &first), NSEC_PER_SEC);

    // After a wake-up that came late by several periods the next wake-up
    // time is the first period boundary still in the future
    struct timespec wake = { 3, 999000000 }, now = { 4, 2500000 };
    check_ns("periods missed", next_period(&wake, &now), 3);
    check_ns("next wake-up after a long delay", timespec_diff_ns(&wake, &now), 500000);
    struct timespec wake2 = { 3, 0 }, now2 = { 3, 400000 };
    check_ns("no period missed", next_period(&wake2, &now2), 0);
    check_ns("next wake-up after a short delay", timespec_diff_ns(&wake2, &now2), 600000);
    struct timespec wake3 = { 3, 0 }, now3 = { 3, 1000000 };
    check_ns("woken exactly one period late", next_period(&wake3, &now3), 1);
    check_ns("next wake-up is a full period away", timespec_diff_ns(&wake3, &now3), 1000000);
}

int main(void) {
    test_timespec();
    test_sample_capacity();
    test_cpu_lists();
    test_last_cpu();
    test_params();
    test_cmdline();

    if (failures) {
        printf("%d test(s) failed\n", failures);
        return 1;
    }
    printf("All tests passed\n");
    return 0;
}
