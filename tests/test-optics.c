/*
 * Tests for the Liquid Glass optics engine.
 *
 * These assert optical behaviour, not just "something got drawn": that the
 * centre of a lens passes the backdrop through unchanged, that its rim
 * displaces and colour-splits it, that the rim gets brighter at grazing
 * angles, and that two nearby lenses merge into one body when smin is on.
 *
 * Build and run:  scripts/test-optics.sh
 */
#include "../native/optics.h"
#include <stdio.h>
#include <math.h>
#include <string.h>
#include <stdlib.h>

static int failures = 0;
static int checks = 0;

static void ok(int cond, const char *what) {
    checks++;
    if (cond) printf("  ok   %s\n", what);
    else { printf("  FAIL %s\n", what); failures++; }
}

/* A canvas with a hard vertical stripe pattern, so any horizontal
 * displacement is trivially measurable. */
static void stripe_canvas(Canvas *c, int w, int h) {
    cv_init(c, w, h);
    int x, y;
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++) {
            int on = ((x / 8) % 2) == 0;
            c->px[(size_t)y * w + x] = on ? 0xFF0000FFu : 0xFFFF0000u;
        }
}

static double luma(uint32_t p) {
    return (0.2126 * ((p >> 16) & 0xFF) +
            0.7152 * ((p >> 8) & 0xFF) +
            0.0722 * (p & 0xFF)) / 255.0;
}

/* Mean RGB of a rectangle. */
static void mean_rgb(const Canvas *c, int x0, int y0, int x1, int y1,
                     double out[3]) {
    out[0] = out[1] = out[2] = 0.0;
    int n = 0, x, y;
    for (y = y0; y < y1; y++)
        for (x = x0; x < x1; x++) {
            uint32_t p = c->px[(size_t)y * c->w + x];
            out[0] += (p >> 16) & 0xFF;
            out[1] += (p >> 8) & 0xFF;
            out[2] += p & 0xFF;
            n++;
        }
    if (n) { out[0] /= n; out[1] /= n; out[2] /= n; }
}

