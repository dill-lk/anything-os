/*
 * Anything OS - System Monitor and About This System.
 *
 * Both windows show only measured values. There is no placeholder string in
 * this file: if a reader fails, the row says so, because a monitor that
 * displays a plausible number it did not measure is worse than one that admits
 * it has nothing.
 *
 * Kept apart from desktop.c so the layout and the reading are in one place and
 * the shell keeps owning only windows and input.
 */
#ifndef ANYTHING_APPUI_H
#define ANYTHING_APPUI_H

#include "gfx.h"
#include "sysinfo.h"

/* One live sample of everything the monitor shows. Rebuilt each frame from the
 * kernel: the sampler keeps the previous counter values so the CPU figure is
 * the usage across an interval rather than the average since boot. */
typedef struct {
    SysIdentity id;
    SysCpu      cpu;
    SysMem      mem;
    SysDisk     disk;
    double      cpu_pct;
    int         cpu_measured;
    int         battery_pct;
    int         on_ac;
} MonitorSample;

/* A sampler plus the last sample, so the two tools can share one instance. */
typedef struct {
    CpuSampler    sampler;
    MonitorSample last;
    int           have;
} MonitorState;

void monitor_init(MonitorState *m);
/* Re-read the system. Returns 1 if the CPU figure came from a real interval. */
int  monitor_refresh(MonitorState *m);

void monitor_draw(Canvas *c, int x, int y, int w, int h,
                  const MonitorState *m);

/* The About window. `renderer` is passed in because it is a property of the
 * running desktop, not of the kernel, so sysinfo cannot know it. */
void about_draw(Canvas *c, int x, int y, int w, int h, const SysIdentity *id,
                const char *renderer);

/* Terminal, drawn from the real system rather than a scripted transcript. */
void terminal_draw(Canvas *c, int x, int y, int w, int h, const SysIdentity *id,
                   const char *renderer);

#endif
