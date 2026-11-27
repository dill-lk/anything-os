/*
 * Anything OS - Liquid Glass material.
 *
 * Declares the effects in glass.c. A "glass surface" is a rounded rectangle
 * whose interior shows a blurred, saturated, tinted and lensed version of
 * whatever is behind it, plus a specular rim and a soft drop shadow.
 */
#ifndef ANYTHING_GLASS_H
#define ANYTHING_GLASS_H

#include "gfx.h"
#include <stdint.h>

typedef struct {
    double  blur_radius;  /* backdrop blur, in pixels                     */
    double  saturation;   /* >1 pushes chroma back after blurring         */
    double  tint_alpha;   /* 0 = no tint, 1 = solid tint colour           */
    uint32_t tint;        /* the wash colour, 0xRRGGBB                    */
    double  brightness;   /* additive lift, -1..1                         */
    double  lens;         /* centre brightening, 0..0.2                   */
    double  rim;          /* specular edge strength, 0..1                 */
    uint32_t rim_colour;
    double  shadow;       /* drop shadow opacity, 0..1                    */
    double  shadow_spread;
} GlassStyle;

/* Presets tuning the material for each surface it is used on. These live in
 * glass.c so every translation unit shares one definition. */
extern const GlassStyle GLASS_MENUBAR;
extern const GlassStyle GLASS_DOCK;
extern const GlassStyle GLASS_WINDOW;
extern const GlassStyle GLASS_MENU;
extern const GlassStyle GLASS_WIDGET;
extern const GlassStyle GLASS_SHEET;

/* Draw the full material: refract, tint, saturate, lens, rim. */
void glass_surface(Canvas *c, double x, double y, double w, double h,
                   double r, const GlassStyle *st);

/* Specular inner edge, brightness following a top-left light. */
void glass_rim(Canvas *c, double x, double y, double w, double h, double r,
               uint32_t colour, double strength);

/* Soft drop shadow beneath a surface. */
void glass_shadow(Canvas *c, double x, double y, double w, double h, double r,
                  double spread, double alpha);

#endif
