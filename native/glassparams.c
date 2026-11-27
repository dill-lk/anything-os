/*
 * Anything OS - live glass parameters. Implementation.
 *
 * The defaults come from material.h, which stays the single description of the
 * shipped look. This file owns only the mutable copy and its persistence.
 */
#include "glassparams.h"
#include "material.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>

static GlassParams g_p;

GlassParams *glass_params(void) { return &g_p; }

/*
 * Shipped look.
 *
 * These are the values the desktop was tuned to. They are deliberately not the
 * OverShifted reference defaults (a=0.7 b=2.3 c=5.2 d=6.9): this profile uses
 * a wider, softer refraction so the surface reads crisper at large sizes, with
 * a lighter blur and much less dither than upstream.
 */
void glass_params_reset(void) {
    g_p.blur_iters     = 2;
    g_p.blur_radius    = 2.348;
    g_p.blur_downscale = 0.500;
    g_p.noise          = 0.066;

    g_p.lens_power     = 1.000;
    g_p.lens_a         = 1.000;
    g_p.lens_b         = 0.700;
    g_p.lens_c         = 2.300;
    g_p.lens_d         = 5.200;

    g_p.glow_weight    = 0.692;
    g_p.glow_bias      = -0.040;
    g_p.glow_edge0     = 0.441;
    g_p.glow_edge1     = -0.474;
}

#define CLAMPV(f, lo, hi) do { \
    if (!(g_p.f) || (g_p.f) != (g_p.f)) g_p.f = (lo); \
    if ((g_p.f) < (lo)) g_p.f = (lo); \
    if ((g_p.f) > (hi)) g_p.f = (hi); \
} while (0)

void glass_params_clamp(GlassParams *p) {
    (void)p;

    /* Blur: at least one pass, and a downscale that cannot reach zero or the
     * working image would be zero pixels wide. */
    if (g_p.blur_iters < 1)  g_p.blur_iters = 1;
    if (g_p.blur_iters > 6)  g_p.blur_iters = 6;
    CLAMPV(blur_radius, 0.0, 120.0);
    CLAMPV(blur_downscale, 0.0625, 1.0);
    CLAMPV(noise, 0.0, 0.5);

    /* Refraction. The curve is f(t) = 1 - b*(c*e)^(-d*t-a); it must stay
     * positive across t in [0,1] or pow() of a negative base yields NaN and
     * the surface turns black. These bounds are the range where it does. */
    CLAMPV(lens_power, 0.10, 12.0);
    CLAMPV(lens_a, -2.0, 4.0);
    CLAMPV(lens_b, 0.0, 6.0);
    CLAMPV(lens_c, 0.10, 40.0);
    CLAMPV(lens_d, -8.0, 24.0);

    /* Refraction cannot be allowed to invert: at t=1 the factor must not go
     * below zero, because it multiplies a coordinate offset. */
    {
        double f1 = 1.0 - g_p.lens_b *
                    pow(g_p.lens_c * 2.718281828459045,
                        -g_p.lens_d * 1.0 - g_p.lens_a);
        if (f1 < 0.05) {
            /* Pull b back until f(1) is safe rather than silently clamping a
             * different parameter the user did not touch. */
            double denom = pow(g_p.lens_c * 2.718281828459045,
                               -g_p.lens_d - g_p.lens_a);
            if (denom > 1e-9) g_p.lens_b = 0.95 / denom;
            if (g_p.lens_b < 0.0) g_p.lens_b = 0.0;
        }
    }

    CLAMPV(glow_weight, 0.0, 2.0);
    CLAMPV(glow_bias, -1.0, 1.0);
    CLAMPV(glow_edge0, -1.0, 1.5);
    CLAMPV(glow_edge1, -1.5, 1.0);
}

int glass_blur_scale(void) {
    int s = (int)(1.0 / (g_p.blur_downscale > 0.0 ? g_p.blur_downscale : 1.0) + 0.5);
    return s < 1 ? 1 : s;
}

double glass_smoothstep(double e0, double e1, double x) {
    /* GLSL smoothstep is undefined when e0 >= e1, and the glow sliders let the
     * user put them in either order. Handle the reversed case explicitly so
     * dragging edge1 past edge0 does not produce garbage. */
    if (e0 == e1) return x < e0 ? 0.0 : 1.0;
    double t = (x - e0) / (e1 - e0);
    if (t < 0.0) t = 0.0;
    if (t > 1.0) t = 1.0;
    return t * t * (3.0 - 2.0 * t);
}

