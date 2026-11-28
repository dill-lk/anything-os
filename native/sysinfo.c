/*
 * Anything OS - real system information. Implementation.
 *
 * Every value crossing this interface came from the kernel or from a file the
 * kernel maintains. Where a value is genuinely unavailable (a VM has no
 * battery) the reader returns a sentinel and the caller must present "no
 * battery" rather than a made-up figure.
 */
#include "sysinfo.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>

/* ------------------------------------------------------------ small utils */

static int read_file(const char *path, char *buf, size_t n) {
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    size_t got = fread(buf, 1, n - 1, f);
    fclose(f);
    buf[got] = 0;
    return 1;
}

/* ------------------------------------------------------------- parse layer */

int sys_parse_meminfo(const char *buf, SysMem *out) {
    if (!buf || !out) return 0;
    memset(out, 0, sizeof *out);

    const char *p = buf;
    int seen_total = 0, seen_avail = 0;
    while (p && *p) {
        unsigned long long v = 0;
        if (sscanf(p, "MemTotal: %llu kB", &v) == 1) { out->total_kb = v; seen_total = 1; }
        else if (sscanf(p, "MemFree: %llu kB", &v) == 1) { out->free_kb = v; }
        else if (sscanf(p, "MemAvailable: %llu kB", &v) == 1) { out->available_kb = v; seen_avail = 1; }
        else if (sscanf(p, "Buffers: %llu kB", &v) == 1) { out->buffers_kb = v; }
        else if (sscanf(p, "Cached: %llu kB", &v) == 1) { out->cached_kb = v; }
        else if (sscanf(p, "SwapTotal: %llu kB", &v) == 1) { out->swap_total_kb = v; }
        else if (sscanf(p, "SwapFree: %llu kB", &v) == 1) { out->swap_free_kb = v; }
        p = strchr(p, '\n');
        if (p) p++;
    }

    if (!seen_total) return 0;

    /* Kernels before 3.14 have no MemAvailable. Fall back to free + buffers +
     * cached, which is the estimate those kernels shipped with, so an old
     * kernel reports a sane number instead of 0% used. */
    if (!seen_avail)
        out->available_kb = out->free_kb + out->buffers_kb + out->cached_kb;

    if (out->available_kb > out->total_kb) out->available_kb = out->total_kb;
    out->used_kb = out->total_kb - out->available_kb;
    out->used_pct = out->total_kb
        ? 100.0 * (double)out->used_kb / (double)out->total_kb : 0.0;
    return 1;
}

int sys_parse_loadavg(const char *buf, SysCpu *out) {
    if (!buf || !out) return 0;
    double a, b, c;
    if (sscanf(buf, "%lf %lf %lf", &a, &b, &c) != 3) return 0;
    out->load1 = a; out->load5 = b; out->load15 = c;
    return 1;
}

int sys_parse_stat(const char *buf, SysCpu *out) {
    if (!buf || !out) return 0;
    /* The first line is "cpu  user nice system idle iowait irq softirq steal
     * guest guest_nice". Only the first eight are wanted: guest time is
     * already counted inside user/nice, so adding it would double-count. */
    const char *p = buf;
    if (strncmp(p, "cpu ", 4) != 0 && strncmp(p, "cpu\t", 4) != 0) {
        p = strstr(p, "\ncpu ");
        if (!p) return 0;
        p++;
    }
    unsigned long long u = 0, n = 0, s = 0, i = 0, w = 0, q = 0, sq = 0, st = 0;
    int got = sscanf(p, "cpu %llu %llu %llu %llu %llu %llu %llu %llu",
                     &u, &n, &s, &i, &w, &q, &sq, &st);
    if (got < 4) return 0;
    out->user = u; out->nice = n; out->system = s; out->idle = i;
    out->iowait = w; out->irq = q; out->softirq = sq; out->steal = st;
    out->total = u + n + s + i + w + q + sq + st;
    out->busy = out->total - i - w;   /* iowait is idle-for-the-CPU */
    out->busy_pct = out->total
        ? 100.0 * (double)out->busy / (double)out->total : 0.0;
    return 1;
}

