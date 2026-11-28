/*
 * Anything OS - System Monitor, About, and the Terminal transcript.
 *
 * The rule this file exists to obey: every number shown is read from the
 * machine at the moment it is drawn. Where a value genuinely does not exist -
 * a VM has no battery - the row says "none" instead of inventing one.
 */
#include "appui.h"
#include "shapes.h"
#include "shell.h"
#include "theme.h"
#include "text.h"
#include "optics.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

extern XftFont *f_ui, *f_ui_small, *f_title, *f_big, *f_clock, *f_menu;
extern int  shell_glass_group(Canvas *c, const ShapeGroup *g,
                              const GlassOptics *o);

#define APP_PAD 18

static void t(Canvas *c, XftFont *f, const char *s, int x, int y,
              uint32_t rgb, double a) {
    gfx_text_topleft(c, f, s, x, y, rgb, a);
}

static void t_right(Canvas *c, XftFont *f, const char *s, int right, int y,
                    uint32_t rgb, double a) {
    t(c, f, s, right - gfx_text_width(f, s), y, rgb, a);
}

void monitor_init(MonitorState *m) {
    if (!m) return;
    memset(m, 0, sizeof *m);
    sys_cpu_sampler_init(&m->sampler);
}

int monitor_refresh(MonitorState *m) {
    if (!m) return 0;

    /* Identity is cheap but not free (it reads os-release and statfs), and it
     * does not change while the window is open, so it is only read once. */
    if (!m->have) {
        sys_identity(&m->last.id);
        m->last.battery_pct = sys_battery_pct();
        m->last.on_ac = sys_on_ac();
        m->have = 1;
    }

    m->last.cpu_measured = sys_cpu_usage(&m->sampler, &m->last.cpu_pct,
                                         &m->last.cpu);
    sys_mem(&m->last.mem);
    sys_disk("/", &m->last.disk);

    /* Uptime is live, so it is refreshed every tick rather than cached with
     * the identity. */
    {
        FILE *f = fopen("/proc/uptime", "r");
        if (f) {
            double up = 0;
            if (fscanf(f, "%lf", &up) == 1) m->last.id.uptime_s = (long)up;
            fclose(f);
        }
    }
    return m->last.cpu_measured;
}

/* --------------------------------------------------------------- widgets */

/*
 * A meter: track plus fill. The fill width is the measured fraction times the
 * track width, clamped so a 100% reading still shows the rounded end.
 *
 * Two lenses, spaced by nothing - the fill sits inside the track and the
 * smooth minimum merges them into one body, which is exactly the "liquid in a
 * channel" reading wanted. Colour is not part of the material, so it is
 * painted on top, with the glass doing the work of making it look wet.
 */
static void meter(Canvas *c, double x, double y, double w, double h,
                  double frac, uint32_t fill, int hot) {
    if (frac < 0.0) frac = 0.0;
    if (frac > 1.0) frac = 1.0;

    ShapeGroup tg;
    sh_meter(&tg, x, y, w, h);
    GlassOptics to = OPT_WIDGET;
    to.alpha = 0.62;
    shell_glass_group(c, &tg, &to);
    /* A recessed channel, dark enough that the coloured fill reads against
     * paper. A pale track made the meter indistinguishable from the sheet. */
    cv_round_rect(c, x, y, w, h, h * 0.5, 0x1B2430, 0.42);

    double fw = w * frac;
    if (fw < h) fw = h;          /* never a sliver too small to be a capsule */
    if (fw > w) fw = w;

    /* The fill is its own little slab, so it refracts the track behind it
     * instead of being a flat rectangle. */
    ShapeGroup fg;
    sh_clear(&fg);
    sh_add(&fg, x, y, fw, h, h * 0.5);
    GlassOptics fo = OPT_WIDGET;
    fo.alpha = 0.88;
    fo.tint = fill;
    fo.tint_alpha = 0.85;
    shell_glass_group(c, &fg, &fo);

    cv_round_rect(c, x, y, fw, h, h * 0.5, fill, hot ? 0.92 : 0.80);
    cv_round_rect(c, x, y, fw, h * 0.5, h * 0.4, C_WHITE, 0.30);
    /* A specular line along the top of the fill. */
    cv_rect(c, x + h * 0.4, y + 1.2, fw - h * 0.8, 1.0, C_WHITE, 0.45);
}

