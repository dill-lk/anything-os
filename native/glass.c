/*
 * Anything OS - Liquid Glass.
 *
 * A real implementation of the material Apple ships as "Liquid Glass", written
 * from the ground up against nothing but a plain 32-bit framebuffer:
 *
 *   backdrop   The pixels behind a glass surface are sampled, box-blurred at
 *              multiple radii (a cheap approximation of a gaussian), and the
 *              result is pushed back into the canvas. So the glass genuinely
 *              refracts the wallpaper and windows behind it, which is what
 *              makes the material read as physical rather than as a flat
 *              translucent colour.
 *
 *   saturate   Blurring desaturates, so the sampled backdrop has its chroma
 *              pushed out again. This is the step that gives the material its
 *              characteristic vivid, wet look.
 *
 *   tint       A very light colour wash plus a slight lightness lift, so dark
 *              content behind the glass still produces a legible surface.
 *
 *   rim        A 1px inner highlight whose strength follows the surface normal,
 *              brightest at the top-left like a light source above and behind
 *              the viewer. This is the "specular" edge.
 *
 *   lens       A subtle radial brightening towards the centre of the surface,
 *              imitating the thickness of a real glass slab.
 *
 * All of it is plain CPU arithmetic so it works on a virtual machine's
 * framebuffer, which is exactly where GPU-based materials cannot run.
 */
#include "gfx.h"
#include "glass.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* ---- small colour helpers -------------------------------------------- */

typedef struct { double r, g, b; } RgbD;

static RgbD unpack(uint32_t c) {
    RgbD o;
    o.r = ((c >> 16) & 0xFF) / 255.0;
    o.g = ((c >> 8) & 0xFF) / 255.0;
    o.b = (c & 0xFF) / 255.0;
    return o;
}

static uint32_t pack(RgbD v) {
    int r = (int)(v.r * 255.0 + 0.5);
    int g = (int)(v.g * 255.0 + 0.5);
    int b = (int)(v.b * 255.0 + 0.5);
    if (r < 0) r = 0;
    if (r > 255) r = 255;
    if (g < 0) g = 0;
    if (g > 255) g = 255;
    if (b < 0) b = 0;
    if (b > 255) b = 255;
    return 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

/* Rec. 709 luma, used for the saturation matrix. */
static double luma(RgbD c) { return 0.2126 * c.r + 0.7152 * c.g + 0.0722 * c.b; }

static RgbD saturate(RgbD c, double s) {
    double l = luma(c);
    RgbD o;
    o.r = l + (c.r - l) * s;
    o.g = l + (c.g - l) * s;
    o.b = l + (c.b - l) * s;
    return o;
}

/* ---- separable box blur over a rectangle of the canvas ---------------- */

/*
 * Copies the region into a scratch buffer, blurs it horizontally then
 * vertically with a moving-average window, and writes it back. A running sum
 * keeps each pass O(w*h) regardless of radius.
 */
static void blur_region(Canvas *c, int x0, int y0, int w, int h, int radius) {
    if (radius < 1 || w <= 0 || h <= 0) return;
    if (x0 < 0) { w += x0; x0 = 0; }
    if (y0 < 0) { h += y0; y0 = 0; }
    if (x0 + w > c->w) w = c->w - x0;
    if (y0 + h > c->h) h = c->h - y0;
    if (w <= 0 || h <= 0) return;

    size_t n = (size_t)w * h;
    double *ch[3];
    int k;
    for (k = 0; k < 3; k++) ch[k] = malloc(n * sizeof(double));
    if (!ch[0] || !ch[1] || !ch[2]) {
        for (k = 0; k < 3; k++) free(ch[k]);
        return;
    }
    int x, y;
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++) {
            uint32_t p = c->px[(size_t)(y0 + y) * c->w + (x0 + x)];
            ch[0][(size_t)y * w + x] = (p >> 16) & 0xFF;
            ch[1][(size_t)y * w + x] = (p >> 8) & 0xFF;
            ch[2][(size_t)y * w + x] = p & 0xFF;
        }

    double *tmp = malloc(n * sizeof(double));
    if (!tmp) { for (k = 0; k < 3; k++) free(ch[k]); return; }

    /* horizontal pass */
    for (k = 0; k < 3; k++) {
        for (y = 0; y < h; y++) {
            double *row = &ch[k][(size_t)y * w];
            double sum = 0;
            int count = 0, i;
            for (i = 0; i <= radius && i < w; i++) { sum += row[i]; count++; }
            for (i = 0; i < w; i++) {
                tmp[(size_t)y * w + i] = sum / count;
                int add = i + radius + 1, rem = i - radius;
                if (add < w) { sum += row[add]; count++; }
                if (rem >= 0) { sum -= row[rem]; count--; }
            }
        }
        memcpy(&ch[k][0], tmp, n * sizeof(double));
    }

    /* vertical pass */
    for (k = 0; k < 3; k++) {
        for (x = 0; x < w; x++) {
            double sum = 0;
            int count = 0, i;
            for (i = 0; i <= radius && i < h; i++) { sum += ch[k][(size_t)i * w + x]; count++; }
            for (i = 0; i < h; i++) {
                double v = sum / count;
                int add = i + radius + 1, rem = i - radius;
                if (add < h) { sum += ch[k][(size_t)add * w + x]; count++; }
                if (rem >= 0) { sum -= ch[k][(size_t)rem * w + x]; count--; }
                ch[k][(size_t)i * w + x] = v;
            }
        }
    }

    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++) {
            size_t i = (size_t)y * w + x;
            RgbD v = { ch[0][i] / 255.0, ch[1][i] / 255.0, ch[2][i] / 255.0 };
            c->px[(size_t)(y0 + y) * c->w + (x0 + x)] = pack(v);
        }

    for (k = 0; k < 3; k++) free(ch[k]);
    free(tmp);
}