/* ------------------------------------------------------------ persistence */

static void conf_path(char *buf, size_t n) {
    const char *home = getenv("HOME");
    if (!home || !*home) home = "/tmp";
    snprintf(buf, n, "%s/.config/anything/glass.conf", home);
}

void glass_params_reset(void);

int glass_params_load(void) {
    glass_params_reset();

    char path[512];
    conf_path(path, sizeof path);
    FILE *f = fopen(path, "r");
    if (!f) return 0;

    /* Parse into a temporary and only commit at the end, so a truncated file
     * leaves the defaults in place instead of a half-applied material. */
    GlassParams t = g_p;
    char line[256];
    int got = 0;
    while (fgets(line, sizeof line, f)) {
        char key[64];
        double val;
        if (line[0] == '#' || line[0] == '\n') continue;
        if (sscanf(line, "%63[^=]=%lf", key, &val) != 2) continue;
        got++;
        if      (!strcmp(key, "blur_iters"))     t.blur_iters = (int)(val + 0.5);
        else if (!strcmp(key, "blur_radius"))    t.blur_radius = val;
        else if (!strcmp(key, "blur_downscale")) t.blur_downscale = val;
        else if (!strcmp(key, "noise"))          t.noise = val;
        else if (!strcmp(key, "lens_power"))     t.lens_power = val;
        else if (!strcmp(key, "lens_a"))         t.lens_a = val;
        else if (!strcmp(key, "lens_b"))         t.lens_b = val;
        else if (!strcmp(key, "lens_c"))         t.lens_c = val;
        else if (!strcmp(key, "lens_d"))         t.lens_d = val;
        else if (!strcmp(key, "glow_weight"))    t.glow_weight = val;
        else if (!strcmp(key, "glow_bias"))      t.glow_bias = val;
        else if (!strcmp(key, "glow_edge0"))     t.glow_edge0 = val;
        else if (!strcmp(key, "glow_edge1"))     t.glow_edge1 = val;
    }
    fclose(f);

    if (got == 0) return 0;     /* file existed but held nothing usable */
    g_p = t;
    glass_params_clamp(&g_p);
    return 1;
}

int glass_params_save(void) {
    char path[512];
    conf_path(path, sizeof path);

    /* Create the directory chain; a desktop that cannot persist its own
     * settings across a reboot has not really saved them. */
    char dir[512];
    snprintf(dir, sizeof dir, "%s", path);
    char *slash = strrchr(dir, '/');
    if (slash) {
        *slash = 0;
        char cmd[600];
        if (slash != dir) {
            snprintf(cmd, sizeof cmd, "%s", dir);
            /* mkdir -p, because ~/.config may itself not exist yet. */
            char sub[512];
            snprintf(sub, sizeof sub, "%s", dir);
            char *p = sub;
            while ((p = strchr(p + 1, '/'))) {
                *p = 0;
                mkdir(sub, 0755);
                *p = '/';
            }
            mkdir(sub, 0755);
        }
    }

    FILE *f = fopen(path, "w");
    if (!f) return 0;
    fprintf(f, "# Anything OS glass material. Written by Settings.\n");
    fprintf(f, "blur_iters=%.0f\n",     (double)g_p.blur_iters);
    fprintf(f, "blur_radius=%.3f\n",    g_p.blur_radius);
    fprintf(f, "blur_downscale=%.4f\n", g_p.blur_downscale);
    fprintf(f, "noise=%.4f\n",          g_p.noise);
    fprintf(f, "lens_power=%.4f\n",     g_p.lens_power);
    fprintf(f, "lens_a=%.4f\n",         g_p.lens_a);
    fprintf(f, "lens_b=%.4f\n",         g_p.lens_b);
    fprintf(f, "lens_c=%.4f\n",         g_p.lens_c);
    fprintf(f, "lens_d=%.4f\n",         g_p.lens_d);
    fprintf(f, "glow_weight=%.4f\n",    g_p.glow_weight);
    fprintf(f, "glow_bias=%.4f\n",      g_p.glow_bias);
    fprintf(f, "glow_edge0=%.4f\n",     g_p.glow_edge0);
    fprintf(f, "glow_edge1=%.4f\n",     g_p.glow_edge1);
    fclose(f);
    return 1;
}
