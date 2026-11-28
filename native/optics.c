/*
 * Anything OS - Liquid Glass optics engine. See optics.h for the model.
 */
#include "optics.h"
#include "glassparams.h"
#include "material.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ look */

const GlassOptics OPT_MENUBAR = {
    1.50, 0.030, 14.0, 10.0, 0.0, 18.0,
    0.30, 0.00, 0xF2F6FF, 0.55, 0.55, 0.55, 90.0, 0.86
};
const GlassOptics OPT_DOCK = {
    1.52, 0.045, 26.0, 16.0, 0.0, 22.0,
    0.28, 0.00, 0xEFF4FF, 0.50, 0.72, 0.85, 110.0, 0.88
};
const GlassOptics OPT_WINDOW = {
    1.48, 0.028, 16.0, 12.0, 0.0, 24.0,
    0.30, 0.00, 0xF6F9FF, 0.45, 0.50, 0.55, 80.0, 0.90
};
const GlassOptics OPT_MENU = {
    1.51, 0.035, 20.0, 14.0, 0.0, 20.0,
    0.28, 0.00, 0xF4F8FF, 0.50, 0.60, 0.70, 95.0, 0.92
};
const GlassOptics OPT_WIDGET = {
    1.47, 0.022, 10.0, 9.0, 0.0, 14.0,
    0.26, 0.00, 0xF2F5FD, 0.45, 0.45, 0.50, 70.0, 0.88
};

/* --------------------------------------------------------------- the SDF */

/* Signed distance to a rounded rectangle: negative inside, 0 on the edge.
 *
 * The exact Euclidean form is kept deliberately. A superellipse ("squircle")
 * was tried here for softer corners, but it degenerates at the centre (the
 * normalising gradient vanishes, so the distance explodes) and it cannot
 * represent a square at all when the corner radius is zero. Since this field
 * drives the bevel profile, the smooth-merge threshold and the antialiasing
 * coverage, it has to be exact and well behaved everywhere - not merely pretty
 * near the rim.
 */
double glass_sd_rect(double px, double py, double x, double y,
                     double w, double h, double r) {
    double hw = w * 0.5, hh = h * 0.5;
    if (r > hw) r = hw;
    if (r > hh) r = hh;
    double cx = x + hw, cy = y + hh;
    double qx = fabs(px - cx) - (hw - r);
    double qy = fabs(py - cy) - (hh - r);
    double ax = qx > 0 ? qx : 0.0;
    double ay = qy > 0 ? qy : 0.0;
    double outside = sqrt(ax * ax + ay * ay);
    double inside = (qx > qy ? qx : qy);
    if (inside > 0) inside = 0;          /* only the negative branch counts  */
    return outside + inside - r;
}

/*
 * Polynomial smooth minimum. Below k the two fields blend, so the zero contour
 * of the pair bridges the gap and the shapes read as one liquid body.
 */
double glass_smin(double a, double b, double k) {
    if (k <= 0.0) return a < b ? a : b;
    double h = 0.5 + 0.5 * (b - a) / k;
    if (h < 0.0) h = 0.0;
    if (h > 1.0) h = 1.0;
    return (b * (1.0 - h) + a * h) - k * h * (1.0 - h);
}

/* Merged distance over every lens in the group. */
static double sd_group(double px, double py, const Lens *L, int n, double k) {
    double d = 1e9;
    int i;
    for (i = 0; i < n; i++)
        d = glass_smin(d, glass_sd_rect(px, py, L[i].x, L[i].y,
                                        L[i].w, L[i].h, L[i].r), k);
    return d;
}

/* ------------------------------------------------------------- frost map */
/*
 * One quarter-resolution copy of the frame, blurred with three separable box
 * passes. Blurring at quarter res costs 1/16 of the work and is invisible:
 * the result is sampled with bilinear filtering and then refracted, so any
 * blocks are destroyed by the distortion anyway.
 */

static struct {
    int w, h;
    int scale;              /* the downscale actually used to build it */
    unsigned char *px;      /* RGB, w*h*3 */
} frost;

