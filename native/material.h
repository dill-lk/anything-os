/*
 * Anything OS - one description of the glass material, shared by both
 * renderers.
 *
 * The CPU renderer (optics.c) and the GPU renderer (gl_glass.c + glass.frag)
 * must agree on what the material *is*. If each kept its own copy of the
 * parameters they would drift, and the "same" UI would look different depending
 * on whether a laptop had a working driver - the worst possible bug for a
 * design-led desktop.
 *
 * So the values live here once. This header is compiled twice:
 *
 *   * by C, as data the CPU renderer reads;
 *   * pasted into the fragment shader by the build, with MATERIAL_GLSL defined
 *     so the same numbers appear as GLSL constants.
 *
 * Keep it to plain numbers and this stays valid in both languages.
 */
#ifndef ANYTHING_MATERIAL_H
#define ANYTHING_MATERIAL_H

#ifdef MATERIAL_GLSL
/* ---------------------------------------------------------------- GLSL --- */
#define M(name) const float name
#else
/* ------------------------------------------------------------------ C  --- */
/* `static` matters: in C a plain file-scope `const` has external linkage, so
 * this header included by two translation units would define the same symbol
 * twice and fail to link. Internal linkage keeps one private copy per file,
 * which is what a constants header needs. */
#define M(name) static const double name
#endif

/* Optical constants of the glass itself. */
M(G_K_IOR)        = 1.50;   /* index of refraction: soda-lime glass        */
M(G_K_DISPERSION) = 0.035;  /* IOR spread between red and blue -> fringes  */
M(G_K_BEVEL)      = 12.0;   /* curved edge width, pixels                   */

/* Frosting: the backdrop is blurred at quarter resolution, then sampled. */
M(G_K_FROST)      = 22.0;   /* blur radius in canvas pixels                */

/* ------------------------------------------------------ vibrancy lift ----
 * Apple's material is not only a lens: it is a *vibrant* lens. Behind a
 * system surface the wallpaper is pushed brighter and higher in contrast so
 * text stays legible over it, while the colour still bleeds through. A pure
 * refraction keeps the backdrop's own luminance, which is why clear glass over
 * a dark wallpaper reads as a grey rectangle rather than as a lit surface.
 *
 * VIBRANCY is the fraction applied at the centre of the body, fading out over
 * the bevel so the rim stays governed by the optics rather than by this lift.
 * CONTRAST pulls the sample away from mid-grey before the lift, which keeps a
 * bright wallpaper from washing the surface out to flat white.
 */
M(G_VIBRANCY)     = 0.34;
M(G_CONTRAST)     = 1.10;

/* ------------------------------------------------------ inner shadow -----
 * The dark hairline just inside the top edge of a real glass slab. It exists
 * because the slab is thick: light that has travelled through the body is
 * absorbed before it reaches the far inner face of the bevel. Without it the
 * top edge reads as a bright outline rather than as material thickness.
 *
 * Applied on the side *away* from the key light, and scaled by how deep into
 * the bevel the pixel is, so it never touches the flat centre.
 */
M(G_INNER_SHADOW) = 0.16;

/* ----------------------------------------------------- anisotropic rim ----
 * Real machined glass does not have a circular bevel: the edge is polished on
 * a wheel, which tilts the surface more steeply along one axis than the other.
 * That asymmetry is what gives Apple's material its characteristic wide, soft
 * bend along the long edges and its tighter, brighter corners.
 *
 * The bevel profile is therefore evaluated on an axis-weighted distance: the
 * normalising factor below makes a horizontal edge bend over a wider span than
 * a vertical one. 1.0 would be perfectly circular (the old behaviour).
 */
M(G_BEVEL_ANISO)  = 0.55;

/* Lighting. The key light sits up and to the left, which is what makes the
 * bevel highlight read as directional rather than as an even outline. */
M(G_LIGHT_X)      = -0.40;
M(G_LIGHT_Y)      = -0.55;
M(G_LIGHT_Z)      =  0.73;

/* Fresnel and specular strength. */
M(G_K_FRESNEL)    = 0.55;
M(G_K_SPECULAR)   = 0.42;
M(G_K_SHININESS)  = 110.0;

/* Internal scattering: 0 gives the crisp, clear-glass look; higher values
 * wash the material out toward its tint. Kept shared so both renderers agree. */
M(G_MILK)         = 0.00;

/* Saturation of the refracted backdrop. Blurring pulls colour toward grey;
 * pushing the chroma back afterwards is what keeps the glass looking wet and
 * coloured rather than misty. 1.0 leaves the backdrop untouched. */
M(G_K_SATURATION) = 1.22;

/* The signature liquid-glass rim: a thin, bright band hugging the inside of
 * the edge, strongest where the surface turns toward the key light. Without
 * it the glass reads as a frosty rectangle instead of a moulded slab. */
M(G_EDGE_LIGHT)   = 0.28;
M(G_EDGE_DARKEN)  = 0.15;   /* thicker edge absorbs more light -> darker rim */
/* ---------------------------------------------------------- the lens ----
 * The magnification model, adapted from OverShifted/LiquidGlass (MIT).
 *
 * Rather than nudging the backdrop by a few pixels at the rim, the glass
 * *magnifies* the surface behind it: the sample point is scaled toward the
 * centre by pow(f(t), power), where t is 0 at the edge and 1 at the middle.
 * That is what makes the edge pull in a wide stretch of the wallpaper and
 * reads as a real thick slab of glass instead of a frosted pane.
 *
 * f(t) = 1 - b * (c*e)^(-d*t - a)
 *   t = 1 -> f ~ 1, no distortion in the middle
 *   t = 0 -> f ~ 0.64, the sample collapses toward the centre (magnification)
 *
 * These are the upstream defaults and they are the look that was asked for.
 */
M(G_LENS_A)      = 0.70;
M(G_LENS_B)      = 2.30;
M(G_LENS_C)      = 5.20;
M(G_LENS_D)      = 6.90;
M(G_LENS_POWER)  = 3.00;
M(G_LENS_NOISE)  = 0.10;   /* dither, stops banding in the refracted gradient */
M(G_LENS_DISP)   = 0.030;   /* per-channel scale spread -> colour fringe    */

/* Minimum opacity of the glass body. This stays high on purpose: glass is
 * see-through because it *transmits* the refracted backdrop, not because it is
 * blended with the unrefracted one. Lowering this would show the sharp
 * backdrop through the surface again and destroy the frost. */
M(G_CLEAR_CENTRE) = 0.92;

/* Surface opacities. */
M(G_A_MENUBAR)    = 0.86;
M(G_A_DOCK)       = 0.88;
M(G_A_WINDOW)     = 0.90;
M(G_A_MENU)       = 0.92;
M(G_A_WIDGET)     = 0.88;

#undef M

#endif