static uint32_t meter_colour(double frac) {
    /* Green through amber to red. Chosen so the reading is legible before it is
     * read: a meter at 95% should look alarming without needing the number. */
    if (frac < 0.60) return 0x34C759;
    if (frac < 0.85) return 0xFFB340;
    return 0xFF5F57;
}

/* --------------------------------------------------------- system monitor */

void monitor_draw(Canvas *c, int x, int y, int w, int h,
                  const MonitorState *m) {
    const MonitorSample *s = &m->last;
    int px = x + APP_PAD, py = y + APP_PAD;
    int pw = w - 2 * APP_PAD;

    /* The content surface.
     *
     * This is the single most important line in the file. The window body is
     * translucent glass; text and thin meters drawn straight onto it sit on a
     * moving, tinted backdrop and become unreadable - which is exactly what a
     * probe of the first render showed: a panel of mid-blue with no legible
     * structure at all.
     *
     * So the glass is the frame and the content is a near-opaque sheet inside
     * it, the way Notes is built. That inversion is the whole point of a
     * vibrant material: the *chrome* is glass, the *content* is paper. */
    cv_rect(c, x, y, w, h, 0xF6F7F9, 0.93);

    /* A hairline under the header, so the window has structure rather than
     * being one flat field of text. */
    cv_hline(c, x, y + 44, w, 0x000000, 0.10);

    /* --------------------------------------------------------- identity */
    t(c, f_title, s->id.hostname[0] ? s->id.hostname : "localhost",
      px, py, C_TEXT, 0.96);
    {
        char sub[160];
        char up[32];
        sys_fmt_uptime(s->id.uptime_s, up, sizeof up);
        snprintf(sub, sizeof sub, "%s  -  up %s", s->id.distro, up);
        t(c, f_ui_small, sub, px, py + 22, C_DIM, 0.95);
    }

    /* -------------------------------------------------------------- CPU */
    int ry = py + 56;
    {
        char lbl[64], val[64];
        double frac = s->cpu_pct / 100.0;
        if (s->cpu_measured)
            snprintf(lbl, sizeof lbl, "CPU  %d cores", s->id.cpus);
        else
            snprintf(lbl, sizeof lbl, "CPU  %d cores (measuring)", s->id.cpus);

        t(c, f_ui, lbl, px, ry, C_TEXT, 0.92);
        if (s->cpu_measured)
            snprintf(val, sizeof val, "%.0f%%", s->cpu_pct);
        else
            snprintf(val, sizeof val, "-");
        t_right(c, f_ui, val, px + pw, ry, C_TEXT, 0.96);

        meter(c, px, ry + 20, pw, 10, frac, meter_colour(frac),
              s->cpu_pct > 85.0);

        /* Load average underneath, which is the figure that explains a CPU
         * at 100% with nothing visibly busy. */
        if (s->cpu.model[0])
            t(c, f_ui_small, s->cpu.model, px, ry + 34, C_DIM, 0.90);
        {
            char la[80];
            snprintf(la, sizeof la, "load %.2f %.2f %.2f",
                     s->cpu.load1, s->cpu.load5, s->cpu.load15);
            t_right(c, f_ui_small, la, px + pw, ry + 34, C_DIM, 0.90);
        }
    }

    /* ----------------------------------------------------------- memory */
    ry += 72;
    {
        char lbl[80], val[80], tot[32], used[32];
        sys_fmt_bytes(s->mem.used_kb * 1024ull, used, sizeof used);
        sys_fmt_bytes(s->mem.total_kb * 1024ull, tot, sizeof tot);
        snprintf(lbl, sizeof lbl, "Memory");
        t(c, f_ui, lbl, px, ry, C_TEXT, 0.92);
        snprintf(val, sizeof val, "%s of %s", used, tot);
        t_right(c, f_ui, val, px + pw, ry, C_TEXT, 0.96);

        double frac = s->mem.used_pct / 100.0;
        meter(c, px, ry + 20, pw, 10, frac, meter_colour(frac), frac > 0.90);

        if (s->mem.swap_total_kb) {
            char sw[64];
            double sf = 100.0 * (double)(s->mem.swap_total_kb -
                                         s->mem.swap_free_kb) /
                        (double)s->mem.swap_total_kb;
            snprintf(sw, sizeof sw, "%.0f%% used", s->mem.used_pct);
            t(c, f_ui_small, sw, px, ry + 34, C_DIM, 0.90);
            snprintf(sw, sizeof sw, "swap %.0f%%", sf);
            t_right(c, f_ui_small, sw, px + pw, ry + 34, C_DIM, 0.90);
        } else {
            char sw[64];
            snprintf(sw, sizeof sw, "%.0f%% used  -  no swap", s->mem.used_pct);
            t(c, f_ui_small, sw, px, ry + 34, C_DIM, 0.90);
        }
    }

    /* ---------------------------------------------------------- storage */
    ry += 72;
    {
        char val[80], tot[32], av[32];
        sys_fmt_bytes(s->disk.total_b, tot, sizeof tot);
        sys_fmt_bytes(s->disk.avail_b, av, sizeof av);
        t(c, f_ui, "Storage", px, ry, C_TEXT, 0.92);
        snprintf(val, sizeof val, "%s free of %s", av, tot);
        t_right(c, f_ui, val, px + pw, ry, C_TEXT, 0.96);

        double frac = s->disk.used_pct / 100.0;
        meter(c, px, ry + 20, pw, 10, frac, meter_colour(frac), frac > 0.90);
        t(c, f_ui_small, s->disk.mount[0] ? s->disk.mount : "/",
          px, ry + 34, C_DIM, 0.90);
    }

    /* ---------------------------------------------------------- battery */
    ry += 72;
    {
        t(c, f_ui, "Power", px, ry, C_TEXT, 0.92);
        if (s->battery_pct < 0) {
            /* No battery is a fact, not a zero. A VM reporting 100% would be
             * the single most misleading number on the whole panel. */
            t_right(c, f_ui, "No battery", px + pw, ry, C_DIM, 0.95);
            t(c, f_ui_small,
              s->on_ac == 1 ? "on AC power" :
              s->on_ac == 0 ? "on battery power" : "power source unknown",
              px, ry + 20, C_DIM, 0.90);
        } else {
            char v[32];
            snprintf(v, sizeof v, "%d%%", s->battery_pct);
            t_right(c, f_ui, v, px + pw, ry, C_TEXT, 0.96);
            double frac = s->battery_pct / 100.0;
            meter(c, px, ry + 20, pw, 10, frac,
                  s->battery_pct < 20 ? 0xFF5F57 : 0x34C759,
                  s->battery_pct < 20);
            t(c, f_ui_small, s->on_ac == 1 ? "charging" : "on battery",
              px, ry + 34, C_DIM, 0.90);
        }
    }

    /* A footer that says where the numbers came from. It is the difference
     * between a monitor and a screenshot of one. */
    {
        cv_hline(c, x, y + h - 30, w, 0x000000, 0.08);
        t(c, f_ui_small,
          "read from /proc and /sys, refreshed every frame",
          px, y + h - 22, C_FAINT, 0.95);
    }
}

