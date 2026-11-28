/*
 * Anything OS - system information tests.
 *
 * Two kinds of check, and both matter:
 *
 *   1. the parsers, driven with fixed buffers, so the edge cases are actually
 *      exercised instead of whatever this machine's load happens to be;
 *   2. the live readers, asserting only properties that must hold on any Linux
 *      box (total > 0, used + available == total, percentages in range).
 *
 * The second group would be a poor test if it asserted exact numbers, because
 * a test that only passes on the machine it was written on is not a test.
 */
#include "sysinfo.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static int failures, checks;

static void ok(int cond, const char *what) {
    checks++;
    if (cond) printf("  ok   %s\n", what);
    else { printf("  FAIL %s\n", what); failures++; }
}

static int near(double a, double b, double eps) {
    return fabs(a - b) <= eps;
}

int main(void) {
    printf("system information tests\n\n");

    printf("meminfo parsing\n");
    {
        /* A modern kernel's meminfo, including the fields that matter and
         * enough other lines that a naive scanner would be caught out. */
        const char *buf =
            "MemTotal:       16316300 kB\n"
            "MemFree:          402188 kB\n"
            "MemAvailable:    9430216 kB\n"
            "Buffers:          120684 kB\n"
            "Cached:          7120444 kB\n"
            "SwapCached:            0 kB\n"
            "SwapTotal:       8388604 kB\n"
            "SwapFree:        8388604 kB\n";
        SysMem m;
        ok(sys_parse_meminfo(buf, &m) == 1, "a well-formed meminfo parses");
        ok(m.total_kb == 16316300ull, "MemTotal read");
        ok(m.available_kb == 9430216ull, "MemAvailable read");
        ok(m.swap_total_kb == 8388604ull, "SwapTotal read");
        /* used is total - available, not total - free: cache is reclaimable and
         * counting it as used is the classic "my RAM is full" bug. */
        ok(m.used_kb == 16316300ull - 9430216ull,
           "used excludes reclaimable cache");
        ok(near(m.used_pct, 42.20, 0.05), "used percentage is derived");
    }

    printf("\nmeminfo without MemAvailable (pre-3.14 kernels)\n");
    {
        const char *buf =
            "MemTotal:        1000000 kB\n"
            "MemFree:          200000 kB\n"
            "Buffers:           50000 kB\n"
            "Cached:           150000 kB\n";
        SysMem m;
        ok(sys_parse_meminfo(buf, &m) == 1, "an old-style meminfo parses");
        ok(m.available_kb == 400000ull,
           "available falls back to free + buffers + cached");
    }

    printf("\nmalformed input is rejected, not guessed at\n");
    {
        SysMem m;
        ok(sys_parse_meminfo("this is not meminfo\n", &m) == 0,
           "a file with no MemTotal is rejected");
        CpuSampler s;
        ok(sys_parse_stat("", NULL) == 0, "an empty stat buffer is rejected");
        (void)s;
    }

    printf("\nload average parsing\n");
    {
        SysCpu c;
        memset(&c, 0, sizeof c);
        ok(sys_parse_loadavg("0.42 0.61 0.55 2/812 4401\n", &c) == 1,
           "loadavg parses");
        ok(near(c.load1, 0.42, 1e-9) && near(c.load15, 0.55, 1e-9),
           "all three figures read");
    }

    printf("\ncpu counter parsing\n");
    {
        /* The aggregate line plus a per-core line after it: only the aggregate
         * may be used, or the CPU count would be folded into the figures. */
        const char *buf =
            "cpu  1000 200 300 5000 400 50 25 10 0 0\n"
            "cpu0 500 100 150 2500 200 25 12 5 0 0\n";
        SysCpu c;
        ok(sys_parse_stat(buf, &c) == 1, "aggregate cpu line parses");
        ok(c.total == 1000ull + 200 + 300 + 5000 + 400 + 50 + 25 + 10,
           "total sums every field including iowait and steal");
        ok(c.busy == c.total - 5000ull - 400ull,
           "idle and iowait are excluded from busy");
        ok(near(c.busy_pct, 100.0 * 1585.0 / 6985.0, 0.001),
           "busy percentage is derived from the counters");
    }

    printf("\nos-release parsing\n");
    {
        char d[64];
        const char *buf =
            "PRETTY_NAME=\"Anything OS 0.4 (live)\"\n"
            "NAME=\"Anything OS\"\n"
            "ID=anything\n";
        ok(sys_parse_osrelease(buf, d, sizeof d) == 1, "PRETTY_NAME found");
        ok(!strcmp(d, "Anything OS 0.4 (live)"), "quotes are stripped");

        const char *plain = "PRETTY_NAME=Debian GNU/Linux 12 (bookworm)\n";
        ok(sys_parse_osrelease(plain, d, sizeof d) == 1, "unquoted form parses");
        ok(!strcmp(d, "Debian GNU/Linux 12 (bookworm)"), "unquoted value read");

        ok(sys_parse_osrelease("ID=debian\n", d, sizeof d) == 0,
           "a file with no PRETTY_NAME is rejected");
    }

    printf("\nlive readers on this machine\n");
    {
        SysIdentity id;
        ok(sys_identity(&id) == 1, "identity reads");
        ok(id.sysname[0] != 0, "sysname is populated");
        ok(id.release[0] != 0, "kernel release is populated");
        ok(id.cpus > 0, "a positive processor count");
        ok(id.uptime_s >= 0, "uptime is not negative");
        printf("       %s %s on %s, %s, %d cpus\n",
               id.sysname, id.release, id.hostname, id.machine, id.cpus);
        printf("       distro: %s   variant: %s\n", id.distro, id.variant);
    }

    {
        SysMem m;
        ok(sys_mem(&m) == 1, "memory reads");
        ok(m.total_kb > 0, "memory total is positive");
        ok(m.used_kb + m.available_kb == m.total_kb,
           "used + available accounts for the whole of memory");
        ok(m.used_pct >= 0.0 && m.used_pct <= 100.0,
           "memory percentage is in range");
        char s[32];
        sys_fmt_bytes(m.total_kb * 1024ull, s, sizeof s);
        printf("       memory: %s total, %.0f%% used\n", s, m.used_pct);
    }

    {
        SysDisk d;
        ok(sys_disk("/", &d) == 1, "the root filesystem reports");
        ok(d.total_b > 0, "filesystem total is positive");
        ok(d.used_pct >= 0.0 && d.used_pct <= 100.0,
           "filesystem percentage is in range");
        char s[32];
        sys_fmt_bytes(d.total_b, s, sizeof s);
        printf("       root: %s, %.0f%% used\n", s, d.used_pct);
        ok(sys_disk("/definitely/not/a/mount", &d) == 0,
           "a path that does not exist is rejected, not guessed");
    }

    printf("\nthe cpu sampler reports an interval, not the since-boot average\n");
    {
        CpuSampler s;
        sys_cpu_sampler_init(&s);
        double pct = -1;
        SysCpu raw;

        /* The first call has no previous sample to subtract, so it must say so
         * rather than present the boot average as current usage. */
        int measured = sys_cpu_usage(&s, &pct, &raw);
        ok(measured == 0, "the first sample reports no interval");
        ok(pct >= 0.0 && pct <= 100.0, "the first figure is still in range");

        /* Burn a little CPU so the second sample has a real difference to
         * measure. A spin loop is fine here: it is bounded and it is the point
         * of the test. */
        volatile unsigned long spin = 0;
        for (unsigned long k = 0; k < 40000000UL; k++) spin += k;

        measured = sys_cpu_usage(&s, &pct, &raw);
        ok(measured == 1, "the second sample reports a measured interval");
        ok(pct >= 0.0 && pct <= 100.0, "the measured figure is in range");
        printf("       measured %.1f%% across the interval\n", pct);
    }

    printf("\nbattery reports absence honestly\n");
    {
        int b = sys_battery_pct();
        ok(b == -1 || (b >= 0 && b <= 100),
           "battery is a percentage or -1 for no battery");
        printf("       battery: %s\n",
               b < 0 ? "none (reported as -1, not as 100%)" : "present");
    }

    printf("\nformatting\n");
    {
        char s[32];
        sys_fmt_bytes(0, s, sizeof s);             ok(!strcmp(s, "0 B"),   "0 bytes");
        sys_fmt_bytes(999, s, sizeof s);           ok(!strcmp(s, "999 B"), "under 1 KB");
        sys_fmt_bytes(1500, s, sizeof s);          ok(!strcmp(s, "1.5 KB"),"1.5 KB");
        sys_fmt_bytes(512000000ull, s, sizeof s);  ok(!strcmp(s, "512 MB"),"512 MB");
        sys_fmt_bytes(1400000000ull, s, sizeof s); ok(!strcmp(s, "1.4 GB"),"1.4 GB");
        sys_fmt_bytes(3200000000000ull, s, sizeof s);
        ok(!strcmp(s, "3.2 TB"), "3.2 TB");

        sys_fmt_uptime(51, s, sizeof s);     ok(!strcmp(s, "51s"),   "51 seconds");
        sys_fmt_uptime(7931, s, sizeof s);   ok(!strcmp(s, "2h 12m"),"2 hours");
        sys_fmt_uptime(277200, s, sizeof s); ok(!strcmp(s, "3d 5h"), "3 days");
    }

    printf("\n%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