int sys_parse_osrelease(const char *buf, char *distro, size_t n) {
    if (!buf || !distro || n == 0) return 0;
    const char *p = buf;
    while (p && *p) {
        if (!strncmp(p, "PRETTY_NAME=", 12)) {
            const char *q = p + 12;
            size_t k = 0;
            if (*q == '"') {
                q++;
                while (*q && *q != '"' && k + 1 < n) distro[k++] = *q++;
            } else {
                while (*q && *q != '\n' && k + 1 < n) distro[k++] = *q++;
            }
            distro[k] = 0;
            return k > 0;
        }
        p = strchr(p, '\n');
        if (p) p++;
    }
    return 0;
}

/* ---------------------------------------------------------------- identity */

int sys_identity(SysIdentity *out) {
    if (!out) return 0;
    memset(out, 0, sizeof *out);

    struct utsname u;
    if (uname(&u) == 0) {
        snprintf(out->sysname, sizeof out->sysname, "%s", u.sysname);
        snprintf(out->release, sizeof out->release, "%s", u.release);
        snprintf(out->machine, sizeof out->machine, "%s", u.machine);
        snprintf(out->hostname, sizeof out->hostname, "%s", u.nodename);
    }

    char buf[4096];
    if (read_file("/etc/os-release", buf, sizeof buf))
        sys_parse_osrelease(buf, out->distro, sizeof out->distro);
    if (!out->distro[0])
        snprintf(out->distro, sizeof out->distro, "%s", out->sysname);

    if (read_file("/etc/anything/variant", buf, sizeof buf)) {
        char *nl = strchr(buf, '\n');
        if (nl) *nl = 0;
        snprintf(out->variant, sizeof out->variant, "%s", buf);
    } else {
        /* Not an Anything image: this is the desktop running on a dev host.
         * Saying so is more useful than pretending it is a live medium. */
        snprintf(out->variant, sizeof out->variant, "host");
    }

    if (read_file("/proc/uptime", buf, sizeof buf)) {
        double up = 0;
        if (sscanf(buf, "%lf", &up) == 1) out->uptime_s = (long)up;
    }

    long n = sysconf(_SC_NPROCESSORS_ONLN);
    out->cpus = n > 0 ? (int)n : 0;
    return 1;
}

/* --------------------------------------------------------------------- CPU */

int sys_cpu(SysCpu *out) {
    if (!out) return 0;
    memset(out, 0, sizeof *out);

    char buf[8192];
    int got = 0;

    if (read_file("/proc/stat", buf, sizeof buf))
        got |= sys_parse_stat(buf, out);

    if (read_file("/proc/loadavg", buf, sizeof buf))
        sys_parse_loadavg(buf, out);

    /* The model name lives in /proc/cpuinfo on x86; on ARM it is the SoC line
     * or nothing at all. Missing is fine - the panel shows what it has. */
    if (read_file("/proc/cpuinfo", buf, sizeof buf)) {
        const char *p = strstr(buf, "model name");
        if (!p) p = strstr(buf, "Hardware");
        if (p) {
            p = strchr(p, ':');
            if (p) {
                p++;
                while (*p == ' ' || *p == '\t') p++;
                size_t k = 0;
                while (*p && *p != '\n' && k + 1 < sizeof out->model)
                    out->model[k++] = *p++;
                out->model[k] = 0;
            }
        }
    }
    return got;
}

/* ------------------------------------------------------------------ memory */

int sys_mem(SysMem *out) {
    char buf[8192];
    if (!read_file("/proc/meminfo", buf, sizeof buf)) return 0;
    return sys_parse_meminfo(buf, out);
}

/* ----------------------------------------------------------------- storage */

int sys_disk(const char *path, SysDisk *out) {
    if (!out) return 0;
    memset(out, 0, sizeof *out);
    if (!path || !*path) path = "/";

    struct statvfs v;
    if (statvfs(path, &v) != 0) return 0;

    /* f_frsize is the fragment size, which is what f_blocks is counted in.
     * Using f_bsize here is a common bug: on ext4 they usually agree, on other
     * filesystems they do not, and the figure comes out wrong by a factor. */
    unsigned long long frs = v.f_frsize ? v.f_frsize : v.f_bsize;
    out->total_b = (unsigned long long)v.f_blocks * frs;
    out->free_b  = (unsigned long long)v.f_bfree  * frs;
    out->avail_b = (unsigned long long)v.f_bavail * frs;

    /* Used is total minus free, which includes the root reserve. Percent used
     * is reported against the space a normal user can reach, so it cannot
     * exceed 100% just because root keeps 5% back. */
    unsigned long long used = out->total_b - out->free_b;
    unsigned long long denom = used + out->avail_b;
    out->used_pct = denom ? 100.0 * (double)used / (double)denom : 0.0;

    snprintf(out->mount, sizeof out->mount, "%s", path);
    return 1;
}