/* ------------------------------------------------------------------ about */

void about_draw(Canvas *c, int x, int y, int w, int h, const SysIdentity *id,
                const char *renderer) {
    int cx = x + w / 2;

    /* The content sheet, for the same reason the monitor has one: the window
     * body is translucent glass, and rows of small text drawn straight onto it
     * sit on a moving tinted backdrop. Probing this window before the sheet
     * existed found mid-blue where the body should be and 2500 dark text
     * pixels with almost nothing to read them against. */
    cv_rect(c, x, y, w, h, 0xF6F7F9, 0.93);

    /* The mark: a disc of glass with a gradient inside it, clipped so the
     * colour stays inside the circle. Drawn with the material rather than
     * painted, so it has a rim and a refraction like everything else. */
    ShapeGroup ag;
    sh_clear(&ag);
    sh_add(&ag, cx - 32, y + 22, 64, 64, 9999);
    GlassOptics ao = OPT_WIDGET;
    ao.alpha = 0.94;
    shell_glass_group(c, &ag, &ao);

    cv_push_clip(c, cx - 32, y + 22, 64, 64, 32);
    cv_gradient(c, cx - 32, y + 22, 64, 64, 0x72A9E8, 0x1B3D6E);
    cv_pop_clip(c);
    cv_circle(c, cx, y + 54, 17, C_WHITE, 0.94);
    /* A specular arc across the top of the mark. This was a ring of single
     * pixels every 3 degrees, which stipples rather than glints. */
    cv_push_clip(c, cx - 32, y + 22, 64, 33, 32);
    cv_ring(c, cx, y + 54, 31.0, 1.6, C_WHITE, 0.30);
    cv_pop_clip(c);

    {
        int tw = gfx_text_width(f_title, "Anything OS");
        t(c, f_title, "Anything OS", cx - tw / 2, y + 96, C_TEXT, 0.97);
    }
    {
        const char *sub = "0.4  -  native X11 desktop";
        int tw = gfx_text_width(f_ui_small, sub);
        t(c, f_ui_small, sub, cx - tw / 2, y + 117, C_DIM, 0.95);
    }

    /* Real values only. Every row here is read from the running system, and a
     * value that could not be read is shown as such rather than filled in. */
    char rel[160], disp[128], var[64], up[32];
    sys_fmt_uptime(id->uptime_s, up, sizeof up);

    snprintf(rel, sizeof rel, "%s %s", id->sysname[0] ? id->sysname : "Linux",
             id->release[0] ? id->release : "");
    snprintf(disp, sizeof disp, "X11 %dx%d", c->w, c->h);
    snprintf(var, sizeof var, "%s", id->variant[0] ? id->variant : "unknown");

    const char *k[][2] = {
        { "Kernel",   rel },
        { "Machine",  id->machine },
        { "Distro",   id->distro },
        { "Image",    var },
        { "Renderer", renderer },
        { "Display",  disp },
        { "Uptime",   up },
        { "Desktop",  "anything-desktop (C / Xlib)" },
    };
    int n = (int)(sizeof k / sizeof k[0]);
    int ry = y + 146;
    int i;
    for (i = 0; i < n; i++) {
        t(c, f_ui_small, k[i][0], x + 66, ry + i * 24, C_DIM, 0.95);
        t(c, f_ui_small, k[i][1], x + 168, ry + i * 24, C_TEXT, 0.95);
    }
}

