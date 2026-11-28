/*
 * Anything OS - real system information.
 *
 * Everything here is read from the running system: /proc for the live numbers,
 * /sys for the hardware, statvfs for storage, uname for the kernel. Nothing is
 * invented and nothing is cached longer than the caller asks for, because a
 * system monitor that shows a plausible-looking number it did not measure is
 * worse than one that shows nothing.
 *
 * The split between read and draw is deliberate: this file needs no X server,
 * so the parsers can be tested by feeding them a known buffer and checking the
 * result. That is what makes "the CPU figure is real" a runnable claim.
 */
#ifndef ANYTHING_SYSINFO_H
#define ANYTHING_SYSINFO_H

#include <stddef.h>

/* ---------------------------------------------------------------- identity */

typedef struct {
    char sysname[64];       /* uname -s, e.g. "Linux"                     */
    char release[128];      /* kernel release                             */
    char machine[64];       /* x86_64                                     */
    char hostname[128];
    char distro[64];        /* PRETTY_NAME from os-release, if present     */
    char variant[32];       /* live or installer, from /etc/anything     */
    char renderer[64];      /* filled in by the desktop, not by uname    */
    long uptime_s;
    int  cpus;              /* logical processors                         */
} SysIdentity;

int sys_identity(SysIdentity *out);

/* -------------------------------------------------------------------- CPU */

typedef struct {
    double load1, load5, load15;
    unsigned long long user, nice, system, idle, iowait, irq, softirq, steal;
    unsigned long long total, busy;    /* derived from the counters        */
    double busy_pct;                    /* busy / total, 0..100             */
    char   model[96];                   /* first "model name" seen          */
} SysCpu;

int sys_cpu(SysCpu *out);

/* --------------------------------------------------------------- memory */

typedef struct {
    unsigned long long total_kb, free_kb, available_kb;
    unsigned long long buffers_kb, cached_kb;
    /* Derived. used = total - available, which is what a user means by "in
     * use": buffers and reclaimable cache are not unavailable memory. */
    unsigned long long used_kb;
    double used_pct;
    unsigned long long swap_total_kb, swap_free_kb;
} SysMem;

int sys_mem(SysMem *out);

/* --------------------------------------------------------------- storage */

typedef struct {
    char mount[128];
    unsigned long long total_b, free_b, avail_b;
    double used_pct;
} SysDisk;

/* The filesystem holding `path` (default "/" when NULL). */
int sys_disk(const char *path, SysDisk *out);

/* ------------------------------------------------------------------ misc */

/* Battery percentage, or -1 when the machine has no battery (a VM, a desktop).
 * Reporting 100% for "no battery" would be a fabrication. */
int sys_battery_pct(void);
/* Whether the machine looks like it is on AC, or -1 if unknown. */
int sys_on_ac(void);

/* ------------------------------------------------------------ parse layer */
/*
 * The parsers are exposed so tests can drive them with fixed input instead of
 * hoping the machine's own load happens to exercise the edge cases.
 *
 *   sys_parse_meminfo(buf, &mem)          reads MemTotal / MemAvailable ...
 *   sys_parse_loadavg(buf, cpu)           reads the three load figures
 *   sys_parse_stat(buf, cpu)              reads the aggregate "cpu" line
 *   sys_parse_osrelease(buf, distro, n)   reads PRETTY_NAME
 *
 * Each returns 1 on success and 0 if the buffer did not contain the fields.
 */
int sys_parse_meminfo(const char *buf, SysMem *out);
int sys_parse_loadavg(const char *buf, SysCpu *out);
int sys_parse_stat(const char *buf, SysCpu *out);
int sys_parse_osrelease(const char *buf, char *distro, size_t n);

/* Format a byte count the way a system panel does: 1.4 GB, 512 MB, 3.2 TB.
 * Exposed because the painter and the tests must agree on the rounding. */
void sys_fmt_bytes(unsigned long long b, char *out, size_t n);

/* Format a duration as "3d 4h", "2h 11m", "51s". */
void sys_fmt_uptime(long seconds, char *out, size_t n);

/* ------------------------------------------------------- live CPU sampler */
/*
 * The counters in /proc/stat are cumulative since boot, so reading them once
 * and calling the ratio "current CPU usage" reports the average over the whole
 * uptime - which on a machine that has been idle for a week is not the number
 * anyone wants. This keeps the previous sample and reports the usage between
 * two reads.
 *
 * The first call has no interval to measure across, so it reports the
 * since-boot average and says so by returning 0. Callers use that to draw
 * "measuring..." rather than a wrong figure.
 */
typedef struct {
    unsigned long long prev_total;
    unsigned long long prev_busy;
    int  have;
} CpuSampler;

void sys_cpu_sampler_init(CpuSampler *s);
/* Returns 1 when a real interval was measured, 0 on the first call. */
int  sys_cpu_usage(CpuSampler *s, double *pct, SysCpu *raw);

#endif
