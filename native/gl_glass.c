/*
 * Anything OS - GPU Liquid Glass backend. See gl_glass.h for why this exists.
 *
 * Renders glass with an OpenGL 3.3 core context:
 *
 *   1. upload the CPU canvas as the backdrop texture (once per frame)
 *   2. downsample to quarter resolution with a 4x4 box average
 *   3. run three separable box passes, matching the CPU frost exactly
 *   4. draw the lens group at FULL resolution with native/glass.frag
 *   5. read back only the group's bounding box into the canvas
 *
 * Every step is checked. If anything fails - no GLX, no pbuffer config, no GLSL
 * 3.3, a shader that will not compile - gl_glass_available() stays 0 and
 * gl_glass_status() explains why. The caller then uses the CPU renderer, so a
 * driver problem becomes a slower desktop instead of a black window.
 *
 * The arithmetic here deliberately mirrors native/optics.c step for step. Two
 * things are easy to get wrong and both produce a plausible-looking but wrong
 * image, so they are called out:
 *
 *   * resolution. The frost map is quarter resolution, but the lens itself must
 *     be shaded per screen pixel. Rendering the lens into the quarter-sized
 *     target gives a 4x4 blocky, oversaturated surface.
 *   * blending. The glass is written to a cleared buffer and composited into
 *     the canvas in C. Blending it inside GL as well would multiply its alpha
 *     twice and darken the rim, which is why GL_BLEND is off for that pass.
 */
#include "gl_glass.h"
#include "glassparams.h"
#include "material.h"

#include <X11/Xlib.h>
/* GL_GLEXT_PROTOTYPES exposes the modern GL entry points (shaders, FBOs) as
 * direct functions instead of requiring a loader for each one. */
#ifndef GL_GLEXT_PROTOTYPES
#define GL_GLEXT_PROTOTYPES 1
#endif
#include <GL/gl.h>
#include <GL/glext.h>
#include <GL/glx.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <math.h>

/* The shader source is generated from native/glass.frag at build time, so it
 * can be edited as real GLSL rather than as a C string literal. */
#include "glass_frag_source.h"

/* The frost chain runs at this fraction of the screen, in each axis. Must match
 * FROST_SCALE in optics.c or the two backends will blur by different amounts. */
#define FROST_SCALE 4

/* Box-blur taps per pass. The CPU uses radius = round(frost / FROST_SCALE),
 * which is 6 for the shipped 22px frost. Round up to leave headroom. */
#define BOX_MAX 10

static struct {
    int  available;
    char status[512];

    Display    *dpy;
    int         screen;

    GLXContext  ctx;
    GLXFBConfig config;
    Colormap    cmap;
    GLXPbuffer  pbuf;

    int w, h;              /* full-resolution target size      */
    int iw, ih;            /* reduced-resolution frost size   */
    int frost_scale;       /* downscale baked into the targets */

    GLuint prog;           /* glass shader program             */
    GLuint blur_prog;      /* box blur                         */
    GLuint down_prog;      /* 4x4 downsample                   */

    GLuint backdrop_tex;   /* full-res canvas upload           */
    GLuint frost_tex[2];   /* quarter-res ping-pong            */
    GLuint frost_fbo[2];
    GLuint glass_tex;      /* full-res glass render target     */
    GLuint glass_fbo;
    int    frost_index;    /* which frost_tex holds the result */

    int    frame_ready;    /* frost built for the current frame */

    GLuint quad_vao, quad_vbo;

    GLint uBackdrop, uScreen, uGroupCentre, uLens, uLensR, uLensCount, uSmoothK;
    GLint uBevel, uDepth, uFresnel, uSpecular, uShiny;
    GLint uAlpha, uTintAlpha, uTint, uAbsorb;
    GLint uLensPower, uLensA, uLensB, uLensC, uLensD, uNoise;
    GLint uGlowWeight, uGlowBias, uGlowEdge0, uGlowEdge1;
    GLint uVibrancy, uContrast, uInnerShadow, uBevelAniso;

    GlStats stats;
} gl;

/* --------------------------------------------------------------- helpers */

