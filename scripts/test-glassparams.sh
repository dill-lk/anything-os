#!/bin/bash
# Build and run the live glass-parameter tests.
#
# These assert that the material is genuinely tunable: that the defaults match
# the shipped look, that a value moved outside a safe range is clamped rather
# than producing NaN, that the refraction curve stays positive across the whole
# slider travel, and - most importantly - that moving a slider actually changes
# the rendered pixels. A decorative slider fails here.
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build/tests test-results
gcc -O2 -Wall -Wextra -Wno-unused-parameter -Inative \
    -o build/tests/test-glassparams \
    tests/test-glassparams.c native/optics.c native/gfx.c native/glassparams.c \
    native/shapes.c native/glassui.c \
    $(pkg-config --cflags --libs xft x11 fontconfig freetype2) -lz -lm
./build/tests/test-glassparams
