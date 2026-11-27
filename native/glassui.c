/*
 * Anything OS - glass settings logic.
 *
 * The model behind the material editor: field table, ranges, hit-testing,
 * drag-to-value, and the reads/writes into the live GlassParams. Kept apart
 * from the drawing in shell.c so it can be tested without an X server or a
 * font, which is what makes "does dragging this slider actually change the
 * optics" a runnable check rather than a claim.
 */
#include "shell.h"
#include "glassparams.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    const char *label;
    double lo, hi, step;
} GsField;

static const GsField gs_fields[GS_FIELDS] = {
    { "Blur iters",     1.0,   6.0,  1.0  },
    { "Blur radius",    0.0, 120.0,  1.0  },
    { "Blur downscale", 0.0625, 1.0, 0.0625 },
    { "Noise",          0.0,   0.5,  0.005 },
    { "f(x) Power",     0.1,  12.0,  0.1  },
    { "a",             -2.0,   4.0,  0.01 },
    { "b",              0.0,   6.0,  0.01 },
    { "c",              0.1,  40.0,  0.1  },
    { "d",             -8.0,  24.0,  0.1  },
    { "Glow weight",    0.0,   2.0,  0.01 },
    { "Glow bias",     -1.0,   1.0,  0.01 },
    { "Glow edge0",    -1.0,   1.5,  0.01 },
    { "Glow edge1",    -1.5,   1.0,  0.01 },
};

void gs_range(int field, double *lo, double *hi, double *step) {
    if (field < 0 || field >= GS_FIELDS) { *lo = 0; *hi = 1; *step = 0.01; return; }
    *lo = gs_fields[field].lo;
    *hi = gs_fields[field].hi;
    *step = gs_fields[field].step;
}

const char *gs_label(int field) {
    if (field < 0 || field >= GS_FIELDS) return "";
    return gs_fields[field].label;
}

double gs_get(int field) {
    const GlassParams *p = glass_params();
    switch (field) {
    case GS_BLUR_ITERS:     return p->blur_iters;
    case GS_BLUR_RADIUS:    return p->blur_radius;
    case GS_BLUR_DOWNSCALE: return p->blur_downscale;
    case GS_NOISE:          return p->noise;
    case GS_LENS_POWER:     return p->lens_power;
    case GS_LENS_A:         return p->lens_a;
    case GS_LENS_B:         return p->lens_b;
    case GS_LENS_C:         return p->lens_c;
    case GS_LENS_D:         return p->lens_d;
    case GS_GLOW_WEIGHT:    return p->glow_weight;
    case GS_GLOW_BIAS:      return p->glow_bias;
    case GS_GLOW_EDGE0:     return p->glow_edge0;
    case GS_GLOW_EDGE1:     return p->glow_edge1;
    }
    return 0.0;
}

void gs_set(int field, double v) {
    GlassParams *p = glass_params();
    switch (field) {
    case GS_BLUR_ITERS:     p->blur_iters = (int)(v + 0.5); break;
    case GS_BLUR_RADIUS:    p->blur_radius = v; break;
    case GS_BLUR_DOWNSCALE: p->blur_downscale = v; break;
    case GS_NOISE:          p->noise = v; break;
    case GS_LENS_POWER:     p->lens_power = v; break;
    case GS_LENS_A:         p->lens_a = v; break;
    case GS_LENS_B:         p->lens_b = v; break;
    case GS_LENS_C:         p->lens_c = v; break;
    case GS_LENS_D:         p->lens_d = v; break;
    case GS_GLOW_WEIGHT:    p->glow_weight = v; break;
    case GS_GLOW_BIAS:      p->glow_bias = v; break;
    case GS_GLOW_EDGE0:     p->glow_edge0 = v; break;
    case GS_GLOW_EDGE1:     p->glow_edge1 = v; break;
    }
    glass_params_clamp(p);
}

void gs_init(GlassSettingsUI *ui) {
    memset(ui, 0, sizeof *ui);
    ui->dragging = -1;
    ui->hover = -1;
}

void gs_rect(int sw, int sh, double *x, double *y, double *w, double *h) {
    *w = 430;
    *h = (sh < 720 ? sh : 720) - 90;
    if (*h < 380) *h = 380;
    *x = (sw - *w) / 2;
    *y = 60;
}

/* Row geometry. The value area occupies the right column, the label the left. */

int gs_hit(const GlassSettingsUI *ui, int sw, int sh, int mx, int my) {
    double x, y, w, h;
    gs_rect(sw, sh, &x, &y, &w, &h);
    if (mx < x || mx > x + w || my < y || my > y + h) return -1;

    int row = (int)((my - (y + GS_PAD_TOP)) / GS_ROW_H);
    if (row < 0 || row >= GS_FIELDS) return -1;
    /* The whole row is draggable, not just the handle: aiming at a 2 px track
     * is a worse experience than aiming at the row it belongs to. */
    (void)ui;
    return row;
}

int gs_drag(GlassSettingsUI *ui, int sw, int sh, int mx, int my) {
    int field = gs_hit(ui, sw, sh, mx, my);
    if (field < 0) return 0;

    double x, y, w, h;
    gs_rect(sw, sh, &x, &y, &w, &h);
    double sx = x + GS_SLIDER_X;
    double swid = (w - GS_SLIDER_X - GS_SLIDER_INSET_R);
    double t = (mx - sx) / swid;
    if (t < 0.0) t = 0.0;
    if (t > 1.0) t = 1.0;

    double lo, hi, step;
    gs_range(field, &lo, &hi, &step);
    double v = lo + t * (hi - lo);

    /* Snap to the field's step so a slider lands on sensible numbers -
     * "blur iters 3" rather than 3.0000001. */
    if (step > 0.0) v = lo + step * floor((v - lo) / step + 0.5);

    double before = gs_get(field);
    gs_set(field, v);
    return gs_get(field) != before;
}