static void fail(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(gl.status, sizeof gl.status, fmt, ap);
    va_end(ap);
    gl.available = 0;
}

static GLuint compile_shader(GLenum type, const char *src, const char *label) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);

    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[2048];
        GLsizei n = 0;
        log[0] = 0;
        glGetShaderInfoLog(s, sizeof log, &n, log);
        fail("%s shader failed to compile: %.420s", label, log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

static GLuint link_program(GLuint vs, GLuint fs, const char *label) {
    GLuint p = glCreateProgram();
    glAttachShader(p, vs);
    glAttachShader(p, fs);
    glBindAttribLocation(p, 0, "aPos");
    glLinkProgram(p);

    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[2048];
        GLsizei n = 0;
        log[0] = 0;
        glGetProgramInfoLog(p, sizeof log, &n, log);
        fail("%s failed to link: %.420s", label, log);
        glDeleteProgram(p);
        return 0;
    }
    return p;
}

/* --------------------------------------------------------------- context */

static int create_context(void) {
    int ncfg = 0;
    int attribs[] = {
        GLX_DRAWABLE_TYPE, GLX_PBUFFER_BIT,
        GLX_RENDER_TYPE,   GLX_RGBA_BIT,
        GLX_RED_SIZE,      8,
        GLX_GREEN_SIZE,    8,
        GLX_BLUE_SIZE,     8,
        GLX_ALPHA_SIZE,    8,
        GLX_DOUBLEBUFFER,  False,
        None
    };
    GLXFBConfig *cfgs = glXChooseFBConfig(gl.dpy, gl.screen, attribs, &ncfg);
    if (!cfgs || ncfg < 1) {
        fail("X server offers no pbuffer-capable framebuffer config");
        if (cfgs) XFree(cfgs);
        return 0;
    }
    gl.config = cfgs[0];
    XVisualInfo *vi = glXGetVisualFromFBConfig(gl.dpy, gl.config);
    if (!vi) {
        fail("no X visual for the chosen GLX config");
        XFree(cfgs);
        return 0;
    }
    gl.cmap = XCreateColormap(gl.dpy, RootWindow(gl.dpy, gl.screen),
                              vi->visual, AllocNone);
    XFree(vi);
    XFree(cfgs);

    /* Ask for a 3.3 core context: that is the version the shader targets. */
    int ctx_attribs[] = {
        GLX_CONTEXT_MAJOR_VERSION_ARB, 3,
        GLX_CONTEXT_MINOR_VERSION_ARB, 3,
        GLX_CONTEXT_PROFILE_MASK_ARB,  GLX_CONTEXT_CORE_PROFILE_BIT_ARB,
        None
    };
    PFNGLXCREATECONTEXTATTRIBSARBPROC create_attribs =
        (PFNGLXCREATECONTEXTATTRIBSARBPROC)glXGetProcAddress(
            (const GLubyte *)"glXCreateContextAttribsARB");
    if (create_attribs) {
        gl.ctx = create_attribs(gl.dpy, gl.config, NULL, True, ctx_attribs);
    }
    if (!gl.ctx) {
        /* Older GLX: try a legacy context and check the version afterwards. */
        gl.ctx = glXCreateNewContext(gl.dpy, gl.config, GLX_RGBA_TYPE, NULL, True);
        if (!gl.ctx) {
            fail("could not create a GL context");
            return 0;
        }
    }

    /* A 1x1 pbuffer, only so the context can be made current before the real
     * FBOs exist. Being honest about this: it is required by the GLX API, and
     * every pixel actually rendered later goes into an FBO. */
    int pb[] = { GLX_PBUFFER_WIDTH, 1, GLX_PBUFFER_HEIGHT, 1, None };
    gl.pbuf = glXCreatePbuffer(gl.dpy, gl.config, pb);
    if (!gl.pbuf) {
        fail("glXCreatePbuffer failed");
        return 0;
    }
    if (!glXMakeContextCurrent(gl.dpy, gl.pbuf, gl.pbuf, gl.ctx)) {
        fail("glXMakeContextCurrent failed");
        return 0;
    }

    const char *renderer = (const char *)glGetString(GL_RENDERER);
    const char *version  = (const char *)glGetString(GL_VERSION);
    snprintf(gl.stats.renderer, sizeof gl.stats.renderer, "%s",
             renderer ? renderer : "unknown");
    snprintf(gl.stats.version, sizeof gl.stats.version, "%s",
             version ? version : "unknown");

    /* GLSL 3.30 is a hard requirement of glass.frag. Check it rather than
     * discovering it through a compile error. */
    GLint major = 0, minor = 0;
    glGetIntegerv(GL_MAJOR_VERSION, &major);
    glGetIntegerv(GL_MINOR_VERSION, &minor);
    if (major < 3 || (major == 3 && minor < 3)) {
        fail("GL %d.%d is too old; the glass shader needs GL 3.3", major, minor);
        return 0;
    }
    return 1;
}

