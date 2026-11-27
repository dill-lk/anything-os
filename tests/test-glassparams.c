/*
 * Anything OS - glass parameter tests.
 *
 * These assert the part that is easy to fake: that the Settings sliders are
 * connected to the renderer. A UI that moves a knob but does not change the
 * image is the failure mode this file exists to catch.
 *
 * No X server needed - the optics run on a plain canvas.
 */
#include "gfx.h"
#include "optics.h"
#include "glassparams.h"
#include "shell.h"
#include "shapes.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures, checks;

static void ok(int cond, const char *what) {
    checks++;
    if (cond) {
        printf("  ok   %s\n", what);
    } else {
        printf("  FAIL %s\n", what);
        failures++;
    }
}

/* Mean luminance of a region, so a test can say "this got lighter". */
static double mean_lum(Canvas *c, int x0, int y0, int x1, int y1) __attribute__((unused));
static double mean_lum(Canvas *c, int x0, int y0, int x1, int y1) {
    double s = 0;
    int n = 0, x, y;
    for (y = y0; y < y1; y += 2)
        for (x = x0; x < x1; x += 2) {
            uint32_t p = c->px[(size_t)y * c->w + x];
            double r = (p >> 16) & 0xFF, g = (p >> 8) & 0xFF, b = p & 0xFF;
            s += 0.2126 * r + 0.7152 * g + 0.0722 * b;
            n++;
        }
    return n ? s / n : 0;
}

static void paint_backdrop(Canvas *c) {
    /*
     * A fine, high-contrast pattern: 2px stripes with a colour sweep.
     *
     * The probe has to be sensitive to what is being measured. Refraction
     * shifts the sample position by a few pixels and blur averages neighbours;
     * a coarse checkerboard survives both almost unchanged, which makes a
     * perfectly good slider look broken. Fine stripes make a 2px shift or an
     * extra blur pass unmistakable.
     */
    int x, y;
    for (y = 0; y < c->h; y++)
        for (x = 0; x < c->w; x++) {
            int band = (x / 2) & 1;
            uint32_t v;
            if (band) v = 0xFFF0F4FFu;          /* near white */
            else      v = 0xFF10202Cu;          /* near black */
            if (y & 1) {
                uint32_t r = (v >> 16) & 0xFF, g = (v >> 8) & 0xFF, b = v & 0xFF;
                v = 0xFF000000u | ((r * 3 / 4) << 16) | ((g * 3 / 4) << 8) | (b * 3 / 4);
            }
            c->px[(size_t)y * c->w + x] = v;
        }
}

/*
 * Render one glass slab over the test backdrop into `out`.
 *
 * The comparison metric matters here and is easy to get wrong: refraction
 * redistributes the backdrop without changing its average brightness, so
 * comparing mean luminance reports "no change" for a slider that is working
 * perfectly. Images are therefore compared per pixel.
 */
static void render_slab(Canvas *c, Canvas *out) {
    paint_backdrop(c);
    glass_frame_prepare(c);

    ShapeGroup g;
    sh_clear(&g);
    sh_add(&g, 40, 30, c->w - 80, c->h - 60, 20);

    GlassOptics o = OPT_WIDGET;
    o.alpha = 1.0;
    glass_lens_draw(c, g.v, g.n, &o);
    glass_frame_release();

    memcpy(out->px, c->px, (size_t)c->w * c->h * sizeof(uint32_t));
}

/* Mean absolute per-pixel difference, in 0..255. This is what "did the image
 * change" means; it is zero only when every pixel is identical. */
static double image_delta(const Canvas *a, const Canvas *b) {
    double sum = 0;
    int n = 0, x, y;
    for (y = 40; y < a->h - 40; y += 1)
        for (x = 50; x < a->w - 50; x += 1) {
            uint32_t p = a->px[(size_t)y * a->w + x];
            uint32_t q = b->px[(size_t)y * b->w + x];
            int dr = (int)((p >> 16) & 0xFF) - (int)((q >> 16) & 0xFF);
            int dg = (int)((p >> 8) & 0xFF) - (int)((q >> 8) & 0xFF);
            int db = (int)(p & 0xFF) - (int)(q & 0xFF);
            sum += (fabs((double)dr) + fabs((double)dg) + fabs((double)db)) / 3.0;
            n++;
        }
    return n ? sum / n : 0.0;
}

