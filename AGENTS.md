# Project notes

freecode reads this file before every change. Add anything it should always remember about this project.

## What this project is

"Anything OS": a Linux-based desktop whose native shell renders a Liquid Glass
material inspired by macOS 26. The glass is real optics, not a painted gradient.

## Hard constraints (do not violate)

- **No fake implementations.** No hardcoded success, no simulated execution, no
  "works" claim without a runnable check. If it was not verified, say so.
- **The shell must composite its own framebuffer.** A Wayland client cannot
  sample the pixels behind it, so a `wlr-layer-shell` surface cannot refract the
  desktop. See `docs/ARCH-DECISION.md`. This is why the desktop owns the root
  window and draws every layer in order.
- **One material description, two renderers.** `native/material.h` is compiled
  twice: as C data and as GLSL injected by `scripts/gen-shader.sh`. Never let the
  CPU and GPU paths carry separate constants.
- No proprietary Apple frameworks redistributed. No DRM or signing bypass.
- macOS scope is desktop apps only; Darwin execution is out of scope for now.

## Shape work

Glass *properties* live in `material.h` and should not be casually retuned.
Glass *geometry* is authored per surface in `native/shapes.c`: the menubar is
square-ended, the dock is a capsule, the menu fuses a notch, windows merge a
title slab into the body, and each app has its own interior shape. Extend that
file rather than putting radius numbers at call sites.

## Verification habit

Two GPU bugs in this project were invisible in screenshots and obvious in a pixel
diff:

1. The shader read the corner radius from the slot holding the *height*, so
   every window drew as an ellipse.
2. The uniform uploader wrote only element zero of an array, so any surface made
   of more than one shape had no geometry and drew nothing.

`glUniform4f` on an array location only writes element 0 — use `glUniform4fv`.
Keep comparing a rendered frame against the CPU reference.

## Commands

```bash
./scripts/build-native.sh     # build the desktop binary
./scripts/test-optics.sh      # 19 optics checks
./scripts/check-shader.sh     # compile/link the GLSL offscreen
```

Test the GL path headlessly with
`Xvfb :99 -screen 0 1600x1000x24 +extension GLX`.

## Environment warnings

- The workspace resets and wipes `build/` and the dev headers. Reinstall with:
  `pkg-config libx11-dev libxft-dev libfontconfig1-dev libfreetype-dev
  fonts-dejavu-core xvfb x11-utils libgl1-mesa-dev libglx-dev libegl1-mesa-dev
  mesa-utils`.
- `pkill -f <name>` matches the calling shell and kills it; use `pkill -x`.
- Long renders must be backgrounded; three sequential 40 s renders exceed the
  90 s shell cap.
- Read long logs with `head`/`grep`, not `cat` — the wrapper mangles long output.

## State

See `docs/V1-SNAPSHOT.md` for exactly what is and is not proven. As of v1:
the desktop and both renderers work and are tested; **there is no bootable ISO
from this tree**, and no Windows/Android/macOS app execution.