/* --------------------------------------------------------------- targets */

static GLuint make_texture(int w, int h) {
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    /* The CPU frost clamps its samples at the canvas edge, so the GPU does the
     * same: a wrapped edge would smear the opposite side of the screen into a
     * corner surface. */
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return t;
}

static int attach(GLuint fbo, GLuint tex) {
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                           GL_TEXTURE_2D, tex, 0);
    GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (st != GL_FRAMEBUFFER_COMPLETE) {
        fail("a framebuffer object could not be completed (0x%x)", st);
        return 0;
    }
    return 1;
}

static void destroy_targets(void) {
    if (gl.frost_fbo[0]) glDeleteFramebuffers(2, gl.frost_fbo);
    if (gl.frost_tex[0]) glDeleteTextures(2, gl.frost_tex);
    if (gl.glass_fbo)    glDeleteFramebuffers(1, &gl.glass_fbo);
    if (gl.glass_tex)    glDeleteTextures(1, &gl.glass_tex);
    if (gl.backdrop_tex) glDeleteTextures(1, &gl.backdrop_tex);
    gl.frost_fbo[0] = gl.frost_fbo[1] = 0;
    gl.frost_tex[0] = gl.frost_tex[1] = 0;
    gl.glass_fbo = gl.glass_tex = gl.backdrop_tex = 0;
    gl.frame_ready = 0;
}

static int create_targets(int w, int h) {
    destroy_targets();
    gl.w = w;
    gl.h = h;
    /* The frost works at a reduced resolution that the user controls. It is
     * cached here because changing it invalidates the framebuffers, and the
     * prepare pass has to notice that. */
    int sc = glass_blur_scale();
    gl.frost_scale = sc;
    gl.iw = w / sc > 0 ? w / sc : 1;
    gl.ih = h / sc > 0 ? h / sc : 1;

    gl.backdrop_tex = make_texture(w, h);
    gl.glass_tex    = make_texture(w, h);
    glGenFramebuffers(1, &gl.glass_fbo);
    if (!attach(gl.glass_fbo, gl.glass_tex)) return 0;

    int i;
    for (i = 0; i < 2; i++) gl.frost_tex[i] = make_texture(gl.iw, gl.ih);
    glGenFramebuffers(2, gl.frost_fbo);
    for (i = 0; i < 2; i++)
        if (!attach(gl.frost_fbo[i], gl.frost_tex[i])) return 0;

    return 1;
}

/* ---------------------------------------------------------------- shaders */

static const char *common_vs_src =
    "#version 330 core\n"
    "layout (location = 0) in vec2 aPos;\n"
    "out vec2 vPass;\n"
    "void main() {\n"
    "    vPass = aPos * 0.5 + 0.5;\n"
    "    gl_Position = vec4(aPos, 0.0, 1.0);\n"
    "}\n";

/* One separable box pass, the same filter the CPU frost uses. A box is used
 * rather than a gaussian because the CPU builds three box passes and the two
 * backends have to agree on the result, not merely on something plausible. */
