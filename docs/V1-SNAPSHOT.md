# Anything OS — v1 desktop snapshot

> **Historical.** This describes the first work cycle. v2 supersedes it: the
> material values are now runtime state rather than compile-time constants, the
> installer exists, and the image builds. Kept because it records how the
> material was derived and what was measured at the time.

This is an archive of the **native desktop and Liquid Glass material** as it stood
at the end of the first work cycle.

## What this snapshot is

A working, testable desktop environment that runs as a normal X11 program today:

```bash
./scripts/build-native.sh
./build/native/anything-desktop
```

It is a single binary that is both the shell and the window manager. It owns the
root window, paints the wallpaper, menubar, dock and windows, and handles all
input. It is a real program, not a mock-up: every visual claim below was checked
by rendering a frame and reading the pixels back.

## What is proven to work

| Claim | How it was checked |
| --- | --- |
| CPU optics engine is correct | `./scripts/test-optics.sh` — 19 checks, all passing |
| GPU shader compiles and links | `./scripts/check-shader.sh` — all 16 uniforms present |
| GPU output matches CPU output | Rendered both backends from the same frame and compared pixel by pixel |
| GPU output is deterministic | Two GPU renders of the same frame differ by a mean of 0.003 per channel |
| Shapes render correctly on both paths | Window silhouette mapped by pixel scan; confirmed rectangular, not a pill |

The two renderers share **one** description of the material, in `native/material.h`,
which is compiled twice: as C data for the CPU path, and injected into the GLSL for
the GPU path by `scripts/gen-shader.sh`. They cannot silently drift apart.

## What is NOT done

Be clear about this, because it is the reason this snapshot exists:

- **There is no bootable ISO from this code.** `scripts/build-iso.sh` exists and
  has been iterated on, but the image has not been built and booted end to end
  from this snapshot. Do not claim it boots.
- **No Windows, Android or macOS application execution.** Those remain research
  items. The Mach-O parser in the Rust tree is real; nothing executes Darwin
  binaries.
- **The target hardware is a real laptop, but only verified on llvmpipe.** The GPU
  path was developed and measured against Mesa's software rasteriser in a
  virtual machine. It has not been run on real Intel/AMD/NVIDIA hardware.

## The Liquid Glass material

The optics are adapted from [OverShifted/LiquidGlass](https://github.com/OverShifted/LiquidGlass)
(MIT, © 2026 Sepehr Kalanaki). The upstream licence and the original shader are
vendored unmodified in `native/liquidglass/`.

Taken from upstream: magnification refraction, per-channel chromatic spread,
noise dither.

Deliberately **not** taken: the upstream superellipse distance function, which
degenerates at the centre of a shape (the normalising gradient vanishes and the
distance explodes) and cannot represent a square at all. Both renderers keep an
exact Euclidean rounded-rectangle field. `native/liquidglass/README.md` records
the measurements behind that decision.

Shapes are authored per surface in `native/shapes.c`, not generated from a single
"rectangle with radius 12" rule. The menubar is square-ended and full-bleed, the
dock is a capsule, the menu fuses a notch into its top edge, windows merge a
title slab into the body, and each app has its own interior geometry.

## Two GPU bugs worth knowing about

Both were found by comparing a rendered frame against a known-good CPU render,
and both are the kind that survive casual testing:

1. **The corner radius was read from the wrong slot.** The shader treated the
   fourth component of the shape vector as the radius, but the uploader put the
   *height* there. Every GPU surface therefore got a radius of half its height,
   and every window drew as an ellipse. A single-shape surface like the menubar
   happened to hide it.
2. **Multi-shape groups had no geometry.** The uploader used a call that writes
   only element zero of a uniform array, so loops over shapes kept overwriting
   the first one and left the rest zeroed. Any fused surface — every window body,
   the Files sidebar — rendered as nothing.

If you continue this work, keep the pixel-comparison check. Both bugs were
invisible in a casual screenshot and obvious in a diff.

## Base system recommendation

This snapshot is Debian-based, and the ISO work uses `debootstrap`. The
suggestion on the table is to move to Arch Linux with `archiso` instead, because
rolling Mesa/Vulkan is genuinely better for a GPU-heavy shell.

That is a sound instinct, and it is also a bigger change than it looks, so read
`docs/ARCH-DECISION.md` before committing to it. The short version: Arch improves
the *packaging and driver freshness* problem. It does not build the desktop, and
it does not boot anything on its own. The glass renderer in this archive is the
part that took the time, and it is portable.

## Layout

```
native/          the desktop: shell, window manager, apps, renderers
  material.h     the one description of the glass, shared by both paths
  optics.c       CPU reference renderer
  glass.frag     GPU shader
  shapes.c       authored glass geometry per surface
  liquidglass/   vendored upstream shader and licence
iso/             boot configuration, session scripts, Xorg configs
scripts/         build, test, record, and ISO tooling
tests/           optics behavioural tests
artifacts/glass/ rendered evidence: GPU, CPU, and close-ups
```
