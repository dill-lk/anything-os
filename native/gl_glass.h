/*
 * Anything OS - GPU Liquid Glass backend.
 *
 * The same material as native/optics.c, executed on the graphics processor via
 * OpenGL 3.3 core. This is the path a real laptop uses: the compositor's own
 * framebuffer is uploaded as a texture, blurred on the GPU, and the glass is
 * drawn as one quad per surface with native/glass.frag.
 *
 * Why both backends exist:
 *
 *   * CPU (optics.c)  always correct, no driver required. This is what proves
 *                     the optical model and what runs when a machine has no
 *                     usable GL driver - headless VMs, older laptops, remote
 *                     sessions, or a driver blacklisted after a crash.
 *   * GPU (this file) the fast path on real hardware. A 2560x1600 laptop
 *                     screen with a dozen translucent surfaces is far too much
 *                     work for a single CPU core at 60 Hz.
 *
 * The desktop probes for the GPU path at startup and falls back to the CPU
 * path if anything fails, so a driver problem degrades the frame rate instead
 * of taking the screen down.
 *
 * Build requirement: libGL (GLX) and a GL 3.3 core context.
 */
#ifndef ANYTHING_GL_GLASS_H
#define ANYTHING_GL_GLASS_H

#include "gfx.h"
#include <stdint.h>
#include <X11/Xlib.h>

/* Upper bound on lenses per surface. Must match MAX_LENSES in glass.frag;
 * gl_glass_draw clamps to it before uploading the uniform arrays. */
#define MAX_LENSES 8

/* One glass element: a rounded rectangle in canvas pixels. Mirrors Lens in
 * optics.h so the two backends are interchangeable. */
typedef struct {
    double x, y, w, h, r;
} GlLens;

/* Per-surface optical parameters. Mirrors GlassOptics. */
typedef struct {
    double  ior;
    double  dispersion;
    double  thickness;
    double  bevel;
    double  smooth_k;
    double  frost;
    double  tint_alpha;
    double  milk;       /* unused on the GPU path: see material.h          */
    uint32_t tint;
    double  absorb;
    double  fresnel;
    double  specular;
    double  shininess;
    double  alpha;
} GlOptics;

/* ------------------------------------------------------------ lifecycle */

/*
 * True when a GPU context is live and ready. Anything that fails at any stage
 * leaves this 0 and the caller must use the CPU path: no half-initialised GL
 * state is ever reported as working.
 */
int gl_glass_available(void);

/* Describe why the GPU path is unavailable, for the log. */
const char *gl_glass_status(void);

/*
 * Bring up an offscreen GL 3.3 context that shares the given X display, so
 * results can be blitted back into the X window. Returns 1 on success.
 *
 * Kept separate from the canvas so the context can be created once per session
 * and reused for every frame.
 */
int gl_glass_init(Display *dpy, int width, int height);

/* Resize the offscreen targets, e.g. when the panel resolution changes. */
int gl_glass_resize(int width, int height);

void gl_glass_shutdown(void);

/*
 * Snapshot the canvas and build the frost texture for this frame.
 *
 * Call once per frame, before drawing any glass, exactly like
 * glass_frame_prepare() on the CPU path: every surface then refracts the same
 * backdrop instead of whatever glass happened to be drawn before it.
 *
 * Returns 1 on success. On 0 the caller must use the CPU path for the frame.
 */
int gl_glass_frame_prepare(Canvas *c, double frost_radius);

/* End the frame. The frozen backdrop is dropped so a later frame cannot
 * silently reuse a stale snapshot. */
void gl_glass_frame_release(void);

/*
 * Draw a group of glass lenses. Requires a successful gl_glass_frame_prepare()
 * for the current frame.
 *
 * `backdrop` is the current canvas (what is behind the glass). It is uploaded,
 * blurred on the GPU, and then the lenses are drawn. The composited result is
 * read back into the same canvas, so the rest of the CPU-rendered desktop -
 * text, icons - composites on top of it exactly as it does with the CPU
 * backend.
 *
 * Returns 1 on success, 0 if the GPU path failed for this frame; the caller
 * should then draw with glass_lens_draw() instead.
 */
int gl_glass_draw(Canvas *backdrop, const GlLens *lenses, int n,
                  const GlOptics *opt);

/* Soft shadow, drawn on the GPU. Returns 0 if unavailable. */
int gl_glass_shadow(Canvas *c, double x, double y, double w, double h,
                    double r, double spread, double alpha);

/* Statistics, for the on-screen diagnostics panel. */
typedef struct {
    int      frames;
    double   last_ms;
    double   avg_ms;
    int      fallbacks;
    char     renderer[128];
    char     version[64];
} GlStats;

void gl_glass_stats(GlStats *out);

#endif