static const char *blur_fs_src =
    "#version 330 core\n"
    "in vec2 vPass;\n"
    "out vec4 outColour;\n"
    "uniform sampler2D uTex;\n"
    "uniform vec2 uTexel;\n"
    "uniform vec2 uDir;\n"
    "uniform int  uRadius;\n"
    "void main() {\n"
    "    vec3 sum = vec3(0.0);\n"
    "    float count = 0.0;\n"
    "    for (int i = -10; i <= 10; i++) {\n"
    "        if (i < -uRadius || i > uRadius) continue;\n"
    "        sum += texture(uTex, vPass + uDir * uTexel * float(i)).rgb;\n"
    "        count += 1.0;\n"
    "    }\n"
    "    outColour = vec4(sum / max(count, 1.0), 1.0);\n"
    "}\n";

/* Downsample by the frost scale with four bilinear taps, which is exactly a
 * box average over the source block. */
static const char *down_fs_src =
    "#version 330 core\n"
    "in vec2 vPass;\n"
    "out vec4 outColour;\n"
    "uniform sampler2D uTex;\n"
    "uniform vec2 uSrcTexel;   /* one source pixel, in uv units */\n"
    "uniform vec2 uOffset;     /* half a source block, in uv units */\n"
    "void main() {\n"
    "    vec3 sum = texture(uTex, vPass + uOffset * vec2(-1.0, -1.0)).rgb;\n"
    "    sum += texture(uTex, vPass + uOffset * vec2( 1.0, -1.0)).rgb;\n"
    "    sum += texture(uTex, vPass + uOffset * vec2(-1.0,  1.0)).rgb;\n"
    "    sum += texture(uTex, vPass + uOffset * vec2( 1.0,  1.0)).rgb;\n"
    "    outColour = vec4(sum * 0.25, 1.0);\n"
    "}\n";

static int create_programs(void) {
    GLuint vs;

    /* --- box blur --- */
    {
        vs = compile_shader(GL_VERTEX_SHADER, common_vs_src, "blur vertex");
        if (!vs) return 0;
        GLuint fs = compile_shader(GL_FRAGMENT_SHADER, blur_fs_src, "blur fragment");
        if (!fs) { glDeleteShader(vs); return 0; }
        gl.blur_prog = link_program(vs, fs, "blur program");
        glDeleteShader(fs);
        glDeleteShader(vs);
        if (!gl.blur_prog) return 0;
    }

    /* --- downsample --- */
    {
        vs = compile_shader(GL_VERTEX_SHADER, common_vs_src, "down vertex");
        if (!vs) return 0;
        GLuint fs = compile_shader(GL_FRAGMENT_SHADER, down_fs_src, "down fragment");
        if (!fs) { glDeleteShader(vs); return 0; }
        gl.down_prog = link_program(vs, fs, "down sample program");
        glDeleteShader(fs);
        glDeleteShader(vs);
        if (!gl.down_prog) return 0;
    }

    /* --- glass --- */
    {
        vs = compile_shader(GL_VERTEX_SHADER, common_vs_src, "glass vertex");
        if (!vs) return 0;
        /* glass_frag_source.h contains the GLSL already including its own
         * #version line and the generated material constants. */
        GLuint fs = compile_shader(GL_FRAGMENT_SHADER, GLASS_FRAG_SOURCE,
                                   "glass fragment");
        if (!fs) { glDeleteShader(vs); return 0; }
        gl.prog = link_program(vs, fs, "glass program");
        glDeleteShader(fs);
        glDeleteShader(vs);
        if (!gl.prog) return 0;
    }

    gl.uBackdrop  = glGetUniformLocation(gl.prog, "uBackdrop");
    gl.uScreen    = glGetUniformLocation(gl.prog, "uScreen");
    gl.uGroupCentre = glGetUniformLocation(gl.prog, "uGroupCentre");
    gl.uLens      = glGetUniformLocation(gl.prog, "uLens");
    gl.uLensR     = glGetUniformLocation(gl.prog, "uLensR");
    gl.uLensCount = glGetUniformLocation(gl.prog, "uLensCount");
    gl.uSmoothK   = glGetUniformLocation(gl.prog, "uSmoothK");
    gl.uBevel     = glGetUniformLocation(gl.prog, "uBevel");
    gl.uDepth     = glGetUniformLocation(gl.prog, "uDepth");
    gl.uFresnel   = glGetUniformLocation(gl.prog, "uFresnel");
    gl.uSpecular  = glGetUniformLocation(gl.prog, "uSpecular");
    gl.uShiny     = glGetUniformLocation(gl.prog, "uShininess");
    gl.uAlpha     = glGetUniformLocation(gl.prog, "uAlpha");
    gl.uTintAlpha = glGetUniformLocation(gl.prog, "uTintAlpha");
    gl.uTint      = glGetUniformLocation(gl.prog, "uTint");
    gl.uAbsorb    = glGetUniformLocation(gl.prog, "uAbsorb");
    gl.uLensPower   = glGetUniformLocation(gl.prog, "uLensPower");
    gl.uLensA       = glGetUniformLocation(gl.prog, "uLensA");
    gl.uLensB       = glGetUniformLocation(gl.prog, "uLensB");
    gl.uLensC       = glGetUniformLocation(gl.prog, "uLensC");
    gl.uLensD       = glGetUniformLocation(gl.prog, "uLensD");
    gl.uNoise       = glGetUniformLocation(gl.prog, "uNoise");
    gl.uGlowWeight  = glGetUniformLocation(gl.prog, "uGlowWeight");
    gl.uGlowBias    = glGetUniformLocation(gl.prog, "uGlowBias");
    gl.uGlowEdge0   = glGetUniformLocation(gl.prog, "uGlowEdge0");
    gl.uGlowEdge1   = glGetUniformLocation(gl.prog, "uGlowEdge1");
    gl.uVibrancy    = glGetUniformLocation(gl.prog, "uVibrancy");
    gl.uContrast    = glGetUniformLocation(gl.prog, "uContrast");
    gl.uInnerShadow = glGetUniformLocation(gl.prog, "uInnerShadow");
    gl.uBevelAniso  = glGetUniformLocation(gl.prog, "uBevelAniso");
    return 1;
}

