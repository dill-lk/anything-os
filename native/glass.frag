/*
 * Anything OS - Liquid Glass fragment shader.
 *
 * The GPU path of the material. It runs the same optical model as
 * native/optics.c, but per pixel on the graphics processor, so a real laptop
 * costs nothing extra for the effect instead of spending a full CPU core on it.
 *
 * The shape maths is the same in both places on purpose: a signed distance
 * field per element, merged with a polynomial smooth minimum, turned into a
 * curved 2.5D lens normal, then Snell-refracted with per-channel indices for
 * dispersion, plus Fresnel, a directional specular bevel, and Beer-Lambert
 * absorption.
 *
 * Inputs:
 *   uBackdrop  the frosted backdrop, already blurred (see gl_glass.c)
 *   uScreen    viewport size in pixels, for the refraction lookup
 *   uXform     maps gl_FragCoord to the canvas coordinate space
 *   uOptics    per-surface numbers
 *
 * Uniform block layout must match GlassUniforms in gl_glass.h exactly.
 */
#version 330 core

#define MAX_LENSES 8

/* The shared material description. The build script pastes material.h here
 * with MATERIAL_GLSL defined, so these constants cannot drift from the C copy. */
@MATERIAL@

in vec2 vPass;

out vec4 outColour;

uniform sampler2D uBackdrop;
uniform vec2  uScreen;
uniform vec2  uGroupCentre;

/* One vec4 per lens: (x, y, w, h). The corner radius travels in its own
 * array rather than in a fifth slot, because a vec4 has no fifth slot and
 * silently reading .w as the radius turned every surface into a pill - the
 * radius became the height. */
uniform vec4  uLens[MAX_LENSES];
uniform float uLensR[MAX_LENSES];
uniform int   uLensCount;
uniform float uSmoothK;

uniform float uBevel;
uniform float uDepth;
uniform float uFresnel;
uniform float uSpecular;
uniform float uShininess;
uniform float uAlpha;
uniform float uTintAlpha;
uniform vec3  uTint;
uniform float uAbsorb;

/* Live material parameters. These used to be compile-time constants; they are
 * uniforms now so the Settings app can change the look without a rebuild.
 * Same names and order as GlassParams in glassparams.h. */
uniform float uLensPower;
uniform float uLensA;
uniform float uLensB;
uniform float uLensC;
uniform float uLensD;
uniform float uNoise;
uniform float uGlowWeight;
uniform float uGlowBias;
uniform float uGlowEdge0;
uniform float uGlowEdge1;

/* Vibrancy and body shading. Same names and order as GlassParams in
 * glassparams.h, so the slider-to-uniform mapping stays mechanical. */
uniform float uVibrancy;
uniform float uContrast;
uniform float uInnerShadow;
uniform float uBevelAniso;

/* Signed distance to a rounded rectangle; negative inside.
 *
 * The exact Euclidean form, identical to glass_sd_rect() in optic. A
 * superellipse was tried for softer corners, but it degenerates at the centre
 * (the normalising gradient vanishes and the distance explodes) and cannot
 * represent a square at all. This field drives the bevel, the merge threshold
 * and the antialiasing coverage, so it has to be exact everywhere.
 */
float sdRoundRect(vec2 p, vec4 r, float radius) {
    vec2 hs = r.zw * 0.5;
    radius = min(radius, min(hs.x, hs.y));
    vec2 q = abs(p - (r.xy + hs)) - (hs - radius);
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - radius;
}

/* Polynomial smooth minimum: below k the fields blend, so nearby elements
 * merge into one continuous body of liquid rather than touching awkwardly. */
float smin(float a, float b, float k) {
    if (k <= 0.0) return min(a, b);
    float h = clamp(0.5 + 0.5 * (b - a) / k, 0.0, 1.0);
    return mix(b, a, h) - k * h * (1.0 - h);
}

float sdGroup(vec2 p) {
    float d = 1e9;
    for (int i = 0; i < MAX_LENSES; i++) {
        if (i >= uLensCount) break;
        d = smin(d, sdRoundRect(p, uLens[i], uLensR[i]), uSmoothK);
    }
    return d;
}

