/*
 * Anything OS - live glass parameters.
 *
 * The optics used to be compile-time constants in material.h. That is fine for
 * a fixed look, but the Settings app has to be able to change the material at
 * runtime - and a slider that does not change the render is worse than no
 * slider at all. So the numbers moved here: one mutable struct, read by the CPU
 * renderer and uploaded as uniforms to the GPU renderer.
 *
 * material.h is still the single description of the *defaults*: this block is
 * initialised from it, so the shipped look and the GLSL fallbacks cannot drift.
 *
 * Parameter names follow the upstream OverShifted/LiquidGlass shader so the
 * mapping to its documentation is unambiguous:
 *
 *   u_a, u_b, u_c, u_d, u_fPower   refraction curve
 *   u_noise                        refraction dither
 *   blur iters/radius/downscale    the frost that feeds refraction
 *   glow weight/bias/edge0/edge1   rim bloom
 */
#ifndef ANYTHING_GLASS_PARAMS_H
#define ANYTHING_GLASS_PARAMS_H

#include <stddef.h>

typedef struct {
    /* --- Blur & Noise (the frost the glass refracts) ------------------- */
    int    blur_iters;       /* separable box passes; more = closer to gauss */
    double blur_radius;      /* radius in final pixels                      */
    double blur_downscale;   /* 0.5 = blur at half resolution               */
    double noise;            /* dither amplitude, kills banding             */

    /* --- Refraction: f(t) = 1 - b*(c*e)^(-d*t - a) -------------------- */
    double lens_power;
    double lens_a, lens_b, lens_c, lens_d;

    /* --- Glow (rim bloom) --------------------------------------------- */
    double glow_weight;
    double glow_bias;
    double glow_edge0;
    double glow_edge1;

    /* --- Vibrancy and body shading ------------------------------------
     * These are what separate a vibrant system surface from a clear lens.
     * Kept live for the same reason as the rest: the Settings panel has to be
     * able to change them, and a slider that does nothing is a lie. */
    double vibrancy;      /* backdrop lift at the centre of the body      */
    double contrast;      /* sample contrast before the lift              */
    double inner_shadow;  /* dark hairline inside the unlit edge          */
    double bevel_aniso;   /* 1.0 = circular bevel, 0 = fully axis-aligned */
} GlassParams;

/* The one live instance. Both renderers read it every frame. */
GlassParams *glass_params(void);

/* Restore the shipped defaults (from material.h). */
void glass_params_reset(void);

/* Load/persist to $HOME/.config/anything/glass.conf. Loading a missing or
 * malformed file leaves the defaults intact and reports 0 - it never half
 * applies a partial parse. */
int  glass_params_load(void);
int  glass_params_save(void);

/* Clamp every field into a range the renderers can actually evaluate. Called
 * after any UI edit, so a dragged slider cannot put the optics into a state
 * that divides by zero or produces NaN. */
void glass_params_clamp(GlassParams *p);

/* The blur working resolution factor: 1 / blur_downscale, at least 1. */
int  glass_blur_scale(void);

/* Smoothstep that tolerates edge0 > edge1, which the glow sliders allow.
 * GLSL's smoothstep is undefined for a reversed range, so both renderers use
 * this explicit form instead of the builtin. */
double glass_smoothstep(double e0, double e1, double x);

#endif
