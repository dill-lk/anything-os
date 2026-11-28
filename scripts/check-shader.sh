#!/bin/bash
# Compile the glass shader as GLSL, offscreen, and report whether it is valid.
#
# This is the equivalent of a type check for the GPU path. It needs a GL 3.3
# driver, but no window and no display: a pbuffer context is enough, and Mesa's
# llvmpipe provides one even on a headless machine. So a broken shader - the
# kind of mistake that otherwise shows up as a black rectangle on someone's
# laptop - is caught by CI and by this script.
#
#   scripts/check-shader.sh
#
# Exit status is the number of failures: 0 means the shader compiled and linked.
set -uo pipefail
cd "$(dirname "$0")/.."

mkdir -p build/tests

# Always regenerate so the check tests the current .frag, not a stale copy.
./scripts/gen-shader.sh >/dev/null || { echo "shader generation failed" >&2; exit 1; }

cat > build/tests/check_shader.c <<'EOF'
/* Offscreen GLSL compile+link check for native/glass.frag. */
#include <stdio.h>
#include <string.h>
#include <X11/Xlib.h>
/* GL_GLEXT_PROTOTYPES exposes the modern GL entry points (shaders, FBOs) as
 * direct functions instead of requiring a loader for each one. */
#ifndef GL_GLEXT_PROTOTYPES
#define GL_GLEXT_PROTOTYPES 1
#endif
#include <GL/gl.h>
#include <GL/glext.h>
/* GL 1.1 declarations come from <GL/gl.h>; everything newer (shaders, FBOs)
 * lives in the extension header. Without this the modern entry points are
 * implicitly declared and the calls are silently wrong at runtime. */
#include <GL/glext.h>
#include <GL/glx.h>

#include "../../native/glass_frag_source.h"

static const char *VS =
    "#version 330 core\n"
    "layout (location = 0) in vec2 aPos;\n"
    "void main() { gl_Position = vec4(aPos, 0.0, 1.0); }\n";

