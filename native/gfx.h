/*
 * Anything OS - software renderer.
 *
 * A small 2D drawing library that composites into a plain 32-bit ARGB buffer
 * entirely on the CPU. Shapes are antialiased by evaluating coverage with a
 * signed-distance function, and every operation alpha-blends. Text is
 * rasterised with Xft into a 1-bit mask, cached, then blended with the same
 * alpha maths.
 *
 * Keeping all drawing here means the desktop code deals only in layout, and
 * the renderer stays testable on its own: it needs no X server at all beyond
 * an Xft font, and can write PPM files for inspection.
 */
#ifndef ANYTHING_GFX_H
#define ANYTHING_GFX_H

#include <stdint.h>

typedef struct {
    int w, h;
    uint32_t *px;      /* 0xAARRGGBB, row-major */
} Canvas;

int  cv_init(Canvas *c, int w, int h);
void cv_free(Canvas *c);

/* --- primitives -------------------------------------------------------- */
void cv_clear(Canvas *c, uint32_t argb);
void cv_blend_px(Canvas *c, int x, int y, uint32_t rgb, double a);

/* Filled rectangle with antialiased rounded corners. */
void cv_round_rect(Canvas *c, double x, double y, double w, double h,
                   double r, uint32_t rgb, double alpha);

void cv_rect(Canvas *c, double x, double y, double w, double h,
             uint32_t rgb, double alpha);

void cv_circle(Canvas *c, double cx, double cy, double r,
               uint32_t rgb, double alpha);

/* Vertical linear gradient. */
void cv_gradient(Canvas *c, int x, int y, int w, int h,
                 uint32_t top, uint32_t bot);

/* Rounded rect filled with a vertical *alpha* ramp of one colour. This is how
 * a sheen is drawn: the shape is the tile, the light fades down it. Doing the
 * fade with a handful of stacked bars (the first attempt) leaves visible band
 * edges across the icon. */
void cv_round_rect_ya(Canvas *c, double x, double y, double w, double h,
                      double r, uint32_t rgb, double a_top, double a_bot);

/* Outline of a rounded rect: a stroke, not a fill. A capsule is not a circle,
 * so an annulus cannot draw its edge. */
void cv_rrect_stroke(Canvas *c, double x, double y, double w, double h,
                     double r, double thickness, uint32_t rgb, double alpha);

/* Antialiased annulus. A ring drawn as a circle of dots every few degrees is
 * not a ring: at icon size the gaps are wider than the dots, which turns the
 * edge into a stipple. */
void cv_ring(Canvas *c, double cx, double cy, double radius, double thickness,
             uint32_t rgb, double alpha);

/* Thick line segment with round caps, antialiased. Glyphs are strokes, so this
 * is the primitive a glyph should be built from - not a chain of discs, and
 * not the UI font scaled down to 9 px, which is unreadable. */
void cv_seg(Canvas *c, double x0, double y0, double x1, double y1,
            double width, uint32_t rgb, double alpha);

/* Soft round shadow behind a rounded rect. */
void cv_shadow(Canvas *c, double x, double y, double w, double h,
               double r, double spread, double alpha);

/* 1px line, no antialiasing needed at these sizes. */
void cv_hline(Canvas *c, int x, int y, int w, uint32_t rgb, double alpha);

/* --- text -------------------------------------------------------------- */
struct _XftFont;
struct _XftDraw;

typedef struct {
    struct _XftDraw *draw;    /* created once, bound to a 1x1 pixmap */
    struct _XftFont *font;
    int height, ascent;
} GfxFont;

/* --- compositing ------------------------------------------------------- */

/*
 * Clip subsequent writes to a rounded rect. Drawing into a Canvas that has
 * been "pushed" is masked to the shape, so window content can be painted
 * normally and still get rounded corners and antialiased edges.
 */
void cv_push_clip(Canvas *c, double x, double y, double w, double h, double r);
void cv_pop_clip(Canvas *c);

/* Increase overall contrast/saturation of a region, used to give glass
 * surfaces a livelier backdrop. */
void cv_saturate_region(Canvas *c, int x, int y, int w, int h, double s);

/* Write a PPM file, for checking output without a display. */
int cv_write_ppm(const Canvas *c, const char *path);
/* Write a PNG file. */
int cv_write_png(const Canvas *c, const char *path);

#endif