void main() {
    /* gl_FragCoord has its origin bottom-left; the canvas is top-left. */
    vec2 p = vec2(gl_FragCoord.x, uScreen.y - gl_FragCoord.y);

    float d = sdGroup(p);

    /* 1px antialiasing ramp across the boundary. */
    float cov = clamp(0.5 - d, 0.0, 1.0);
    if (cov <= 0.0) discard;

    /* Gradient of the merged field: the outward 2D direction at this pixel. */
    float e = 1.0;
    float gx = sdGroup(p + vec2(e, 0.0)) - sdGroup(p - vec2(e, 0.0));
    float gy = sdGroup(p + vec2(0.0, e)) - sdGroup(p - vec2(0.0, e));
    vec2 grad = vec2(gx, gy);
    float gl = length(grad);
    grad = gl > 1e-6 ? grad / gl : vec2(0.0);

    /* Bevel profile: flat in the middle, tipping to vertical at the rim. The
     * quarter-circle is what gives the surface a real dome rather than a
     * bevel that looks like a painted outline. */
    float edgeT = clamp(1.0 + d / uBevel, 0.0, 1.0);
    float angle = edgeT * 1.5707963267948966;
    vec3 N = normalize(vec3(grad * sin(angle), cos(angle)));

    /* Anisotropic rim. A polished edge is ground on a wheel, so the long
     * edges bend over a wider span than the corners. The outward gradient
     * already points along the dominant axis, so weighting the tilt by that
     * component gives long edges a wide soft bend and keeps the corners
     * tighter. uBevelAniso = 1.0 leaves the bevel circular. */
    {
        float along = max(abs(grad.x), abs(grad.y));
        float w = 1.0 - uBevelAniso * (1.0 - along);
        N = normalize(vec3(grad * (sin(angle) * w), cos(angle)));
    }

    /* ---------------------------------------------------- magnification --
     * The sample point is pulled toward the group's centre by a factor that
     * depends only on how far into the slab this pixel is. At the very edge
     * the factor is small, so the glass pulls in a wide band of wallpaper;
     * at the middle it is exactly 1, so the centre is undistorted.
     *
     * This is the effect that makes a flat rectangle read as a thick lens,
     * and it is adapted from OverShifted/LiquidGlass (MIT).
     */
    /* `dist` follows the upstream convention: 0 at the edge, 1 deep inside,
     * measured as a normalised distance into the body. It must reach 1 well
     * inside the shape, because f(1) ~ 1 is what removes distortion in the
     * middle - if dist only ever reached a fraction of the way in, the whole
     * surface would stay magnified and the glass would look like a smear
     * instead of a lens with a clear centre. uDepth is the inset at which the
     * glass becomes optically flat, scaled per surface. */
    float dist  = clamp(-d / max(uDepth, 1.0), 0.0, 1.0);
    float lensF = 1.0 - uLensB * pow(uLensC * 2.718281828, -uLensD * dist - uLensA);
    vec2  local = p - uGroupCentre;
    vec2  uv    = p / uScreen;
    vec2  step  = vec2(1.0) / uScreen;

    /* A separate exponent per channel is the chromatic aberration: the glass
     * magnifies red and blue by slightly different amounts, which is what
     * produces the prism fringe along the edge. */
    float fr = pow(max(lensF, 0.0), uLensPower * (1.0 + G_LENS_DISP));
    float fg = pow(max(lensF, 0.0), uLensPower);
    float fb = pow(max(lensF, 0.0), uLensPower * (1.0 - G_LENS_DISP));

    vec2 pR = uGroupCentre + local * fr;
    vec2 pG = uGroupCentre + local * fg;
    vec2 pB = uGroupCentre + local * fb;

    float r = texture(uBackdrop, pR / uScreen).r;
    float g = texture(uBackdrop, pG / uScreen).g;
    float b = texture(uBackdrop, pB / uScreen).b;
    vec3 col = vec3(r, g, b);

    /* Upstream dithers the refraction result. A magnification maps many
     * screen pixels onto few texture samples, so without this the gradient
     * shows visible banding rings. */
    float dith = fract(sin(dot(gl_FragCoord.xy, vec2(12.9898, 78.233))) * 43758.5453) - 0.5;
    col += dith * uNoise;

    /* Saturation. Blurring pulls the backdrop toward grey; pushing chroma
     * back is what keeps the glass looking wet and coloured, not misty. */
    float lum = dot(col, vec3(0.2126, 0.7152, 0.0722));
    col = max(mix(vec3(lum), col, G_K_SATURATION), vec3(0.0));

    /* Vibrancy. A system surface lifts the wallpaper behind it so text stays
     * readable over any backdrop, fading to nothing at the rim so the bevel
     * stays governed by refraction. Contrast is applied first, around
     * mid-grey, so a bright wallpaper cannot clip to white under the lift. */
    col = 0.5 + (col - 0.5) * uContrast;
    {
        float inside = smoothstep(0.0, 1.0, 1.0 - edgeT);
        float lift = uVibrancy * inside;
        col = col + (1.0 - col) * lift * 0.85;
    }

    /* Beer-Lambert absorption: colour by path length through the glass. */
    float path = 1.0 / max(N.z, 0.14);
    vec3 absorb = exp(-uAbsorb * (1.0 - uTint) * path * 0.12);
    col *= absorb;

    /* The material's own hue, then internal scattering on top of it. */
    col = mix(col, uTint, uTintAlpha * 0.5);
    col = mix(col, uTint, G_MILK);

    /* The signature rim: a bright band hugging the inside of the edge, strong
     * on the side that faces the key light and dimmer opposite it, plus a
     * slight darkening there so the slab reads as solid glass rather than as
     * a painted outline. */
    vec2 lightDir = normalize(vec2(G_LIGHT_X, G_LIGHT_Y));
    float facing = clamp(dot(grad, lightDir) * 0.5 + 0.5, 0.0, 1.0);
    float band = pow(edgeT, 3.0);
    col += band * G_EDGE_LIGHT * (0.30 + 0.70 * facing);
    col *= 1.0 - pow(edgeT, 2.0) * G_EDGE_DARKEN * (1.0 - facing);

    /* Glow: bloom hugging the rim. edgeT is 0 at the boundary and 1 where the
     * bevel ends, so the window is defined on that coordinate. When edge0 is
     * above edge1 the builtin smoothstep is undefined, so the reversed range
     * is handled explicitly - the sliders allow either order. */
    {
        float x = edgeT + uGlowBias;
        float den = uGlowEdge1 - uGlowEdge0;
        float g = abs(den) < 1e-6
                ? (x < uGlowEdge0 ? 0.0 : 1.0)
                : clamp((x - uGlowEdge0) / den, 0.0, 1.0);
        g = g * g * (3.0 - 2.0 * g);
        float amt = g * uGlowWeight * 0.35;
        col += amt * vec3(0.92, 0.96, 1.00);
    }

    /* Inner shadow: the slab's own thickness. Light is absorbed before it
     * reaches the far inner face of the bevel, so the edge away from the key
     * light carries a dark hairline. Confined to the bevel, so the flat
     * centre is untouched. */
    {
        float facing2 = clamp(dot(grad, lightDir) * 0.5 + 0.5, 0.0, 1.0);
        float shade = edgeT * edgeT * uInnerShadow * (1.0 - facing2);
        col *= 1.0 - shade;
    }

    /* Fresnel: grazing angles reflect more, as on real glass. */
    float f = pow(1.0 - clamp(N.z, 0.0, 1.0), 4.0) * uFresnel;
    col += f * vec3(0.86, 0.91, 1.00);

    /* Specular highlight along the bevel from the key light. */
    vec3 L = normalize(vec3(G_LIGHT_X, G_LIGHT_Y, G_LIGHT_Z));
    vec3 V = vec3(0.0, 0.0, 1.0);
    vec3 H = normalize(L + V);
    float ndh = max(dot(N, H), 0.0);
    col += pow(ndh, uShininess) * uSpecular * edgeT;

    /* Opacity: the middle of a glass slab is see-through, the rim is not. */
    float bodyAlpha = mix(G_CLEAR_CENTRE, 1.0, edgeT);
    outColour = vec4(col, cov * uAlpha * bodyAlpha);
}