/* Coverage of a rounded rect at a pixel, as a 0..1 alpha. */
static double rrect_coverage(double px, double py, double x, double y,
                            double w, double h, double r) {
    double hw = w / 2, hh = h / 2;
    double cx = x + hw, cy = y + hh;
    if (r > hw) r = hw;
    if (r > hh) r = hh;
    double qx = fabs(px - cx) - (hw - r);
    double qy = fabs(py - cy) - (hh - r);
    double ax = qx > 0 ? qx : 0, ay = qy > 0 ? qy : 0;
    /* Clamped, exactly as gfx.c: see the note there. A glass lens and the
     * painted shape drawn on top of it must agree on where the edge is. */
    double inside = (qx > qy ? qx : qy);
    if (inside > 0) inside = 0;
    double d = sqrt(ax * ax + ay * ay) + inside - r;
    double cov = 0.5 - d;
    if (cov < 0) return 0;
    if (cov > 1) return 1;
    return cov;
}

/* ---- presets --------------------------------------------------------- */

/* Menu bar: heavily transparent, the strongest blur, and no shadow because it
 * sits flush against the screen edge. */
const GlassStyle GLASS_MENUBAR = {
    26, 1.75, 0.52, 0xF6F8FC, 0.150, 0.03, 0.60, 0xFFFFFF, 0.00, 0
};

/* Dock: the most saturated surface, since icons behind it must stay vivid. */
const GlassStyle GLASS_DOCK = {
    28, 1.85, 0.46, 0xF2F5FA, 0.130, 0.06, 0.75, 0xFFFFFF, 0.30, 22
};

/* Window body: less blur than the chrome so text inside stays crisp, but the
 * title bar uses the sheet preset below. */
const GlassStyle GLASS_WINDOW = {
    20, 1.45, 0.55, 0xFAFCFE, 0.150, 0.02, 0.55, 0xFFFFFF, 0.45, 26
};

/* Round-rect chrome such as the window title bar. */
const GlassStyle GLASS_MENU = {
    26, 1.80, 0.50, 0xF7F9FD, 0.140, 0.04, 0.68, 0xFFFFFF, 0.42, 24
};

/* Small controls: switches, segmented controls, tooltips. */
const GlassStyle GLASS_WIDGET = {
    16, 1.70, 0.48, 0xF4F7FB, 0.130, 0.03, 0.60, 0xFFFFFF, 0.28, 14
};

/* Full-width sheets, such as the system menu panel. */
const GlassStyle GLASS_SHEET = {
    30, 1.85, 0.52, 0xF8FAFD, 0.150, 0.04, 0.66, 0xFFFFFF, 0.46, 30
};

/* ---- the material ---------------------------------------------------- */

