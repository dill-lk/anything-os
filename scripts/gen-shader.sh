#!/bin/bash
# Generate native/glass_frag_source.h from native/glass.frag.
#
# The GPU path needs the shader as a C string. Keeping the GLSL in its own file
# means it can be edited, syntax-checked and diffed as GLSL; this script is the
# only place that knows how to get it into the binary.
#
# Two substitutions happen here:
#
#   1. The GLSL fragment of native/material.h replaces the @MATERIAL@ marker, so
#      the optical constants are defined once and shared with the CPU renderer.
#      If they were copied by hand into the shader they would drift, and the
#      same UI would look different on machines that take the GPU path.
#   2. The result is turned into a C string literal, one line per string, so
#      compiler diagnostics still point at a recognisable line.
#
# Run standalone:  scripts/gen-shader.sh
# Called by:       scripts/build-native.sh
set -euo pipefail
cd "$(dirname "$0")/.."

SRC=native/glass.frag
MAT=native/material.h
OUT=native/glass_frag_source.h

if [ ! -f "$SRC" ] || [ ! -f "$MAT" ]; then
  echo "gen-shader: missing $SRC or $MAT" >&2
  exit 1
fi

# Extract the lines between "#ifdef MATERIAL_GLSL" and "#else", dropping the
# preprocessor scaffolding. That is the GLSL view of the material.
python3 - "$SRC" "$MAT" "$OUT" <<'PY'
import re, sys

src_path, mat_path, out_path = sys.argv[1:4]

mat = open(mat_path).read()

# material.h is written once and compiled as both C and GLSL. To get the GLSL
# view: keep the GLSL side of the #ifdef, drop the C side, and drop the include
# guard. Everything else - the constants themselves - is plain shared text and
# is valid in both languages.
if '#ifdef MATERIAL_GLSL' not in mat:
    sys.exit("material.h: could not find the MATERIAL_GLSL section")

# Remove the C branch: from #else through the matching #endif.
mat = re.sub(r'#else.*?#endif', '', mat, flags=re.S)
mat = mat.replace('#ifdef MATERIAL_GLSL', '')
# Drop the include guard, which has no meaning in GLSL.
mat = re.sub(r'#ifndef ANYTHING_MATERIAL_H\s*\n', '', mat)
mat = re.sub(r'#define ANYTHING_MATERIAL_H\s*\n', '', mat)

# Keep only the M(...) definitions. The file also carries prose comments about
# the design, and a block comment opening mid-shader would swallow the code
# that follows it. Extracting the definitions is exact and leaves nothing
# language-specific behind.
defs = re.findall(r'^\s*M\((\w+)\)\s*=\s*([-0-9.]+)\s*;', mat, re.M)
if not defs:
    sys.exit("material.h: no M(...) constants found")
glsl = "\n".join("const float %s = %s;" % (n, v) for n, v in defs)
if 'G_K_IOR' not in glsl:
    sys.exit("material.h: the optical constants did not survive extraction")

shader = open(src_path).read()
if '@MATERIAL@' not in shader:
    sys.exit("glass.frag: @MATERIAL@ marker is missing")
shader = shader.replace('@MATERIAL@', glsl)

# Emit a C string. Split on newlines so each source line is its own literal,
# which keeps error line numbers meaningful.
escaped = []
for line in shader.splitlines():
    line = line.replace('\\', '\\\\').replace('"', '\\"')
    escaped.append('"%s\\n"' % line)

body = "\n".join(escaped)
with open(out_path, 'w') as f:
    f.write("/*\n"
            " * Generated from native/glass.frag by scripts/gen-shader.sh.\n"
            " * Do not edit: edit the .frag file and rebuild.\n"
            " *\n"
            " * The material constants below are injected from native/material.h,\n"
            " * so the CPU and GPU renderers cannot disagree about the optics.\n"
            " */\n")
    f.write("#ifndef ANYTHING_GLASS_FRAG_SOURCE_H\n")
    f.write("#define ANYTHING_GLASS_FRAG_SOURCE_H\n\n")
    f.write("static const char *GLASS_FRAG_SOURCE =\n")
    f.write(body)
    f.write(";\n\n#endif\n")

print("gen-shader: wrote %s (%d lines of GLSL)" % (out_path, len(shader.splitlines())))
PY