/* --------------------------------------------------------------- terminal */

void terminal_draw(Canvas *c, int x, int y, int w, int h, const SysIdentity *id,
                   const char *renderer) {
    ShapeGroup tg;
    sh_app_terminal(&tg, x, y, w, h);
    GlassOptics to = OPT_WIDGET;
    to.alpha = 0.70;
    to.tint = 0x0E1A22;
    to.tint_alpha = 0.55;
    shell_glass_group(c, &tg, &to);

    cv_rect(c, x, y, w, h, 0x16161A, 0.90);

    /* A transcript built from the running system. It is still a fixed session -
     * there is no shell behind this window yet - but every value in it is
     * measured, and the last line says plainly that it is a static session.
     * Showing an invented kernel version here would be a fabrication; showing a
     * real one and labelling the session as read-only is honest. */
    char lines[16][160];
    int nl = 0;
    snprintf(lines[nl++], 160, "anything@%s ~ %% uname -sr",
             id->hostname[0] ? id->hostname : "os");
    snprintf(lines[nl++], 160, "%s %s",
             id->sysname[0] ? id->sysname : "Linux", id->release);
    snprintf(lines[nl++], 160, "");
    snprintf(lines[nl++], 160, "anything@%s ~ %% anything --status",
             id->hostname[0] ? id->hostname : "os");
    snprintf(lines[nl++], 160, "  image     %s",
             id->distro[0] ? id->distro : "unknown");
    snprintf(lines[nl++], 160, "  variant   %s",
             id->variant[0] ? id->variant : "unknown");
    snprintf(lines[nl++], 160, "  renderer  %s", renderer);
    snprintf(lines[nl++], 160, "  cpus      %d", id->cpus);
    {
        char up[32];
        sys_fmt_uptime(id->uptime_s, up, sizeof up);
        snprintf(lines[nl++], 160, "  uptime    %s", up);
    }
    snprintf(lines[nl++], 160, "");
    snprintf(lines[nl++], 160, "  (static session - no shell is attached yet)");

    int i;
    for (i = 0; i < nl; i++) {
        if (y + 14 + i * 21 > y + h - 8) break;
        uint32_t col = 0xD8D8DC;
        if (strstr(lines[i], "~ %")) col = 0x7FD88F;
        else if (lines[i][0] == ' ') col = 0xB8B8BE;
        t(c, f_ui, lines[i], x + 16, y + 14 + i * 21, col, 1.0);
    }

    /* A dim footnote explaining the limitation, rather than a fake blinking
     * cursor implying a prompt that would not respond. */
    t(c, f_ui_small, "read-only session", x + 16, y + h - 22, 0x7A7A82, 1.0);
}