static void frost_build(Canvas *c, double radius, int scale) {
    if (scale < 1) scale = 1;
    /* The scale is stored, not assumed.
     *
     * frost_sample() used to divide by a hardcoded 4 while this function was
     * told the scale to use by the user's blur_downscale - which defaults to
     * 0.5, i.e. a scale of 2. Sampling a map built at 2x as though it were 4x
     * reads the wrong block for every pixel, so the frosting looked weak and
     * misplaced rather than blurred. */
    frost.scale = scale;
    int fw = (c->w + scale - 1) / scale;
    int fh = (c->h + scale - 1) / scale;
    size_t n = (size_t)fw * fh * 3;
    frost.px = malloc(n);
    if (!frost.px) return;
    frost.w = fw;
    frost.h = fh;

    /* box downsample */
    int x, y;
    for (y = 0; y < fh; y++) {
        for (x = 0; x < fw; x++) {
            int sx, sy, cnt = 0, ar = 0, ag = 0, ab = 0;
            for (sy = 0; sy < scale; sy++) {
                int py = y * scale + sy;
                if (py >= c->h) break;
                for (sx = 0; sx < scale; sx++) {
                    int px_ = x * scale + sx;
                    if (px_ >= c->w) break;
                    uint32_t p = c->px[(size_t)py * c->w + px_];
                    ar += (p >> 16) & 0xFF;
                    ag += (p >> 8) & 0xFF;
                    ab += p & 0xFF;
                    cnt++;
                }
            }
            if (!cnt) cnt = 1;
            size_t o = ((size_t)y * fw + x) * 3;
            frost.px[o + 0] = (unsigned char)(ar / cnt);
            frost.px[o + 1] = (unsigned char)(ag / cnt);
            frost.px[o + 2] = (unsigned char)(ab / cnt);
        }
    }

    /* Separable box blur. Successive box passes converge on a gaussian, and
     * how many run is a live parameter - it used to be fixed at three, which
     * meant the Settings slider moved the GPU blur and left the CPU path
     * untouched. */
    int r = (int)(radius / scale + 0.5);
    if (r < 1) r = 1;
    int passes = glass_params()->blur_iters;
    if (passes < 1) passes = 1;
    if (passes > 6) passes = 6;
    unsigned char *tmp = malloc(n);
    if (!tmp) return;
    int pass;
    for (pass = 0; pass < passes; pass++) {
        /* horizontal */
        for (y = 0; y < fh; y++) {
            int k;
            for (k = 0; k < 3; k++) {
                int sum = 0, count = 0, i;
                for (i = 0; i <= r && i < fw; i++) {
                    sum += frost.px[((size_t)y * fw + i) * 3 + k];
                    count++;
                }
                for (i = 0; i < fw; i++) {
                    tmp[((size_t)y * fw + i) * 3 + k] =
                        (unsigned char)(sum / (count ? count : 1));
                    int add = i + r + 1, rem = i - r;
                    if (add < fw) {
                        sum += frost.px[((size_t)y * fw + add) * 3 + k];
                        count++;
                    }
                    if (rem >= 0) {
                        sum -= frost.px[((size_t)y * fw + rem) * 3 + k];
                        count--;
                    }
                }
            }
        }
        memcpy(frost.px, tmp, n);
        /* vertical */
        for (x = 0; x < fw; x++) {
            int k;
            for (k = 0; k < 3; k++) {
                int sum = 0, count = 0, i;
                for (i = 0; i <= r && i < fh; i++) {
                    sum += frost.px[((size_t)i * fw + x) * 3 + k];
                    count++;
                }
                for (i = 0; i < fh; i++) {
                    tmp[((size_t)i * fw + x) * 3 + k] =
                        (unsigned char)(sum / (count ? count : 1));
                    int add = i + r + 1, rem = i - r;
                    if (add < fh) {
                        sum += frost.px[((size_t)add * fw + x) * 3 + k];
                        count++;
                    }
                    if (rem >= 0) {
                        sum -= frost.px[((size_t)rem * fw + x) * 3 + k];
                        count--;
                    }
                }
            }
        }
        memcpy(frost.px, tmp, n);
    }
    free(tmp);
}

void glass_frame_prepare(Canvas *c) {
    glass_frame_release();
    /* The frost radius comes from native/material.h, which the GPU renderer
     * also compiles. If the two backends picked their own blur strength the
     * same menu bar would be sharp on one laptop and soft on another. */
    {
        GlassParams *gp = glass_params();
        frost_build(c, gp->blur_radius, glass_blur_scale());
    }
}

void glass_frame_release(void) {
    free(frost.px);
    frost.px = NULL;
    frost.w = frost.h = 0;
    frost.scale = 1;
}

