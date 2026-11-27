# liquidglass — the glass material library

The Liquid Glass material used by Anything OS, derived from
[OverShifted/LiquidGlass](https://github.com/OverShifted/LiquidGlass)
(MIT, © 2026 Sepehr Kalanaki). The upstream licence and the exact shader this
was ported from are vendored next to this file:

    LICENSE                          upstream MIT licence, unmodified
    upstream-BatchRenderer2D.glsl    the upstream shader, unmodified

## What was taken

The optical model, specifically:

* **Magnification refraction.** The sample point is pulled toward the centre of
  the shape by `pow(f(t), power)`, with
  `f(t) = 1 - b * (c*e)^(-d*t - a)`. This is the effect that makes a flat
  rounded rectangle read as a thick slab of glass instead of a frosted pane,
  because the edge draws in a wide band of whatever is behind it.
* **Per-channel exponent spread.** Applying that magnification with a slightly
  different exponent per channel is the chromatic fringe along the bevel.
* **Noise dither.** A small per-pixel offset, which stops banding in the
  refracted gradient.
* The shape idea (a signed distance field turned into a lens).

## What was deliberately not taken

* **The superellipse distance function.** Upstream uses
  `sdSuperellipse()`. It degenerates at the centre of the shape: the
  normalising gradient goes to zero there, so the returned distance explodes
  (measured: -4,000,000 on an 80x80 square) and it cannot represent a square at
  all when the corner radius is zero. Anything OS uses that field for the bevel
  profile, the smooth-merge threshold *and* antialiasing coverage, so it has to
  be exact everywhere. Both renderers therefore keep the exact Euclidean
  rounded-rectangle SDF.
* **The 32-slot batched renderer, ImGui layer, camera and asset plumbing.**
  Upstream is a demonstration application. Anything OS needs one material
  callable from two renderers, so only the optics were ported.
* **The magenta out-of-bounds colour.** Upstream returns magenta when a lookup
  leaves the texture, which is a useful debug signal in a demo and a visible bug
  in a desktop. Anything OS clamps instead.

## How it is wired in

There is exactly one description of the material, in `../material.h`. It is
compiled twice: as C data for the CPU renderer, and injected into the GLSL for
the GPU renderer by `scripts/gen-shader.sh`. Both evaluate the same expressions
from the same constants — see `../optics.c` and `../glass.frag`.

That split is intentional: a real laptop uses the GPU path, a machine with no
usable driver uses the CPU path, and the desktop must look identical either way.

## Changes from upstream

| Upstream | Anything OS | Why |
| --- | --- | --- |
| superellipse SDF | exact rounded-rect SDF | upstream form degenerates at the centre |
| sampler slot 5 | the dedicated frost texture | no batch renderer here |
| magenta out-of-bounds | clamp to edge | magenta is a debug colour, not a UI colour |
| `u_noise` uniform | `G_LENS_NOISE` in `material.h` | one source of constants for both renderers |
| NDC square space | canvas pixels | the desktop composites in pixel space |
