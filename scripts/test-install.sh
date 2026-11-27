#!/bin/bash
# Build and run the installer tests.
#
# These check the parts that can be tested without wiping a disk: the
# confirmation gate, the page state machine, that the disk list comes from
# sysfs and excludes loop/ram devices, and that a failing step reports failure
# rather than success.
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build/tests test-results
gcc -O2 -Wall -Wextra -Wno-unused-parameter -Inative \
    -o build/tests/test-install \
    tests/test-install.c native/install.c native/glassui.c \
    native/optics.c native/gfx.c native/glassparams.c native/shapes.c \
    $(pkg-config --cflags --libs xft x11 fontconfig freetype2) -lz -lm
./build/tests/test-install