/* -------------------------------------------------------------------- misc */

int sys_battery_pct(void) {
    /* Walk the power supplies; a machine can have more than one, and the one
     * flagged as a battery is the one that matters. */
    int i;
    for (i = 0; i < 8; i++) {
        char dir[64], path[128], buf[256];
        snprintf(dir, sizeof dir, "/sys/class/power_supply/BAT%d", i);
        if (access(dir, F_OK) != 0) {
            if (i == 0) return -1;    /* no BAT0 means no battery at all */
            break;
        }
        snprintf(path, sizeof path, "%s/capacity", dir);
        if (read_file(path, buf, sizeof buf)) {
            int pct = atoi(buf);
            if (pct >= 0 && pct <= 100) return pct;
        }
    }
    return -1;
}

int sys_on_ac(void) {
    int i;
    for (i = 0; i < 8; i++) {
        char dir[64], path[128], buf[256];
        snprintf(dir, sizeof dir, "/sys/class/power_supply/A%d", i);
        if (access(dir, F_OK) != 0) {
            snprintf(dir, sizeof dir, "/sys/class/power_supply/AC%d", i);
            if (access(dir, F_OK) != 0) {
                if (i == 0) return -1;
                break;
            }
        }
        snprintf(path, sizeof path, "%s/online", dir);
        if (read_file(path, buf, sizeof buf)) return atoi(buf) ? 1 : 0;
    }
    return -1;
}

/* -------------------------------------------------------------- formatting */

void sys_fmt_bytes(unsigned long long b, char *out, size_t n) {
    /* Decimal units, because that is what storage is sold in - a 512 GB disk
     * that reports "477 GB" is not a bug in the disk. */
    static const char *u[] = { "B", "KB", "MB", "GB", "TB", "PB" };
    double v = (double)b;
    int i = 0;
    while (v >= 1000.0 && i < 5) { v /= 1000.0; i++; }
    if (i == 0) snprintf(out, n, "%.0f %s", v, u[i]);
    else if (v < 10.0) snprintf(out, n, "%.1f %s", v, u[i]);
    else snprintf(out, n, "%.0f %s", v, u[i]);
}

void sys_fmt_uptime(long seconds, char *out, size_t n) {
    if (seconds < 0) seconds = 0;
    long d = seconds / 86400;
    long h = (seconds % 86400) / 3600;
    long m = (seconds % 3600) / 60;
    long s = seconds % 60;
    if (d > 0)      snprintf(out, n, "%ldd %ldh", d, h);
    else if (h > 0) snprintf(out, n, "%ldh %ldm", h, m);
    else if (m > 0) snprintf(out, n, "%ldm %lds", m, s);
    else            snprintf(out, n, "%lds", s);
}

/* ------------------------------------------------------- live CPU sampler */

void sys_cpu_sampler_init(CpuSampler *s) {
    if (!s) return;
    memset(s, 0, sizeof *s);
}

int sys_cpu_usage(CpuSampler *s, double *pct, SysCpu *raw) {
    if (!s || !pct) return 0;

    SysCpu now;
    if (!sys_cpu(&now)) return 0;
    if (raw) *raw = now;

    if (!s->have) {
        s->prev_total = now.total;
        s->prev_busy  = now.busy;
        s->have = 1;
        *pct = now.busy_pct;    /* since-boot average, labelled as such */
        return 0;
    }

    unsigned long long dt = now.total - s->prev_total;
    unsigned long long db = now.busy  - s->prev_busy;
    s->prev_total = now.total;
    s->prev_busy  = now.busy;

    if (dt == 0) return 0;      /* sampled twice inside one tick */
    double v = 100.0 * (double)db / (double)dt;
    if (v < 0.0) v = 0.0;
    if (v > 100.0) v = 100.0;
    *pct = v;
    return 1;
}