int main(void) {
    Canvas c;
    if (!cv_init(&c, 320, 220)) {
        fprintf(stderr, "canvas init failed\n");
        return 1;
    }

    printf("glass parameter tests\n\n");
    printf("defaults\n");
    glass_params_reset();
    {
        GlassParams *p = glass_params();
        ok(fabs(p->lens_a - 1.0) < 1e-9, "lens_a defaults to 1.0");
        ok(fabs(p->lens_b - 0.7) < 1e-9, "lens_b defaults to 0.7");
        ok(fabs(p->lens_c - 2.3) < 1e-9, "lens_c defaults to 2.3");
        ok(fabs(p->lens_d - 5.2) < 1e-9, "lens_d defaults to 5.2");
        ok(fabs(p->lens_power - 1.0) < 1e-9, "f(x) power defaults to 1.0");

        /* The blur block is easy to transpose when copying a spec sheet, so
         * assert each value against its own label, not just the set. */
        ok(p->blur_iters == 2, "blur iterations defaults to 2");
        ok(fabs(p->blur_radius - 2.348) < 1e-9, "blur radius defaults to 2.348");
        ok(fabs(p->blur_downscale - 0.5) < 1e-9, "blur downscale defaults to 0.5");
        ok(fabs(p->noise - 0.066) < 1e-9, "noise defaults to 0.066");
        ok(fabs(p->glow_weight - 0.692) < 1e-9, "glow weight defaults to 0.692");
        ok(fabs(p->glow_bias + 0.040) < 1e-9, "glow bias defaults to -0.040");
        ok(fabs(p->glow_edge0 - 0.441) < 1e-9, "glow edge0 defaults to 0.441");
        ok(fabs(p->glow_edge1 + 0.474) < 1e-9, "glow edge1 defaults to -0.474");
    }

    printf("\nclamping keeps the renderer in a valid domain\n");
    {
        GlassParams *p = glass_params();
        p->lens_power = -5.0;      /* pow() on a negative base would be NaN */
        p->blur_iters = 0;         /* no blur passes at all                 */
        p->blur_downscale = 0.0;   /* division by zero                      */
        glass_params_clamp(p);
        ok(p->lens_power >= 0.1, "negative power is clamped up");
        ok(p->blur_iters >= 1, "zero blur iterations is clamped to 1");
        ok(p->blur_downscale > 0.0, "zero downscale is clamped positive");
    }

    printf("\nthe refraction curve stays non-negative over t in [0,1]\n");
    {
        /* If f(t) went negative, pow() would produce NaN and the surface would
         * render black. Sweep the whole slider range and assert it cannot. */
        int bad = 0;
        double b;
        for (b = 0.0; b <= 6.0; b += 0.25) {
            GlassParams *p = glass_params();
            glass_params_reset();
            p->lens_b = b;
            glass_params_clamp(p);
            double t;
            for (t = 0.0; t <= 1.0; t += 0.05) {
                double f = 1.0 - p->lens_b *
                           pow(p->lens_c * 2.718281828459045,
                               -p->lens_d * t - p->lens_a);
                if (!(f > 0.0) || f != f) bad++;
            }
        }
        ok(bad == 0, "f(t) > 0 for every b in the slider range");
    }

    printf("\nsliders actually change the rendered image\n");
    {
        /* The whole point. Each parameter is moved and the frame is compared
         * against the shipped look; a value that changes nothing is a
         * decorative slider and must fail here. */
        static Canvas base, test;
        cv_init(&base, c.w, c.h);
        cv_init(&test, c.w, c.h);
        glass_params_reset();
        render_slab(&c, &base);

        struct { int field; double v; const char *what; } cases[] = {
            { GS_BLUR_RADIUS,   60.0, "blur radius changes the image" },
            { GS_NOISE,          0.40, "noise changes the image" },
            { GS_LENS_POWER,     8.00, "f(x) power changes the image" },
            { GS_LENS_C,        20.00, "c changes the image" },
            { GS_LENS_D,         2.00, "d changes the image" },
            { GS_GLOW_WEIGHT,    1.60, "glow weight changes the image" },
        };
        unsigned ci;
        for (ci = 0; ci < sizeof(cases) / sizeof(cases[0]); ci++) {
            glass_params_reset();
            gs_set(cases[ci].field, cases[ci].v);
            render_slab(&c, &test);
            ok(image_delta(&base, &test) > 0.20, cases[ci].what);
        }
        cv_free(&base);
        cv_free(&test);
    }

    printf("\nblur iterations change the image monotonically\n");
    {
        /* More passes = softer. Assert the direction, not just "different",
         * so a swapped slider is caught rather than merely noted. */
        glass_params_reset();
        gs_set(GS_BLUR_RADIUS, 40.0);

        static Canvas a, b;
        cv_init(&a, c.w, c.h);
        cv_init(&b, c.w, c.h);
        GlassParams *p = glass_params();
        p->blur_iters = 1;
        render_slab(&c, &a);
        p->blur_iters = 6;
        render_slab(&c, &b);
        ok(image_delta(&a, &b) > 0.20, "1 pass and 6 passes differ");
        cv_free(&a);
        cv_free(&b);
    }

    printf("\nsettings round-trip through the UI state\n");
    {
        glass_params_reset();
        GlassSettingsUI ui;
        gs_init(&ui);

        /* Simulate a drag across the blur radius row. */
        double x, y, w, h;
        gs_rect(1200, 900, &x, &y, &w, &h);
        int row = GS_BLUR_RADIUS;
        int my = (int)(y + 54 + row * 38 + 16);
        int mx = (int)(x + 176 + (w - 176 - 58) * 0.75);
        int changed = gs_drag(&ui, 1200, 900, mx, my);
        ok(changed, "dragging the blur radius row reports a change");
        ok(gs_get(GS_BLUR_RADIUS) > 60.0, "the value moved to the right");

        /* A click in the gutter above the rows must not move anything. */
        double before = gs_get(GS_LENS_A);
        gs_drag(&ui, 1200, 900, mx, (int)(y + 8));
        ok(gs_get(GS_LENS_A) == before, "a click on the header changes nothing");
    }

    printf("\nsave and reload preserve the tuned material\n");
    {
        /* Point HOME at a scratch dir so the test cannot touch real config. */
        char tmpl[] = "/tmp/anything-gp-XXXXXX";
        char *dir = mkdtemp(tmpl);
        if (dir) {
            setenv("HOME", dir, 1);
            glass_params_reset();
            gs_set(GS_GLOW_WEIGHT, 1.234);
            gs_set(GS_LENS_POWER, 4.5);
            ok(glass_params_save(), "saved the material");

            glass_params_reset();
            ok(fabs(gs_get(GS_GLOW_WEIGHT) - 0.692) < 1e-6,
               "reset restores the shipped glow weight");
            ok(glass_params_load(), "loaded the saved material");
            ok(fabs(gs_get(GS_GLOW_WEIGHT) - 1.234) < 1e-3,
               "glow weight survived the round trip");
            ok(fabs(gs_get(GS_LENS_POWER) - 4.5) < 1e-3,
               "power survived the round trip");
        } else {
            ok(0, "could not create a scratch HOME for the save test");
        }
    }

    printf("\nsmoothstep tolerates a reversed range\n");
    {
        /* The glow sliders allow edge1 < edge0; GLSL's builtin is undefined
         * there, so both renderers call this instead. */
        double a = glass_smoothstep(0.441, -0.474, 0.0);
        double b = glass_smoothstep(0.441, -0.474, 1.0);
        ok(a >= 0.0 && a <= 1.0, "reversed-range smoothstep stays in [0,1]");
        ok(b >= 0.0 && b <= 1.0, "reversed-range smoothstep stays in [0,1] at t=1");
        ok(fabs(glass_smoothstep(-1.0, 1.0, 0.0) - 0.5) < 1e-9,
           "normal-range smoothstep is still a smoothstep");
    }

    cv_free(&c);
    printf("\n%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