/* Bilinear sample of the frost map, in canvas pixel coordinates. */
static void frost_sample(double x, double y, double out[3]) {
    out[0] = out[1] = out[2] = 0.0;
    if (!frost.px || frost.w < 2 || frost.h < 2) return;
    int sc = frost.scale > 0 ? frost.scale : 1;
    double fx = x / sc - 0.5;
    double fy = y / sc - 0.5;
    int x0 = (int)floor(fx), y0 = (int)floor(fy);
    double tx = fx - x0, ty = fy - y0;
    int i, j;
    for (j = 0; j < 2; j++) {
        int yy = y0 + j;
        if (yy < 0) yy = 0;
        if (yy >= frost.h) yy = frost.h - 1;
        for (i = 0; i < 2; i++) {
            int xx = x0 + i;
            if (xx < 0) xx = 0;
            if (xx >= frost.w) xx = frost.w - 1;
            double wgt = (i ? tx : 1.0 - tx) * (j ? ty : 1.0 - ty);
            size_t o = ((size_t)yy * frost.w + xx) * 3;
            out[0] += frost.px[o + 0] * wgt;
            out[1] += frost.px[o + 1] * wgt;
            out[2] += frost.px[o + 2] * wgt;
        }
    }
    out[0] /= 255.0;
    out[1] /= 255.0;
    out[2] /= 255.0;
}

/* --------------------------------------------------------------- drawing */

void glass_lens_shadow(Canvas *c, double x, double y, double w, double h,
                       double r, double spread, double alpha) {
    int i;
    for (i = (int)spread; i >= 1; i--) {
        double t = 1.0 - (double)i / (spread + 1.0);
        double a = alpha * t * t * 0.30;
        cv_round_rect(c, x - i, y - i + spread * 0.42,
                      w + i * 2.0, h + i * 2.0, r + i, 0x000000, a);
    }
}