/* --------------------------------------------------------------- geometry */

static int create_quad(void) {
    static const float verts[] = {
        -1.0f, -1.0f,
         1.0f, -1.0f,
        -1.0f,  1.0f,
         1.0f,  1.0f
    };
    glGenVertexArrays(1, &gl.quad_vao);
    glGenBuffers(1, &gl.quad_vbo);
    glBindVertexArray(gl.quad_vao);
    glBindBuffer(GL_ARRAY_BUFFER, gl.quad_vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof verts, verts, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, (void *)0);
    glBindVertexArray(0);
    return 1;
}

static void draw_quad(void) {
    glBindVertexArray(gl.quad_vao);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glBindVertexArray(0);
}

/* ------------------------------------------------------------- public API */

int gl_glass_available(void) { return gl.available; }

const char *gl_glass_status(void) {
    return gl.status[0] ? gl.status : "not initialised";
}

int gl_glass_resize(int width, int height) {
    if (!gl.available) return 0;
    if (width == gl.w && height == gl.h) return 1;
    if (!create_targets(width, height)) { gl.available = 0; return 0; }
    return 1;
}

int gl_glass_init(Display *dpy, int width, int height) {
    memset(&gl, 0, sizeof gl);
    gl.status[0] = 0;
    gl.available = 0;

    if (!dpy) { fail("no X display"); return 0; }
    if (!glXQueryExtension(dpy, NULL, NULL)) {
        fail("X server has no GLX extension");
        return 0;
    }
    gl.dpy = dpy;
    gl.screen = DefaultScreen(dpy);

    if (!create_context()) return 0;
    if (!create_programs()) return 0;
    if (!create_quad()) { fail("could not create the quad geometry"); return 0; }
    if (!create_targets(width > 0 ? width : 1920,
                        height > 0 ? height : 1080)) return 0;

    gl.available = 1;
    gl.status[0] = 0;
    return 1;
}