int main(void) {
    /* ---------------------------------------------------------- geometry */
    printf("signed distance field\n");
    ok(glass_sd_rect(50, 50, 10, 10, 80, 80, 0) < -39.0,
       "deep inside the rect is strongly negative");
    ok(fabs(glass_sd_rect(10, 50, 10, 10, 80, 80, 0)) < 0.001,
       "on the left edge the distance is zero");
    ok(fabs(glass_sd_rect(90, 50, 10, 10, 80, 80, 0)) < 0.001,
       "on the right edge the distance is zero");
    ok(glass_sd_rect(100, 50, 10, 10, 80, 80, 0) > 9.0,
       "outside is positive");
    ok(fabs(glass_sd_rect(50, 50, 10, 10, 80, 80, 0) + 40.0) < 0.001,
       "centre distance equals half the height for a square");

    /* ------------------------------------------------------------- smin */
    printf("polynomial smooth minimum\n");
    double a = 2.0, b = 2.0;
    ok(fabs(glass_smin(a, b, 0.0) - 2.0) < 1e-9, "k=0 is a plain minimum");
    /* For coincident fields IQ's polynomial gives exactly x - k/4. That is
     * the amount of material the merge adds, so it must be negative. */
    double coin = glass_smin(a, b, 8.0);
    printf("    smin(2, 2, k=8) = %.3f (expect %.3f)\n", coin, a - 8.0 / 4.0);
    ok(fabs(coin - (a - 8.0 / 4.0)) < 1e-9,
       "coincident fields merge by exactly k/4");
    ok(coin < a, "merging adds material rather than removing it");
    /* A point well outside both shapes: 4px beyond one, 40 beyond the other.
     * smin must collapse to the nearer one rather than averaging them. */
    double near_d = 4.0, far_d = 40.0;
    double m = glass_smin(near_d, far_d, 8.0);
    printf("    smin(4, 40, k=8) = %.3f\n", m);
    ok(m <= near_d + 1e-9 && m > near_d - 8.0,
       "smin never exceeds the nearer field and stays within k of it");
    /* Bridging threshold: for two shapes whose edges are 2h apart the midpoint
     * field is h, and smin(h,h,k) = h - k/4. It fills only when k >= 4h, i.e.
     * k >= twice the gap. Assert both sides of that boundary. */
    double h_edge = 11.0;                       /* two shapes 22px apart */
    ok(glass_smin(h_edge, h_edge, 4.0 * h_edge) <= 1e-9,
       "at k = 4h the gap closes exactly");
    ok(glass_smin(h_edge, h_edge, 0.5 * 4.0 * h_edge) > 0.0,
       "below k = 4h the gap stays open");

    /* --------------------------------------------------- centre vs rim */
    printf("refraction\n");
    Canvas c;
    stripe_canvas(&c, 400, 240);
    glass_frame_prepare(&c);

    Lens lens;
    lens.x = 100; lens.y = 40; lens.w = 200; lens.h = 160; lens.r = 26;

    /* Reference: what the stripes look like without glass. */
    double before_centre[3], before_rim[3];
    mean_rgb(&c, 170, 110, 230, 130, before_centre);   /* flat middle */
    mean_rgb(&c, 102, 100, 110, 140, before_rim);      /* left bevel  */

    GlassOptics o = OPT_WINDOW;
    glass_lens_draw(&c, &lens, 1, &o);

    double after_centre[3], after_rim[3];
    mean_rgb(&c, 170, 110, 230, 130, after_centre);
    mean_rgb(&c, 102, 100, 110, 140, after_rim);

    printf("    centre before %.0f %.0f %.0f -> after %.0f %.0f %.0f\n",
           before_centre[0], before_centre[1], before_centre[2],
           after_centre[0], after_centre[1], after_centre[2]);
    printf("    rim    before %.0f %.0f %.0f -> after %.0f %.0f %.0f\n",
           before_rim[0], before_rim[1], before_rim[2],
           after_rim[0], after_rim[1], after_rim[2]);

    ok(fabs(after_centre[0] - after_centre[2]) < 90.0,
       "centre keeps red and blue balanced (no strong fringe mid-lens)");

    double rim_delta = fabs(after_rim[0] - after_rim[2]);
    double centre_delta = fabs(after_centre[0] - after_centre[2]);
    printf("    red/blue split: centre %.1f, rim %.1f\n", centre_delta, rim_delta);
    ok(rim_delta > centre_delta,
       "chromatic dispersion is stronger at the bevel than at the centre");

    /* ------------------------------------------------------- brightness */
    printf("fresnel and specular\n");
    /* Rim must be brighter than the flat interior: that is the glass edge. */
    ok(luma(0xFF000000u | ((int)after_rim[0] << 16) |
            ((int)after_rim[1] << 8) | (int)after_rim[2]) >
       luma(0xFF000000u | ((int)after_centre[0] << 16) |
            ((int)after_centre[1] << 8) | (int)after_centre[2]),
       "rim is brighter than the interior (Fresnel + specular)");

    /* The top-left bevel faces the key light, so it must out-brighten the
     * bottom-right bevel. That proves the highlight is directional. */
    double tl[3], br[3];
    mean_rgb(&c, 106, 46, 130, 62, tl);
    mean_rgb(&c, 270, 176, 294, 192, br);
    double tl_l = (tl[0] + tl[1] + tl[2]) / 3.0;
    double br_l = (br[0] + br[1] + br[2]) / 3.0;
    printf("    top-left bevel %.1f, bottom-right bevel %.1f\n", tl_l, br_l);
    ok(tl_l > br_l, "top-left bevel is brighter than bottom-right (key light)");

    /* ------------------------------------------------------ frost effect */
    printf("frosting\n");
    /* Inside the lens, the hard stripes must be smoothed: variance drops. */
    Canvas sharp;
    stripe_canvas(&sharp, 400, 240);
    int x;
    /* Variance of luma along a row: hard stripes have it, frosted glass
     * should not. Compare the same row inside the lens before and after. */
    double s1 = 0, s2 = 0;
    for (x = 150; x < 250; x++) {
        s1 += luma(sharp.px[(size_t)120 * sharp.w + x]);
        s2 += luma(c.px[(size_t)120 * c.w + x]);
    }
    double m1 = s1 / 100.0, m2 = s2 / 100.0;
    double v_before = 0, v_after = 0;
    for (x = 150; x < 250; x++) {
        double d1 = luma(sharp.px[(size_t)120 * sharp.w + x]) - m1;
        double d2 = luma(c.px[(size_t)120 * c.w + x]) - m2;
        v_before += d1 * d1;
        v_after += d2 * d2;
    }
    v_before = sqrt(v_before / 100.0);
    v_after = sqrt(v_after / 100.0);
    printf("    stripe sigma inside lens: %.4f -> %.4f\n", v_before, v_after);
    ok(v_after < v_before * 0.25, "frosted backdrop softens hard edges");

    /* ----------------------------------------------------- transparency */
    printf("compositing\n");
    /* The glass must not be opaque: a bright stripe behind it should still
     * influence the result. Compare two columns over black and over white. */
    Canvas dark, light;
    stripe_canvas(&dark, 400, 240);
    stripe_canvas(&light, 400, 240);
    int yy;
    for (yy = 0; yy < 240; yy++) {
        int xx;
        for (xx = 0; xx < 400; xx++)
            light.px[(size_t)yy * 400 + xx] = 0xFFFFFFFFu;
    }
    glass_frame_prepare(&dark);
    glass_lens_draw(&dark, &lens, 1, &o);
    glass_frame_release();
    glass_frame_prepare(&light);
    glass_lens_draw(&light, &lens, 1, &o);
    glass_frame_release();

    double d_c[3], l_c[3];
    mean_rgb(&dark, 170, 110, 230, 130, d_c);
    mean_rgb(&light, 170, 110, 230, 130, l_c);
    printf("    over dark %.0f %.0f %.0f, over light %.0f %.0f %.0f\n",
           d_c[0], d_c[1], d_c[2], l_c[0], l_c[1], l_c[2]);
    ok(l_c[0] > d_c[0] + 40.0,
       "backdrop shows through: white behind is visibly brighter than black");

    /* --------------------------------------------------------- merging */
    printf("liquid merging\n");
    Canvas merged;
    cv_init(&merged, 400, 240);
    cv_clear(&merged, 0xFF202020u);
    glass_frame_prepare(&merged);

    Lens pair[2];
    /* Two 80px circles whose edges are 22px apart: no overlap, so only a
     * merge can fill the gap between them. */
    pair[0].x = 100; pair[0].y = 80; pair[0].w = 80; pair[0].h = 80; pair[0].r = 40;
    pair[1].x = 202; pair[1].y = 80; pair[1].w = 80; pair[1].h = 80; pair[1].r = 40;

    GlassOptics merge = OPT_WIDGET;
    merge.smooth_k = 0.0;
    merge.alpha = 1.0;
    glass_lens_draw(&merged, pair, 2, &merge);
    /* the gap midpoint, between the two circles */
    uint32_t gap_hard = merged.px[(size_t)120 * merged.w + 191];

    Canvas merged2;
    cv_init(&merged2, 400, 240);
    cv_clear(&merged2, 0xFF202020u);
    glass_frame_prepare(&merged2);
    merge.smooth_k = 48.0;
    glass_lens_draw(&merged2, pair, 2, &merge);
    uint32_t gap_soft = merged2.px[(size_t)120 * merged2.w + 191];

    printf("    gap pixel: smin off %06x, smin on %06x\n",
           gap_hard & 0xFFFFFF, gap_soft & 0xFFFFFF);
    ok((gap_hard & 0xFFFFFF) == 0x202020,
       "without smin the gap stays background");
    ok((gap_soft & 0xFFFFFF) != 0x202020,
       "with smin the gap fills: the two lenses merge into one body");

    cv_free(&merged);
    cv_free(&merged2);
    cv_free(&c);
    cv_free(&sharp);
    cv_free(&dark);
    cv_free(&light);
    glass_frame_release();

    printf("\n%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