void glass_lens_draw(Canvas *c, const Lens *lenses, int n,
                     const GlassOptics *o) {
    if (n <= 0 || !o) return;

    /* Bounding box of the group, expanded for the bevel and merge radius. */
    double x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
    int i;
    for (i = 0; i < n; i++) {
        if (lenses[i].x < x0) x0 = lenses[i].x;
        if (lenses[i].y < y0) y0 = lenses[i].y;
        if (lenses[i].x + lenses[i].w > x1) x1 = lenses[i].x + lenses[i].w;
        if (lenses[i].y + lenses[i].h > y1) y1 = lenses[i].y + lenses[i].h;
    }
    int ix0 = (int)floor(x0) - 2, iy0 = (int)floor(y0) - 2;
    int ix1 = (int)ceil(x1) + 2, iy1 = (int)ceil(y1) + 2;
    if (ix0 < 0) ix0 = 0;
    if (iy0 < 0) iy0 = 0;
    if (ix1 > c->w) ix1 = c->w;
    if (iy1 > c->h) iy1 = c->h;

    /* The magnification pulls toward one point, so a group of lenses needs a
     * shared centre: the centroid, which keeps the distortion continuous
     * across a merged body. */
    double gcx = 0.0, gcy = 0.0;
    for (i = 0; i < n; i++) {
        gcx += lenses[i].x + lenses[i].w * 0.5;
        gcy += lenses[i].y + lenses[i].h * 0.5;
    }
    gcx /= n;
    gcy /= n;

    /* A top-left key light, which is what makes the bevel highlight read as
     * directional rather than as a uniform outline. */
    const double L[3] = { -0.40, -0.55, 0.73 };
    double Ln = sqrt(L[0]*L[0] + L[1]*L[1] + L[2]*L[2]);
    const double lx = L[0]/Ln, ly = L[1]/Ln, lz = L[2]/Ln;
    /* half vector between the light and the eye */
    double hx = lx, hy = ly, hz = lz + 1.0;
    double hn = sqrt(hx*hx + hy*hy + hz*hz);
    hx /= hn; hy /= hn; hz /= hn;

    const double tint_r = ((o->tint >> 16) & 0xFF) / 255.0;
    const double tint_g = ((o->tint >> 8) & 0xFF) / 255.0;
    const double tint_b = (o->tint & 0xFF) / 255.0;

    double bevel = o->bevel > 0.5 ? o->bevel : 0.5;
    /* Bevels are narrow; the lens body must reach flat within roughly a slab
     * thickness, so the depth is a multiple of the bevel. */
    double depth = bevel * 6.0;

    int py, px;
    for (py = iy0; py < iy1; py++) {
        for (px = ix0; px < ix1; px++) {
            double dx = px + 0.5, dy = py + 0.5;
            double d = sd_group(dx, dy, lenses, n, o->smooth_k);

            /* Antialiased coverage: a 1px ramp across the boundary. */
            double cov = 0.5 - d;
            if (cov <= 0.0) continue;
            if (cov > 1.0) cov = 1.0;

            /* --- 2D gradient of the merged field -> outward direction --- */
            double gx = sd_group(dx + 1.0, dy, lenses, n, o->smooth_k) -
                        sd_group(dx - 1.0, dy, lenses, n, o->smooth_k);
            double gy = sd_group(dx, dy + 1.0, lenses, n, o->smooth_k) -
                        sd_group(dx, dy - 1.0, lenses, n, o->smooth_k);
            double gl = sqrt(gx * gx + gy * gy);
            if (gl > 1e-6) { gx /= gl; gy /= gl; }
            else { gx = 0.0; gy = 0.0; }

            /* --- bevel profile -> 3D surface normal --------------------- */
            /* d is negative inside; at the rim d -> 0, so edge_t -> 1. */
            double edge_t = 1.0 + d / bevel;
            if (edge_t < 0.0) edge_t = 0.0;
            if (edge_t > 1.0) edge_t = 1.0;
            /* quarter-circle bevel: flat in the middle, vertical at the rim */
            double sa = sin(edge_t * 1.5707963267948966);
            double ca = cos(edge_t * 1.5707963267948966);
            double N[3] = { gx * sa, gy * sa, ca };
            double nl = sqrt(N[0]*N[0] + N[1]*N[1] + N[2]*N[2]);
            if (nl > 1e-9) { N[0] /= nl; N[1] /= nl; N[2] /= nl; }

            /* ------------------------------------------ anisotropic rim --
             * A polished edge is not circular: the long edges are ground on
             * a wheel and bend over a wider span than the short ones. The
             * outward gradient already points along the dominant axis, so
             * weighting the surface tilt by that component gives the long
             * edge its wide, soft bend and leaves the corners tighter - the
             * asymmetry that reads as Apple's material rather than as a
             * bevelled rectangle. aniso = 1.0 leaves the bevel circular. */
            {
                const GlassParams *gpa = glass_params();
                double ax = fabs(gx), ay = fabs(gy);
                double along = ax > ay ? ax : ay;   /* 1 on an edge, ~0.7 in a corner */
                double w = 1.0 - gpa->bevel_aniso * (1.0 - along);
                double tilt = sin(edge_t * 1.5707963267948966) * w;
                double flat = cos(edge_t * 1.5707963267948966);
                N[0] = gx * tilt;
                N[1] = gy * tilt;
                N[2] = flat;
                double nl2 = sqrt(N[0]*N[0] + N[1]*N[1] + N[2]*N[2]);
                if (nl2 > 1e-9) { N[0] /= nl2; N[1] /= nl2; N[2] /= nl2; }
            }

            /* ------------------------------------------- magnification --
             * The sample point is pulled toward the group's centre by a factor
             * that depends only on how far into the slab this pixel is: small
             * at the edge, exactly 1 in the middle. That is what makes a flat
             * rectangle read as a thick lens instead of a frosted pane.
             *
             * The model is adapted from OverShifted/LiquidGlass (MIT) and is
             * the same expression the GPU shader evaluates, constant for
             * constant, so both renderers produce the same image.
             */
            /* Same convention as the shader: 0 at the edge, 1 deep inside.
             * The inset at which the glass becomes optically flat is the
             * bevel depth, so f(1) ~ 1 clears the distortion in the middle. */
            double dist = -d / depth;
            if (dist < 0.0) dist = 0.0;
            if (dist > 1.0) dist = 1.0;
            const GlassParams *gp = glass_params();
            double lensF = 1.0 - gp->lens_b *
                           pow(gp->lens_c * 2.718281828459045,
                               -gp->lens_d * dist - gp->lens_a);
            if (lensF < 0.0) lensF = 0.0;

            /* One exponent per channel: the glass magnifies red and blue by
             * slightly different amounts, which is the chromatic fringe. */
            double fR = pow(lensF, gp->lens_power * (1.0 + G_LENS_DISP));
            double fG = pow(lensF, gp->lens_power);
            double fB = pow(lensF, gp->lens_power * (1.0 - G_LENS_DISP));

            double uR = gcx + (dx - gcx) * fR;
            double vR = gcy + (dy - gcy) * fR;
            double uG = gcx + (dx - gcx) * fG;
            double vG = gcy + (dy - gcy) * fG;
            double uB = gcx + (dx - gcx) * fB;
            double vB = gcy + (dy - gcy) * fB;

            double cR[3], cG[3], cB[3];
            frost_sample(uR, vR, cR);
            frost_sample(uG, vG, cG);
            frost_sample(uB, vB, cB);

            double col[3];
            col[0] = cR[0];
            col[1] = cG[1];
            col[2] = cB[2];

            /* Dither, exactly as the shader does: the magnification maps many
             * pixels onto few samples, which bands without it. */
            {
                double sn = sin((dx * 12.9898 + dy * 78.233)) * 43758.5453;
                double dith = (sn - floor(sn)) - 0.5;
                col[0] += dith * gp->noise;
                col[1] += dith * gp->noise;
                col[2] += dith * gp->noise;
            }

            /* --- Saturation: the blur greyed the backdrop, push it back - */
            double lum = 0.2126 * col[0] + 0.7152 * col[1] + 0.0722 * col[2];
            int ch;
            for (ch = 0; ch < 3; ch++) {
                double v = lum + (col[ch] - lum) * G_K_SATURATION;
                col[ch] = v > 0.0 ? v : 0.0;
            }

            /* ------------------------------------------------ vibrancy --
             * A system surface is not clear glass: it lifts the wallpaper
             * behind it so text stays readable, while the colour still comes
             * through. The lift is strongest in the flat centre and fades to
             * nothing at the rim, so the bevel stays governed by refraction
             * and the centre by legibility - which is exactly how Apple's
             * material behaves: you can read a label over any wallpaper.
             *
             * Contrast is applied before the lift, around mid-grey, because a
             * very bright backdrop would otherwise clip to white the moment
             * it is brightened. */
            {
                const GlassParams *gpv = glass_params();
                double cv_mid = 0.5;
                for (ch = 0; ch < 3; ch++)
                    col[ch] = cv_mid + (col[ch] - cv_mid) * gpv->contrast;
                /* 1 in the middle of the body, 0 at the rim. */
                double inside = 1.0 - edge_t;
                inside = inside * inside * (3.0 - 2.0 * inside);
                double lift = gpv->vibrancy * inside;
                /* Push toward white by `lift`, keeping the hue. */
                for (ch = 0; ch < 3; ch++) {
                    double v = col[ch] + (1.0 - col[ch]) * lift * 0.85;
                    col[ch] = v > 0.0 ? v : 0.0;
                    if (col[ch] > 4.0) col[ch] = 4.0;
                }
            }

            /* --- Beer-Lambert absorption by path length ---------------- */
            double path = 1.0 / (N[2] > 0.14 ? N[2] : 0.14);
            double ar = exp(-o->absorb * (1.0 - tint_r) * path * 0.12);
            double ag = exp(-o->absorb * (1.0 - tint_g) * path * 0.12);
            double ab = exp(-o->absorb * (1.0 - tint_b) * path * 0.12);
            col[0] *= ar;
            col[1] *= ag;
            col[2] *= ab;

            /* Internal scattering. Real frosted glass is not merely a blurred
             * window: it diffuses light through its body, which is why the
             * material reads as a milky solid rather than as a dark filter.
             * Without this term the glass refracts correctly but stays as dim
             * as its backdrop, which looks like tinted plastic. */
            double milk = o->milk;
            /* The material's own hue, exactly as the shader mixes it. */
            double ta = o->tint_alpha * 0.5;
            col[0] = col[0] * (1.0 - ta) + tint_r * ta;
            col[1] = col[1] * (1.0 - ta) + tint_g * ta;
            col[2] = col[2] * (1.0 - ta) + tint_b * ta;
            /* Internal scattering on top of the tint. */
            col[0] = col[0] * (1.0 - milk) + tint_r * milk;
            col[1] = col[1] * (1.0 - milk) + tint_g * milk;
            col[2] = col[2] * (1.0 - milk) + tint_b * milk;

            /* --- The rim band: bright inside the edge on the lit side, with a
             * little darkening opposite it so the slab reads as solid glass. */
            {
                double L2x = -0.40, L2y = -0.55;
                double L2n = sqrt(L2x * L2x + L2y * L2y);
                L2x /= L2n; L2y /= L2n;
                double facing = (gx * L2x + gy * L2y) * 0.5 + 0.5;
                if (facing < 0.0) facing = 0.0;
                if (facing > 1.0) facing = 1.0;
                double band = edge_t * edge_t * edge_t;
                double lit = band * G_EDGE_LIGHT * (0.30 + 0.70 * facing);
                double dark = edge_t * edge_t * G_EDGE_DARKEN * (1.0 - facing);
                col[0] = col[0] * (1.0 - dark) + lit;
                col[1] = col[1] * (1.0 - dark) + lit;
                col[2] = col[2] * (1.0 - dark) + lit;
            }

            /* --- Glow: bloom hugging the rim ---------------------------
             * edge_t is 0 at the boundary and 1 where the bevel ends, so the
             * glow window is defined on that same coordinate. The user can
             * put edge0 above edge1; glass_smoothstep handles the reversed
             * range, which GLSL's builtin would not.
             *
             * glow_bias shifts where the window sits before shaping, which is
             * what lets the bloom be pulled inward off the very edge. */
            {
                const GlassParams *gpg = glass_params();
                if (gpg->glow_weight > 0.0) {
                    double x = edge_t + gpg->glow_bias;
                    double g = glass_smoothstep(gpg->glow_edge0,
                                                gpg->glow_edge1, x);
                    double amt = g * gpg->glow_weight * 0.35;
                    /* Warm-neutral bloom: pure white glow looks like a
                     * clipped highlight, a slight blue keeps it glassy. */
                    col[0] += amt * 0.92;
                    col[1] += amt * 0.96;
                    col[2] += amt * 1.00;
                }
            }

            /* --- Fresnel: Schlick's approximation ---------------------- */
            double ndv = N[2];
            double fr = 1.0 - ndv;
            fr = fr * fr * fr * fr;
            double fres = fr * o->fresnel;
            /* the sky the rim reflects: cool white */
            col[0] += fres * 0.86;
            col[1] += fres * 0.91;
            col[2] += fres * 1.00;

            /* --- Blinn-Phong specular on the bevel --------------------- */
            double ndh = N[0]*hx + N[1]*hy + N[2]*hz;
            if (ndh > 0.0) {
                double spec = pow(ndh, o->shininess) * o->specular;
                /* specular only appears where the bevel is tilted */
                spec *= edge_t;
                col[0] += spec;
                col[1] += spec;
                col[2] += spec;
            }

            /* --- Inner shadow: the thickness of the slab ---------------
             * Light entering the body is absorbed before it reaches the far
             * inner face of the bevel, so the edge away from the key light
             * carries a dark hairline. This is what makes the slab read as
             * thick material rather than as a lit outline drawn on glass.
             * It is confined to the bevel, so the flat centre is untouched. */
            {
                const GlassParams *gps = glass_params();
                if (gps->inner_shadow > 0.0) {
                    double L2x = -0.40, L2y = -0.55;
                    double L2n = sqrt(L2x * L2x + L2y * L2y);
                    L2x /= L2n; L2y /= L2n;
                    double facing2 = (gx * L2x + gy * L2y) * 0.5 + 0.5;
                    if (facing2 < 0.0) facing2 = 0.0;
                    if (facing2 > 1.0) facing2 = 1.0;
                    double shade = edge_t * edge_t * gps->inner_shadow *
                                   (1.0 - facing2);
                    col[0] *= (1.0 - shade);
                    col[1] *= (1.0 - shade);
                    col[2] *= (1.0 - shade);
                }
            }

            /* Opacity: clear in the middle of the slab, opaque at the rim. */
            double body_alpha = G_CLEAR_CENTRE + (1.0 - G_CLEAR_CENTRE) * edge_t;
            double a = cov * o->alpha * body_alpha;
            if (a <= 0.0) continue;
            uint32_t rgb = ((uint32_t)(col[0] > 1 ? 255 : (int)(col[0] * 255 + 0.5)) << 16) |
                           ((uint32_t)(col[1] > 1 ? 255 : (int)(col[1] * 255 + 0.5)) << 8) |
                           (uint32_t)(col[2] > 1 ? 255 : (int)(col[2] * 255 + 0.5));
            cv_blend_px(c, px, py, rgb, a);
        }
    }
}