void gl_glass_shutdown(void) {
    if (gl.prog) glDeleteProgram(gl.prog);
    if (gl.blur_prog) glDeleteProgram(gl.blur_prog);
    if (gl.down_prog) glDeleteProgram(gl.down_prog);
    destroy_targets();
    if (gl.quad_vbo) glDeleteBuffers(1, &gl.quad_vbo);
    if (gl.quad_vao) glDeleteVertexArrays(1, &gl.quad_vao);
    if (gl.pbuf) glXDestroyPbuffer(gl.dpy, gl.pbuf);
    if (gl.ctx) {
        glXMakeContextCurrent(gl.dpy, None, None, NULL);
        glXDestroyContext(gl.dpy, gl.ctx);
    }
    if (gl.cmap) XFreeColormap(gl.dpy, gl.cmap);
    gl.available = 0;
    gl.prog = gl.blur_prog = gl.down_prog = 0;
    gl.pbuf = 0;
    gl.ctx = NULL;
}

/*
 * Upload the canvas and build the frost texture for this frame.
 *
 * Done once per frame, not per surface: the CPU renderer snapshots the canvas
 * before any glass is drawn, so every surface refracts the wallpaper rather
 * than the glass drawn before it. Rebuilding per surface would not only cost a
 * full-screen blur per window, it would make the same UI depend on the order
 * the windows happened to be drawn.
 */
int gl_glass_frame_prepare(Canvas *c, double radius) {
    if (!gl.available || !c) return 0;

    /* A change to the blur downscale invalidates the frost framebuffers, so
     * they are rebuilt here rather than at the point the user drags the
     * slider - the setting may change at any time. */
    if (c->w != gl.w || c->h != gl.h || glass_blur_scale() != gl.frost_scale) {
        if (!create_targets(c->w, c->h)) { gl.available = 0; return 0; }
    }

    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);

    /* The canvas is 0xAARRGGBB, which is BGRA in memory on a little-endian
     * machine, so it uploads directly with no swizzle. */
    glBindTexture(GL_TEXTURE_2D, gl.backdrop_tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, c->w, c->h, 0,
                 GL_BGRA, GL_UNSIGNED_BYTE, c->px);

    /* --- quarter-resolution downsample, box average over each block --- */
    glUseProgram(gl.down_prog);
    glViewport(0, 0, gl.iw, gl.ih);
    glBindFramebuffer(GL_FRAMEBUFFER, gl.frost_fbo[0]);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, gl.backdrop_tex);
    glUniform1i(glGetUniformLocation(gl.down_prog, "uTex"), 0);
    glUniform2f(glGetUniformLocation(gl.down_prog, "uSrcTexel"),
                1.0f / (float)gl.w, 1.0f / (float)gl.h);
    glUniform2f(glGetUniformLocation(gl.down_prog, "uOffset"),
                ((float)gl.frost_scale * 0.5f) / (float)gl.w,
                ((float)gl.frost_scale * 0.5f) / (float)gl.h);
    draw_quad();

    /* --- three separable box passes over the quarter-res image ---------- */
    int r = (int)(radius / (double)gl.frost_scale + 0.5);
    if (r < 1) r = 1;
    if (r > BOX_MAX) r = BOX_MAX;

    glUseProgram(gl.blur_prog);
    glUniform1i(glGetUniformLocation(gl.blur_prog, "uTex"), 0);
    glUniform1i(glGetUniformLocation(gl.blur_prog, "uRadius"), r);
    glUniform2f(glGetUniformLocation(gl.blur_prog, "uTexel"),
                1.0f / (float)gl.iw, 1.0f / (float)gl.ih);

    int cur = 0, pass;
    int passes = glass_params()->blur_iters;
    if (passes < 1) passes = 1;
    if (passes > 6) passes = 6;
    for (pass = 0; pass < passes; pass++) {
        int mid = 1 - cur;
        /* horizontal: cur -> mid */
        glBindFramebuffer(GL_FRAMEBUFFER, gl.frost_fbo[mid]);
        glBindTexture(GL_TEXTURE_2D, gl.frost_tex[cur]);
        glUniform2f(glGetUniformLocation(gl.blur_prog, "uDir"), 1.0f, 0.0f);
        draw_quad();
        /* vertical: mid -> cur */
        glBindFramebuffer(GL_FRAMEBUFFER, gl.frost_fbo[cur]);
        glBindTexture(GL_TEXTURE_2D, gl.frost_tex[mid]);
        glUniform2f(glGetUniformLocation(gl.blur_prog, "uDir"), 0.0f, 1.0f);
        draw_quad();
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    gl.frost_index = cur;
    gl.frame_ready = 1;
    return 1;
}