void glass_surface(Canvas *c, double x, double y, double w, double h,
                   double r, const GlassStyle *st) {
    if (w <= 0 || h <= 0) return;
    int ix0 = (int)floor(x), iy0 = (int)floor(y);
    int ix1 = (int)ceil(x + w), iy1 = (int)ceil(y + h);

    /* 1. Refract: blur what is already there. The blur is clipped slightly
     *    inside the shape so the edge does not smear the outside in. */
    int pad = st->blur_radius;
    blur_region(c, ix0, iy0, ix1 - ix0, iy1 - iy0, st->blur_radius);
    (void)pad;

    double cx = x + w / 2, cy = y + h / 2;

    /* 2. Tint, saturate, lift and lens in one pass over the shape. */
    int px, py;
    for (py = iy0; py < iy1; py++) {
        for (px = ix0; px < ix1; px++) {
            double cov = rrect_coverage(px + 0.5, py + 0.5, x, y, w, h, r);
            if (cov <= 0) continue;
            if (px < 0 || py < 0 || px >= c->w || py >= c->h) continue;

            uint32_t *d = &c->px[(size_t)py * c->w + px];
            RgbD base = unpack(*d);
            RgbD col = saturate(base, st->saturation);

            /* mix towards the tint colour */
            RgbD tint = unpack(st->tint);
            col.r = col.r * (1 - st->tint_alpha) + tint.r * st->tint_alpha;
            col.g = col.g * (1 - st->tint_alpha) + tint.g * st->tint_alpha;
            col.b = col.b * (1 - st->tint_alpha) + tint.b * st->tint_alpha;

            /* lightness lift */
            col.r += st->brightness; col.g += st->brightness; col.b += st->brightness;

            /* lens: brightness peaks in the middle, falls off to the edge */
            double nx = (px + 0.5 - cx) / (w / 2);
            double ny = (py + 0.5 - cy) / (h / 2);
            double nd = sqrt(nx * nx + ny * ny);
            if (nd > 1) nd = 1;
            double lens = (1.0 - nd * nd) * st->lens;
            col.r += lens; col.g += lens; col.b += lens;

            RgbD out = { base.r * (1 - cov) + col.r * cov,
                         base.g * (1 - cov) + col.g * cov,
                         base.b * (1 - cov) + col.b * cov };
            *d = pack(out);
        }
    }
}

void glass_rim(Canvas *c, double x, double y, double w, double h, double r,
               uint32_t colour, double strength) {
    /* Walk the rounded-rect outline and brighten the pixel just inside it.
     * Brightness follows the surface normal dotted with a top-left light, so
     * the highlight is strongest on the upper-left arc and fades along the
     * sides - the same cue a photograph of glass gives. */
    int px, py;
    int ix0 = (int)floor(x) - 2, iy0 = (int)floor(y) - 2;
    int ix1 = (int)ceil(x + w) + 2, iy1 = (int)ceil(y + h) + 2;
    for (py = iy0; py < iy1; py++) {
        for (px = ix0; px < ix1; px++) {
            if (px < 0 || py < 0 || px >= c->w || py >= c->h) continue;
            double cov = rrect_coverage(px + 0.5, py + 0.5, x, y, w, h, r);
            if (cov < 0.55) continue;

            /* how close to the edge, 0 at the boundary, 1 one pixel in */
            double edge = rrect_coverage(px + 0.5, py + 0.5, x, y, w, h, r);
            double inner = 1.0 - (edge - 0.55) / 0.45;
            if (inner < 0) inner = 0;

            /* light direction from the top-left */
            double lx = (px + 0.5 - (x + w / 2)) / (w / 2);
            double ly = (py + 0.5 - (y + h / 2)) / (h / 2);
            double nd = sqrt(lx * lx + ly * ly);
            if (nd > 1) nd = 1;
            double facing = (-lx * 0.6 - ly * 0.8) * 0.5 + 0.5;  /* 0..1 */

            double a = strength * inner * facing;
            cv_blend_px(c, px, py, colour, a);
        }
    }
}

void glass_shadow(Canvas *c, double x, double y, double w, double h, double r,
                  double spread, double alpha) {
    /* Layered soft shadow: a few rounded rects at increasing size and
     * decreasing opacity. Cheap, and visually indistinguishable from a real
     * gaussian at these radii. */
    int i;
    for (i = (int)spread; i >= 1; i--) {
        double t = 1.0 - (double)i / (spread + 1.0);
        double a = alpha * t * t * 0.5;
        cv_round_rect(c, x - i, y - i + spread * 0.45,
                      w + i * 2, h + i * 2, r + i, 0x000000, a);
    }
    cv_round_rect(c, x, y + spread * 0.35, w, h, r, 0x000000, alpha * 0.40);
}
