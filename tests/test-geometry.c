/*
 * Anything OS - geometry tests.
 *
 * The renderer's rounded-rect distance field is the single definition of every
 * shape in the system: window bodies, dock tiles, keys, meters, and the glass
 * lenses that sit behind them. If it disagrees with the rectangle it was asked
 * to draw, everything is subtly the wrong size.
 *
 * That is not hypothetical. The inside term of the SDF was added without being
 * clamped to zero, so the zero contour sat r/2 inside the requested rect and
 * every rounded rect in the OS came out small - a 54 px dock tile rendered as
 * 42 px. No test caught it because no test asked the renderer what it actually
 * drew. These do.
 *
 * Everything here runs on a plain canvas: no X server, no fonts.
 */
#include "gfx.h"

#include <stdio.h>
#include <stdlib.h>

static int failures, checks;

static void ok(int cond, const char *what) {
    checks++;
    if (cond) printf("  ok   %s\n", what);
    else { printf("  FAIL %s\n", what); failures++; }
}

/* Bounding box of every non-black pixel, which is the shape's true extent. */
typedef struct { int x0, y0, x1, y1, n; } Extent;

static Extent extent_of(Canvas *c) {
    Extent e = { 9999, 9999, -1, -1, 0 };
    int x, y;
    for (y = 0; y < c->h; y++)
        for (x = 0; x < c->w; x++) {
            if ((c->px[(size_t)y * c->w + x] & 0xFFFFFF) == 0) continue;
            e.n++;
            if (x < e.x0) e.x0 = x;
            if (x > e.x1) e.x1 = x;
            if (y < e.y0) e.y0 = y;
            if (y > e.y1) e.y1 = y;
        }
    return e;
}

static void fresh(Canvas *c, int w, int h) {
    cv_init(c, w, h);
    cv_clear(c, 0xFF000000);
}

int main(void) {
    Canvas c;
    Extent e;

    /* --- a rounded rect occupies the rectangle it was given ------------- */
    {
        struct { double x, y, w, h, r; } cases[] = {
            { 20, 20, 54, 54, 13 },     /* dock tile                   */
            { 20, 20, 54, 54,  0 },     /* square corner               */
            { 10, 10, 200, 90, 45 },    /* capsule, r = h/2            */
            { 40, 30, 120, 40,  6 },    /* window title bar            */
            { 50, 50, 100, 100, 50 },   /* circle by construction      */
        };
        int i;
        for (i = 0; i < 5; i++) {
            char what[128];
            fresh(&c, 300, 200);
            cv_round_rect(&c, cases[i].x, cases[i].y, cases[i].w, cases[i].h,
                          cases[i].r, 0xFFFFFF, 1.0);
            e = extent_of(&c);
            /* The extent must match the request to within the one pixel an
             * antialiased edge can bleed into. */
            snprintf(what, sizeof what,
                     "round_rect %.0fx%.0f at %.0f,%.0f r=%.0f spans %.0fx%.0f",
                     cases[i].w, cases[i].h, cases[i].x, cases[i].y,
                     cases[i].r, cases[i].w, cases[i].h);
            ok(abs(e.x0 - (int)cases[i].x) <= 1 &&
               abs(e.y0 - (int)cases[i].y) <= 1 &&
               abs((e.x1 - e.x0 + 1) - (int)cases[i].w) <= 1 &&
               abs((e.y1 - e.y0 + 1) - (int)cases[i].h) <= 1, what);
            cv_free(&c);
        }
    }

    /* --- the corner radius is honoured, not just the box --------------- */
    {
        /* A circle drawn as a rounded rect with r = w/2 = h/2 must be round:
         * its corner pixels are empty and its edge midpoint pixels are not. */
        fresh(&c, 300, 200);
        cv_round_rect(&c, 50, 50, 100, 100, 50, 0xFFFFFF, 1.0);
        int corner = (c.px[50 * c.w + 50] & 0xFFFFFF) != 0;
        int edge   = (c.px[50 * c.w + 100] & 0xFFFFFF) != 0;
        int centre = (c.px[100 * c.w + 100] & 0xFFFFFF) != 0;
        ok(!corner, "a circle's bounding-box corner is empty");
        ok(edge,    "a circle's top edge midpoint is filled");
        ok(centre,  "a circle's centre is filled");
        cv_free(&c);
    }

    /* --- area grows with the square of the size ------------------------ */
    {
        /* A shape that is uniformly too small is easy to miss by eye but shows
         * up as a wrong area. Two tiles at 2:1 must differ by 4x in area. */
        fresh(&c, 300, 200);
        cv_round_rect(&c, 10, 10, 40, 40, 10, 0xFFFFFF, 1.0);
        int small = extent_of(&c).n;
        cv_free(&c);
        fresh(&c, 300, 200);
        cv_round_rect(&c, 10, 10, 80, 80, 20, 0xFFFFFF, 1.0);
        int big = extent_of(&c).n;
        cv_free(&c);
        double ratio = (double)big / (double)(small > 0 ? small : 1);
        ok(ratio > 3.7 && ratio < 4.3, "doubling a tile quadruples its area");
    }

    /* --- the stroke sits inside the rect it outlines ------------------- */
    {
        fresh(&c, 300, 200);
        cv_rrect_stroke(&c, 40, 40, 120, 80, 20, 2.0, 0xFFFFFF, 1.0);
        e = extent_of(&c);
        ok(e.x0 >= 39 && e.y0 >= 39 && e.x1 <= 160 && e.y1 <= 120,
           "a rounded-rect stroke stays within its bounding rect");
        /* And it is a stroke, so the middle must be untouched. */
        ok((c.px[80 * c.w + 100] & 0xFFFFFF) == 0,
           "a rounded-rect stroke leaves the interior empty");
        cv_free(&c);
    }

    /* --- alpha ramps are monotonic ------------------------------------- */
    {
        fresh(&c, 300, 200);
        cv_round_rect_ya(&c, 20, 20, 100, 100, 12, 0xFFFFFF, 1.0, 0.0);
        int top = (c.px[25 * c.w + 70] >> 16) & 0xFF;
        int mid = (c.px[70 * c.w + 70] >> 16) & 0xFF;
        /* The last row of the shape, where the ramp is defined to reach zero. */
        int bot = (c.px[118 * c.w + 70] >> 16) & 0xFF;
        ok(top > mid && mid > bot, "a top-down alpha ramp fades monotonically");
        ok(top > 240, "the ramp starts at full strength");
        /* The ramp is continuous over the height, so the last row above the
         * edge is a few steps from zero rather than exactly zero. What matters
         * is that it is effectively invisible. */
        ok(bot <= 8, "the ramp ends transparent");
        cv_free(&c);
    }

    /* --- segments cover their endpoints and nothing far away ----------- */
    {
        fresh(&c, 300, 200);
        cv_seg(&c, 40, 40, 240, 160, 6, 0xFFFFFF, 1.0);
        e = extent_of(&c);
        ok(e.x0 <= 41 && e.x1 >= 239 && e.y0 <= 41 && e.y1 >= 159,
           "a segment reaches both endpoints");
        ok(e.x0 >= 34 && e.x1 <= 246, "a segment's round caps stay local");
        ok((c.px[40 * c.w + 240] & 0xFFFFFF) == 0,
           "a segment does not fill its bounding box");
        cv_free(&c);
    }

    printf("\n%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