void gl_glass_frame_release(void) {
    gl.frame_ready = 0;
}

int gl_glass_draw(Canvas *c, const GlLens *lenses, int n,
                  const GlOptics *o) {
    if (!gl.available || !c || n <= 0 || !o) return 0;
    if (c->w != gl.w || c->h != gl.h) {
        if (!gl_glass_resize(c->w, c->h)) return 0;
    }
    /* Without a prepared frost there is nothing to refract; let the caller use
     * the CPU path rather than drawing black glass. */
    if (!gl.frame_ready) return 0;
    if (n > 8) n = 8;

    glBindFramebuffer(GL_FRAMEBUFFER, gl.glass_fbo);
    glViewport(0, 0, gl.w, gl.h);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);

    /* No blending: the shader writes straight colour and coverage, and the
     * caller composites once in C with cv_blend_px. Blending here as well
     * would apply alpha twice and darken every bevel. */
    glDisable(GL_BLEND);

    glUseProgram(gl.prog);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, gl.frost_tex[gl.frost_index]);
    glUniform1i(gl.uBackdrop, 0);
    glUniform2f(gl.uScreen, (float)gl.w, (float)gl.h);

    /* The magnification pulls toward one point, so a group of lenses needs a
     * shared centre. The centroid of the group is the only choice that keeps
     * the distortion continuous across a merged body. */
    double gcx = 0.0, gcy = 0.0;
    int i;
    for (i = 0; i < n; i++) {
        gcx += lenses[i].x + lenses[i].w * 0.5;
        gcy += lenses[i].y + lenses[i].h * 0.5;
    }
    glUniform2f(gl.uGroupCentre, (float)(gcx / n), (float)(gcy / n));

    /*
     * Upload the whole array, not one element at a time.
     *
     * glUniform4f writes a single element, and for an array uniform it always
     * writes element 0, so a loop over i silently kept overwriting the first
     * lens and left the rest zeroed. A one-lens surface looked correct, which
     * is why this survived: any group of two or more shapes - every window
     * body, fused sidebar, merged pane - had no geometry at all and rendered
     * as nothing. glUniform4fv/1fv move the entire block in one call.
     */
    {
        GLfloat lv[MAX_LENSES * 4];
        GLfloat rv[MAX_LENSES];
        for (i = 0; i < n; i++) {
            lv[i * 4 + 0] = (float)lenses[i].x;
            lv[i * 4 + 1] = (float)lenses[i].y;
            lv[i * 4 + 2] = (float)lenses[i].w;
            lv[i * 4 + 3] = (float)lenses[i].h;
            /* The radius is a separate array. It used to be omitted entirely,
             * and the shader read .w - the height - as the corner radius,
             * which made every rectangle on the GPU path render as a pill. */
            rv[i] = (float)lenses[i].r;
        }
        glUniform4fv(gl.uLens, n, lv);
        glUniform1fv(gl.uLensR, n, rv);
    }
    glUniform1i(gl.uLensCount, n);
    glUniform1f(gl.uSmoothK, (float)o->smooth_k);
    glUniform1f(gl.uBevel, (float)(o->bevel > 0.5 ? o->bevel : 0.5));
    /* Must match `depth = bevel * 6.0` in optics.c. */
    glUniform1f(gl.uDepth, (float)((o->bevel > 0.5 ? o->bevel : 0.5) * 6.0));
    glUniform1f(gl.uFresnel, (float)o->fresnel);
    glUniform1f(gl.uSpecular, (float)o->specular);
    glUniform1f(gl.uShiny, (float)o->shininess);
    glUniform1f(gl.uAlpha, (float)o->alpha);
    glUniform1f(gl.uTintAlpha, (float)o->tint_alpha);
    glUniform3f(gl.uTint,
                ((o->tint >> 16) & 0xFF) / 255.0f,
                ((o->tint >> 8) & 0xFF) / 255.0f,
                (o->tint & 0xFF) / 255.0f);
    glUniform1f(gl.uAbsorb, (float)o->absorb);

    /* Live material. Read fresh every draw, so a slider in Settings changes
     * the very next frame without restarting the renderer. */
    {
        const GlassParams *gp = glass_params();
        glUniform1f(gl.uLensPower,  (float)gp->lens_power);
        glUniform1f(gl.uLensA,      (float)gp->lens_a);
        glUniform1f(gl.uLensB,      (float)gp->lens_b);
        glUniform1f(gl.uLensC,      (float)gp->lens_c);
        glUniform1f(gl.uLensD,      (float)gp->lens_d);
        glUniform1f(gl.uNoise,      (float)gp->noise);
        glUniform1f(gl.uGlowWeight, (float)gp->glow_weight);
        glUniform1f(gl.uGlowBias,   (float)gp->glow_bias);
        glUniform1f(gl.uGlowEdge0,  (float)gp->glow_edge0);
        glUniform1f(gl.uGlowEdge1,  (float)gp->glow_edge1);
        glUniform1f(gl.uVibrancy,    (float)gp->vibrancy);
        glUniform1f(gl.uContrast,    (float)gp->contrast);
        glUniform1f(gl.uInnerShadow, (float)gp->inner_shadow);
        glUniform1f(gl.uBevelAniso,  (float)gp->bevel_aniso);
    }

    draw_quad();

    /* Read the group's bounding box back and composite it into the canvas. The
     * rest of the desktop - text, icons - then draws on top with the CPU path,
     * exactly as before. Only the box can have changed, so a full-screen
     * transfer per surface is avoided. */
    double x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
    for (i = 0; i < n; i++) {
        if (lenses[i].x < x0) x0 = lenses[i].x;
        if (lenses[i].y < y0) y0 = lenses[i].y;
        if (lenses[i].x + lenses[i].w > x1) x1 = lenses[i].x + lenses[i].w;
        if (lenses[i].y + lenses[i].h > y1) y1 = lenses[i].y + lenses[i].h;
    }
    int bx = (int)floor(x0) - 2, by = (int)floor(y0) - 2;
    int bw = (int)ceil(x1 - x0) + 4, bh = (int)ceil(y1 - y0) + 4;
    if (bx < 0) { bw += bx; bx = 0; }
    if (by < 0) { bh += by; by = 0; }
    if (bx + bw > c->w) bw = c->w - bx;
    if (by + bh > c->h) bh = c->h - by;
    if (bw <= 0 || bh <= 0) return 1;

    unsigned char *buf = malloc((size_t)bw * bh * 4);
    if (!buf) return 0;

    /* glReadPixels has its origin bottom-left. */
    glReadBuffer(GL_COLOR_ATTACHMENT0);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glReadPixels(bx, gl.h - (by + bh), bw, bh,
                 GL_RGBA, GL_UNSIGNED_BYTE, buf);

    int y, x;
    for (y = 0; y < bh; y++) {
        const unsigned char *row = buf + (size_t)(bh - 1 - y) * bw * 4;
        for (x = 0; x < bw; x++) {
            const unsigned char *p = row + (size_t)x * 4;
            double a = p[3] / 255.0;
            if (a <= 0.0) continue;
            cv_blend_px(c, bx + x, by + y,
                        ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2], a);
        }
    }
    free(buf);

    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    gl.stats.frames++;
    return 1;
}

/*
 * Shadows stay on the CPU. A shadow is a handful of large, fully opaque shape
 * fills rather than a per-pixel effect, so the GPU has nothing to win here, and
 * keeping it in one place guarantees the shadow does not move when the renderer
 * changes.
 */
int gl_glass_shadow(Canvas *c, double x, double y, double w, double h,
                    double r, double spread, double alpha) {
    if (!gl.available) return 0;
    int i;
    for (i = (int)spread; i >= 1; i--) {
        double t = 1.0 - (double)i / (spread + 1.0);
        double a = alpha * t * t * 0.30;
        cv_round_rect(c, x - i, y - i + spread * 0.42,
                      w + i * 2.0, h + i * 2.0, r + i, 0x000000, a);
    }
    return 1;
}

void gl_glass_stats(GlStats *out) {
    if (!out) return;
    *out = gl.stats;
}
