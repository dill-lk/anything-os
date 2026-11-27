/*
 * Anything OS - Liquid Glass optics engine.
 *
 * A CPU implementation of the optical model behind "Liquid Glass": every glass
 * element is a signed distance field (SDF) that is turned into a curved 2.5D
 * lens, and light is bent through that lens with real geometry rather than with
 * faked gradients.
 *
 * Per pixel, inside a glass shape:
 *
 *   1. SDF          d = smin over all shapes, so nearby elements merge like
 *                   liquid (polynomial smooth minimum, the "gooey" blend).
 *   2. Normal       the SDF gradient gives the outward direction; mapping the
 *                   distance through a quarter-circle bevel profile gives a
 *                   true 3D surface normal N - flat at the centre, tilted at
 *                   the rim, exactly like a machined glass slab.
 *   3. Refraction   Snell's law via refract(I, N, eta) with a real IOR. R, G
 *                   and B use slightly different IORs, so the bevel splits the
 *                   background into colour fringes: chromatic dispersion.
 *   4. Frost        the sampled backdrop comes from a multi-pass blurred
 *                   texture, so the glass reads as thick rather than as a
 *                   transparent sticker.
 *   5. Fresnel      Schlick's approximation, so grazing angles near the rim
 *                   reflect more, the way real glass does.
 *   6. Specular     Blinn-Phong highlight from a top-left light, drawn along
 *                   the curved bevel as a crisp moving highlight.
 *   7. Tint         Beer-Lambert absorption, which colours the glass by
 *                   thickness without washing out contrast the way plain alpha
 *                   compositing does.
 *
 * This is the same optical stack a GPU shader would run. It is written against
 * a plain 32-bit framebuffer because the target machines (virtual machines with
 * a standard VGA adapter) have no GL driver at all - the reason the desktop is
 * a CPU renderer in the first place.
 */
#ifndef ANYTHING_OPTICS_H
#define ANYTHING_OPTICS_H

#include "gfx.h"
#include <stdint.h>

/* One glass element: a rounded rectangle in canvas pixels. */
typedef struct {
    double x, y, w, h, r;
} Lens;

/* Optical properties of the material. */
typedef struct {
    double ior;         /* index of refraction, glass is 1.45 - 1.52        */
    double dispersion;  /* IOR spread between R and B; drives colour fringing*/
    double thickness;   /* optical thickness in pixels; drives displacement */
    double bevel;       /* width of the curved edge, in pixels              */
    double smooth_k;    /* smin merge radius, in pixels (0 = no merging)    */
    double frost;       /* backdrop blur radius in texture pixels           */
    double tint_alpha;  /* how much of `tint` is mixed in                   */
    double milk;        /* internal scattering; 0 keeps the crisp optics1 look*/
    uint32_t tint;      /* absorption colour, 0xRRGGBB                      */
    double absorb;      /* Beer-Lambert strength                            */
    double fresnel;     /* rim reflection strength, 0..1                    */
    double specular;    /* specular highlight strength, 0..1                */
    double shininess;   /* Blinn-Phong exponent; higher = tighter highlight */
    double alpha;       /* overall opacity of the drawn glass               */
} GlassOptics;

/* ---- frame lifecycle --------------------------------------------------- */
/*
 * The blurred backdrop is built once per frame and reused by every glass
 * surface, otherwise a full-screen blur would run once per window.
 *   glass_frame_prepare()  snapshot the canvas and build the frost texture
 *   glass_lens_draw()      draw one or more merged lenses
 *   glass_frame_release()  free the texture
 */
void glass_frame_prepare(Canvas *c);
void glass_frame_release(void);

/* Draw a set of lenses merged with smin, as one continuous glass body. */
void glass_lens_draw(Canvas *c, const Lens *lenses, int n,
                     const GlassOptics *opt);

/* A soft drop shadow (no refraction; shadows are pure occlusion). */
void glass_lens_shadow(Canvas *c, double x, double y, double w, double h,
                       double r, double spread, double alpha);

/* Presets. */
extern const GlassOptics OPT_MENUBAR;
extern const GlassOptics OPT_DOCK;
extern const GlassOptics OPT_WINDOW;
extern const GlassOptics OPT_MENU;
extern const GlassOptics OPT_WIDGET;

/* Exposed for tests: the SDF and the merge, so their behaviour can be
 * asserted directly instead of being inferred from pixels. */
double glass_sd_rect(double px, double py, double x, double y,
                     double w, double h, double r);
double glass_smin(double a, double b, double k);

#endif