int main(void) {
    Display *dpy = XOpenDisplay(NULL);
    if (!dpy) { printf("FAIL cannot open display\n"); return 1; }

    int n = 0;
    int attribs[] = {
        GLX_DRAWABLE_TYPE, GLX_PBUFFER_BIT,
        GLX_RENDER_TYPE,   GLX_RGBA_BIT,
        GLX_RED_SIZE, 8, GLX_GREEN_SIZE, 8, GLX_BLUE_SIZE, 8, GLX_ALPHA_SIZE, 8,
        None
    };
    GLXFBConfig *cfg = glXChooseFBConfig(dpy, DefaultScreen(dpy), attribs, &n);
    if (!cfg || n < 1) { printf("FAIL no pbuffer config\n"); return 1; }

    int ctx_attribs[] = {
        GLX_CONTEXT_MAJOR_VERSION_ARB, 3,
        GLX_CONTEXT_MINOR_VERSION_ARB, 3,
        GLX_CONTEXT_PROFILE_MASK_ARB, GLX_CONTEXT_CORE_PROFILE_BIT_ARB,
        None
    };
    PFNGLXCREATECONTEXTATTRIBSARBPROC mk =
        (PFNGLXCREATECONTEXTATTRIBSARBPROC)glXGetProcAddress(
            (const GLubyte *)"glXCreateContextAttribsARB");
    GLXContext ctx = mk ? mk(dpy, cfg[0], NULL, True, ctx_attribs) : NULL;
    if (!ctx) { printf("FAIL no GL 3.3 context\n"); return 1; }

    int pb[] = { GLX_PBUFFER_WIDTH, 16, GLX_PBUFFER_HEIGHT, 16, None };
    GLXPbuffer buf = glXCreatePbuffer(dpy, cfg[0], pb);
    if (!buf || !glXMakeContextCurrent(dpy, buf, buf, ctx)) {
        printf("FAIL cannot make context current\n"); return 1;
    }

    printf("renderer: %s\n", glGetString(GL_RENDERER));
    printf("version:  %s\n", glGetString(GL_VERSION));

    int failures = 0;

    GLuint v = glCreateShader(GL_VERTEX_SHADER);
    glShaderSource(v, 1, &VS, NULL);
    glCompileShader(v);
    GLint ok = 0;
    glGetShaderiv(v, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[4096]; GLsizei len = 0;
        glGetShaderInfoLog(v, sizeof log, &len, log);
        printf("FAIL vertex shader\n%s\n", log);
        return 1;
    }

    GLuint f = glCreateShader(GL_FRAGMENT_SHADER);
    glShaderSource(f, 1, &GLASS_FRAG_SOURCE, NULL);
    glCompileShader(f);
    glGetShaderiv(f, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[8192]; GLsizei len = 0;
        glGetShaderInfoLog(f, sizeof log, &len, log);
        printf("FAIL glass.frag did not compile\n%s\n", log);
        failures++;
    } else {
        printf("ok   glass.frag compiled\n");
        GLuint p = glCreateProgram();
        glAttachShader(p, v);
        glAttachShader(p, f);
        glLinkProgram(p);
        glGetProgramiv(p, GL_LINK_STATUS, &ok);
        if (!ok) {
            char log[8192]; GLsizei len = 0;
            glGetProgramInfoLog(p, sizeof log, &len, log);
            printf("FAIL glass program did not link\n%s\n", log);
            failures++;
        } else {
            printf("ok   glass program linked\n");
            /* Verify the uniforms the C side drives actually exist. A typo in
             * a uniform name fails silently at runtime (location -1) and the
             * surface renders with defaults, which is very hard to notice. */
            const char *names[] = {
                "uBackdrop", "uScreen", "uGroupCentre", "uLens", "uLensR", "uLensCount",
                "uSmoothK", "uBevel", "uDepth", "uFresnel",
                "uSpecular", "uShininess", "uAlpha", "uTintAlpha", "uTint",
                "uAbsorb",
                /* Live material parameters. These are the Settings sliders:
                 * if one is missing here a slider silently does nothing on
                 * the GPU path, which looks like a UI bug and is not. */
                "uLensPower", "uLensA", "uLensB", "uLensC", "uLensD",
                "uNoise", "uGlowWeight", "uGlowBias", "uGlowEdge0", "uGlowEdge1",
                /* Vibrancy and body shading: the sliders that make the
                 * material read as a lit system surface rather than as a
                 * clear lens. Missing any of these means the GPU path would
                 * ignore the setting while the CPU path obeyed it, so the two
                 * backends would disagree - the bug this whole file exists to
                 * prevent. */
                "uVibrancy", "uContrast", "uInnerShadow", "uBevelAniso"
            };
            for (unsigned i = 0; i < sizeof names / sizeof names[0]; i++) {
                if (glGetUniformLocation(p, names[i]) < 0) {
                    printf("FAIL uniform %s not found (typo?)\n", names[i]);
                    failures++;
                }
            }
            if (!failures) printf("ok   all %zu uniforms present\n",
                                  sizeof names / sizeof names[0]);
        }
    }
    return failures;
}
EOF

BIN=build/tests/check_shader
if ! gcc -O1 -Wall -o "$BIN" build/tests/check_shader.c \
     $(pkg-config --cflags --libs x11 gl) -lm 2>&1 | head -20; then
  echo "compiling the checker failed" >&2
  exit 1
fi

# A real GLX server is needed even though nothing is displayed. Xvfb with the
# GLX extension is the smallest way to get one.
DISPLAY_NUM=:97
started=0
if ! DISPLAY=$DISPLAY_NUM xdpyinfo >/dev/null 2>&1; then
  Xvfb $DISPLAY_NUM -screen 0 640x480x24 +extension GLX >/tmp/xvfb-shader.log 2>&1 &
  XVFB_PID=$!
  started=1
  for _ in $(seq 1 50); do
    DISPLAY=$DISPLAY_NUM xdpyinfo >/dev/null 2>&1 && break
    sleep 0.2
  done
fi

DISPLAY=$DISPLAY_NUM "$BIN"
RC=$?

if [ "$started" -eq 1 ]; then
  kill "$XVFB_PID" 2>/dev/null
  wait "$XVFB_PID" 2>/dev/null
fi

exit $RC
