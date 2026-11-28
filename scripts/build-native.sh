#!/bin/bash
# Build the native desktop binary used inside the image.
#
# The desktop links only against Xlib, Xft/fontconfig/freetype and zlib. All of
# those ship in the image, so the binary needs no compiler or toolchain there.
set -euo pipefail
cd "$(dirname "$0")/.."

mkdir -p build/native

# The GPU path needs the shader as a C string. It is generated from the real
# GLSL file so the shader stays editable as GLSL.
"$PWD/scripts/gen-shader.sh"

CFLAGS="-O2 -Wall -Wextra -Wno-unused-parameter"
# pkg-config gives the correct include paths for freetype2, which Xft.h needs.
# gl/glx are optional at runtime: the desktop probes them and falls back to the
# CPU renderer, but both backends are always compiled in so one binary works on
# a laptop with a driver and on a machine without one.
gcc $CFLAGS -o build/native/anything-desktop \
    native/desktop.c native/gfx.c native/text.c native/glass.c native/optics.c \
    native/shapes.c native/shell.c native/glassparams.c native/glassui.c native/install.c native/installui.c native/gl_glass.c native/sysinfo.c \
    native/calc.c native/calcui.c native/appui.c \
    $(pkg-config --cflags --libs xft x11 fontconfig freetype2) \
    $(pkg-config --cflags --libs gl x11 2>/dev/null || echo "-lGL -lX11") \
    -lz -lm
echo "built build/native/anything-desktop ($(stat -c %s build/native/anything-desktop) bytes)"
