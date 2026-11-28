#!/bin/bash
# Build and run the Liquid Glass optics tests.
#
# These are behavioural tests of the optical model in native/optics.c: SDF
# geometry, smin merging, refraction, chromatic dispersion, Fresnel rim
# brightening, frosting and transparency. They fail loudly if the material
# stops behaving like glass.
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build/tests test-results
gcc -O2 -Wall -Wextra -Wno-unused-parameter \
    -o build/tests/test-optics \
    tests/test-optics.c native/optics.c native/gfx.c native/glassparams.c \
    $(pkg-config --cflags --libs xft x11 fontconfig freetype2) -lz -lm
./build/tests/test-optics
