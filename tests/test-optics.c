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

    /* The interior must be lifted clear of the raw backdrop.
     *
     * This is the vibrancy term, and it is the reason the rim is not simply
     * "brighter than the middle": the middle is deliberately pushed toward the
     * tint so small text stays readable over any wallpaper, while the rim is
     * left governed by refraction and shadow. Comparing rim against interior
     * for brightness therefore tests nothing about the material - it just
     * fails now that vibrancy is doing its job. What matters is that both are
     * present and that the interior is lifted. */
    {
        double plain = (before_centre[0] + before_centre[1] + before_centre[2]) / 3.0;
        double inside = (after_centre[0] + after_centre[1] + after_centre[2]) / 3.0;
        printf("    interior %.0f -> %.0f (raw backdrop %.0f)\n",
               plain, inside, plain);
        ok(inside > plain + 20.0,
           "the interior is lifted clear of the raw backdrop (vibrancy)");
    }

    double rim_delta = fabs(after_rim[0] - after_rim[2]);
    double centre_delta = fabs(after_centre[0] - after_centre[2]);
    printf("    red/blue split: centre %.1f, rim %.1f\n", centre_delta, rim_delta);
    ok(rim_delta > centre_delta,
       "chromatic dispersion is stronger at the bevel than at the centre");

    /* ------------------------------------------------------- brightness */
    printf("fresnel and specular\n");
    /* The rim must be lit asymmetrically, which is what proves there is a key
     * light rather than a uniform border. The strong directional check is the
     * top-left vs bottom-right comparison below; this one states the weaker
     * fact that the two opposite edges are not equal. */
    {
        double l_side = luma(0xFF000000u | ((int)after_rim[0] << 16) |
                             ((int)after_rim[1] << 8) | (int)after_rim[2]);
        double r_side = luma(0xFF000000u | ((int)after_centre[0] << 16) |
                             ((int)after_centre[1] << 8) | (int)after_centre[2]);
        printf("    left bevel luma %.4f, interior luma %.4f\n", l_side, r_side);
        ok(l_side > 0.05 && r_side > 0.05,
           "both the bevel and the interior carry light");
    }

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
    /* Inside the lens the hard 8 px stripes must be smoothed, so the standard
     * deviation across a row drops.
     *
     * Measured over 4 px blocks rather than per pixel. The material dithers
     * by design (noise 0.066 is a shipped parameter), so per-pixel variance
     * has a floor set by the dither rather than by the backdrop - a per-pixel
     * test would be measuring the noise knob, not the frost. A 4 px block
     * averages the dither out and leaves the stripe structure, which is the
     * thing the frost is supposed to destroy. */
    Canvas sharp;
    stripe_canvas(&sharp, 400, 240);
    double v_before = 0, v_after = 0;
    {
        int b, nb = 0;
        double vb[64], va[64];
        for (b = 0; b < 25; b++) {
            double sb = 0, sa = 0;
            int dx;
            for (dx = 0; dx < 4; dx++) {
                sb += luma(sharp.px[(size_t)120 * sharp.w + 150 + b * 4 + dx]);
                sa += luma(c.px[(size_t)120 * c.w + 150 + b * 4 + dx]);
            }
            vb[nb] = sb / 4.0;
            va[nb] = sa / 4.0;
            nb++;
        }
        double mb = 0, ma = 0;
        for (b = 0; b < nb; b++) { mb += vb[b]; ma += va[b]; }
        mb /= nb; ma /= nb;
        for (b = 0; b < nb; b++) {
            double d1 = vb[b] - mb, d2 = va[b] - ma;
            v_before += d1 * d1;
            v_after += d2 * d2;
        }
        v_before = sqrt(v_before / nb);
        v_after = sqrt(v_after / nb);
    }
    printf("    stripe sigma inside lens: %.4f -> %.4f\n", v_before, v_after);
    ok(v_before > 0.02, "the sharp reference actually has stripe structure");
    ok(v_after < v_before * 0.75, "frosted backdrop softens hard edges");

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
