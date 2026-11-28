/*
 * Anything OS - native desktop shell.
 *
 * This program is the desktop environment. It paints the wallpaper, the menu
 * bar, the dock, window frames and window contents into a software canvas, then
 * blits the finished frame to the X root window. It also handles all mouse and
 * keyboard input, and manages window stacking, focus and dragging - so it is
 * the window manager as well as the shell.
 *
 * There is no HTML, no browser engine and no GL anywhere in this path. That is
 * deliberate: a virtual machine gives the OS a framebuffer and nothing else, so
 * an OS desktop has to be able to draw with the CPU.
 */

#include "gfx.h"
#include "glass.h"
#include "optics.h"
#include "gl_glass.h"
#include "material.h"
#include "shapes.h"
#include "shell.h"
#include "theme.h"
#include "text.h"
#include "glassparams.h"
#include "install.h"
#include "calc.h"
#include "calcui.h"
#include "appui.h"
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Xft/Xft.h>
#include <X11/keysym.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <math.h>
#include <unistd.h>
#include <sys/stat.h>
#include <time.h>

Display *g_dpy;
Pixmap g_mask_pixmap;

void gfx_text_topleft(Canvas *c, XftFont *font, const char *text,
                      int x, int y, uint32_t rgb, double alpha);
int gfx_text_width(XftFont *font, const char *text);

/* --------------------------------------------------------- glass backends */
/*
 * The desktop draws glass through one of two renderers:
 *
 *   GPU  native/gl_glass.c + native/glass.frag, an OpenGL 3.3 path. This is
 *        what a real laptop uses; the per-pixel optics run on the graphics
 *        processor, so a 2560x1600 panel costs no extra CPU.
 *   CPU  native/optics.c, the same optical model evaluated on the CPU. Always
 *        available, needs no driver, and is the reference the GPU path is
 *        checked against.
 *
 * Selection happens once at startup: try the GPU, and if any part of the
 * initialisation fails, fall back. Every surface goes through these two calls,
 * so the backend cannot be mixed up per-widget.
 */
static int use_gpu = 0;
static char backend_reason[256] = "CPU renderer (default)";

static void glass_backend_init(int w, int h) {
    const char *want = getenv("ANYTHING_RENDERER");   /* "cpu", "gpu" or unset */
    if (want && !strcmp(want, "cpu")) {
        snprintf(backend_reason, sizeof backend_reason,
                 "CPU renderer (requested with ANYTHING_RENDERER=cpu)");
        return;
    }
    if (gl_glass_init(g_dpy, w, h)) {
        use_gpu = 1;
        GlStats st;
        gl_glass_stats(&st);
        snprintf(backend_reason, sizeof backend_reason, "GPU: %.60s", st.renderer);
        return;
    }
    snprintf(backend_reason, sizeof backend_reason, "CPU renderer (%s)",
             gl_glass_status());
}

/* One glass surface with the given optics. Falls back per frame if the GPU
 * path fails at runtime, so a driver crash mid-session does not leave the
 * screen unpainted. */
static void glass_surface_draw(Canvas *c, const Lens *lenses, int n,
                               const GlassOptics *o) {
    if (use_gpu) {
        GlOptics go;
        go.ior = o->ior; go.dispersion = o->dispersion;
        go.thickness = o->thickness; go.bevel = o->bevel;
        go.smooth_k = o->smooth_k; go.frost = o->frost;
        go.tint_alpha = o->tint_alpha; go.milk = o->milk;
        go.tint = o->tint; go.absorb = o->absorb;
        go.fresnel = o->fresnel; go.specular = o->specular;
        go.shininess = o->shininess; go.alpha = o->alpha;

        GlLens gl_[8];
        int i;
        for (i = 0; i < n && i < 8; i++) {
            gl_[i].x = lenses[i].x; gl_[i].y = lenses[i].y;
            gl_[i].w = lenses[i].w; gl_[i].h = lenses[i].h;
            gl_[i].r = lenses[i].r;
        }
        if (gl_glass_draw(c, gl_, n, &go)) return;

        /* The GPU path failed mid-flight: record it and finish this frame on
         * the CPU rather than leaving a hole where the surface should be. */
        snprintf(backend_reason, sizeof backend_reason,
                 "CPU renderer (GPU failed: %.200s)", gl_glass_status());
        use_gpu = 0;
    }
    glass_lens_draw(c, lenses, n, o);
}

static void glass_shadow_draw(Canvas *c, double x, double y, double w,
                              double h, double r, double spread, double a) {
    glass_lens_shadow(c, x, y, w, h, r, spread, a);
}

/* Exported so shell.c uses the identical drawing funnel - one place decides
 * which backend runs, so a shell surface can never accidentally bypass the
 * GPU path or the CPU fallback. */
int shell_glass_group(Canvas *c, const ShapeGroup *g, const GlassOptics *o);
void shell_glass_shadow(Canvas *c, double x, double y, double w, double h,
                        double r, double spread, double a);

/* Draw a group of authored glass shapes with one optical preset.
 *
 * This is the single funnel every glass surface in the system goes through.
 * The shapes themselves come from shapes.c, so the geometry of a surface is
 * described once and both renderers receive the identical lens list. */
int shell_glass_group(Canvas *c, const ShapeGroup *g,
                      const GlassOptics *o) {
    if (g->n <= 0) return 0;
    glass_surface_draw(c, g->v, g->n, o);
    return 1;
}

void shell_glass_shadow(Canvas *c, double x, double y, double w, double h,
                        double r, double spread, double a) {
    glass_shadow_draw(c, x, y, w, h, r, spread, a);
}

/* ------------------------------------------------------------------ theme */
/* Layout metrics and palette live in theme.h so the shell and the app
 * interiors cannot disagree about them. */

static int SW, SH;
static Canvas cv;
static Window root;
static XImage *ximg;
static GC wgc;
XftFont *f_ui, *f_ui_small, *f_title, *f_clock, *f_big, *f_menu;
static XRenderColor dummy = {0, 0, 0, 0xffff};

/* ------------------------------------------------------------------- apps */
typedef struct { const char *name; const char *title; int w, h; } AppSpec;
static AppSpec specs[] = {
    { "Files",    "Files",             620, 400 },
    { "Terminal", "Terminal",          660, 420 },
    { "Notes",    "Notes",             540, 440 },
    { "Settings", "Settings",          620, 460 },
    { "About",    "About This System", 560, 470 },
    { "Monitor",  "System Monitor",    486, 430 },
    { "Calc",     "Calculator",        318, 468 },
};
#define NAPP ((int)(sizeof(specs) / sizeof(specs[0])))

typedef struct {
    int used, app, x, y, w, h, z, dragging, dx, dy;
} Win;

static Win wins[MAX_WIN];
static int ztop = 0;
static int hover = -1;
static int menu_open = 0;
static int boot_frames = 0;

/* v2 shell state. The surfaces themselves live in shell.c; this file owns the
 * instances because it owns the event loop that mutates them. */
static ControlCentre cc;
static Spotlight     sp;
static NoticeStack   notices;
static GlassSettingsUI gsui;
static Installer     installer;
static int           installer_on;

/* OS basics. Each app owns its own model here rather than sharing one: the
 * calculator has a calculation in progress, the monitor has a sampler holding
 * the previous CPU counters, and neither belongs to the window manager. */
static SysIdentity   self_id;   /* read once at startup; see main() */
static CalcState     calc;
static MonitorState  monitor;
static int           calc_hover = -1;
static int           calc_armed = -1;

/* ---------------------------------------------------------------- helpers */

static void text(Canvas *c, XftFont *f, const char *s, int x, int y,
                 uint32_t rgb, double a) {
    gfx_text_topleft(c, f, s, x, y, rgb, a);
}

/* Draw a string centred inside [x, x+w). */
static void text_center(Canvas *c, XftFont *f, const char *s, int x, int w,
                        int y, uint32_t rgb, double a) {
    int tw = gfx_text_width(f, s);
    text(c, f, s, x + (w - tw) / 2, y, rgb, a);
}

static void text_right(Canvas *c, XftFont *f, const char *s, int right,
                       int y, uint32_t rgb, double a) {
    text(c, f, s, right - gfx_text_width(f, s), y, rgb, a);
}

/* ------------------------------------------------------------- wallpaper */
/*
 * A deep blue gradient with a soft radial glow, so the desktop reads as a
 * designed surface rather than a flat fill.
 */
static void paint_wallpaper(Canvas *c) {
    /*
     * macOS 26's default wallpaper is a dark, softly lit abstract surface with
     * large colour fields bleeding into each other. Reproducing that with
     * radial "metaball" fields gives the glass something worth refracting:
     * a flat colour would make the material look like grey plastic.
     */
    cv_gradient(c, 0, 0, c->w, c->h, 0x2E4A78, 0x101A2A);

    struct { double x, y, r; uint32_t col; double a; } blobs[] = {
        { 0.22, 0.24, 0.68, 0x5C90D8, 0.72 },   /* blue, upper left   */
        { 0.78, 0.18, 0.58, 0x9A6FD8, 0.58 },   /* violet, upper right*/
        { 0.55, 0.80, 0.62, 0x2E96B8, 0.52 },   /* teal, lower middle */
        { 0.90, 0.72, 0.46, 0xD86A55, 0.40 },   /* warm ember, bottom */
        { 0.08, 0.90, 0.50, 0x3E68A8, 0.44 },   /* deep blue, bottom  */
    };
    int n = (int)(sizeof(blobs) / sizeof(blobs[0]));
    int b;
    for (b = 0; b < n; b++) {
        double cxp = blobs[b].x * c->w, cyp = blobs[b].y * c->h;
        double R = blobs[b].r * (c->w > c->h ? c->w : c->h);
        uint32_t col = blobs[b].col;
        double amax = blobs[b].a;
        int y, x;
        for (y = (int)(cyp - R); y < (int)(cyp + R); y++) {
            if (y < 0 || y >= c->h) continue;
            for (x = (int)(cxp - R); x < (int)(cxp + R); x++) {
                if (x < 0 || x >= c->w) continue;
                double dx = (x - cxp) / R, dy = (y - cyp) / R;
                double d = sqrt(dx * dx + dy * dy);
                if (d >= 1.0) continue;
                /* smooth falloff, steeper than linear for a soft core */
                double t = 1.0 - d;
                double a = amax * t * t * t * (3 - 2 * t);
                cv_blend_px(c, x, y, col, a);
            }
        }
    }

    /* subtle grain: breaks up banding in the gradient, as real wallpapers do */
    int y;
    for (y = 0; y < c->h; y += 1) {
        int x;
        unsigned seed = 0x9E3779B9u ^ (unsigned)(y * 2654435761u);
        for (x = 0; x < c->w; x += 1) {
            seed = seed * 1664525u + 1013904223u;
            if ((seed >> 27) > 24) {
                double a = ((seed >> 20) & 7) / 255.0 * 0.35;
                uint32_t *d = &c->px[(size_t)y * c->w + x];
                int r = (*d >> 16) & 0xFF, g = (*d >> 8) & 0xFF, bb = *d & 0xFF;
                r = (int)(r + (255 - r) * a);
                g = (int)(g + (255 - g) * a);
                bb = (int)(bb + (255 - bb) * a);
                *d = 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)bb;
            }
        }
    }
}

/* -------------------------------------------------------------- menu bar */
/* The clock string, computed in one place. Hit-testing needs its width to know
 * where the status cluster starts, and it must be the same string that was
 * painted or the cluster shifts under the pointer as the minute changes. */
static void menubar_clock(char *buf, size_t n) {
    time_t t = time(NULL);
    struct tm *tm = localtime(&t);
    strftime(buf, n, "%a %d %b  %H:%M", tm);
}

static int menubar_clock_width(void) {
    char clk[64];
    menubar_clock(clk, sizeof clk);
    return gfx_text_width(f_menu, clk);
}

static void paint_menubar(Canvas *c) {
    /* A full-bleed strip of liquid glass. It refracts the wallpaper directly
     * beneath it, so the bar takes on the colour of whatever is behind the
     * top of the screen - which is the defining trait of the material. */
    ShapeGroup bar;
    sh_menubar(&bar, c->w, MENUBAR_H);
    shell_glass_group(c, &bar, &OPT_MENUBAR);
    cv_hline(c, 0, MENUBAR_H - 1, c->w, 0x000000, 0.18);
    cv_hline(c, 0, MENUBAR_H, c->w, 0xFFFFFF, 0.10);

    /* The system mark, drawn as a clean silhouette rather than a glyph. */
    int my = MENUBAR_H / 2;
    cv_circle(c, 20, my + 1, 6.0, 0xFFFFFF, 0.92);
    cv_rect(c, 19, my - 7, 2.2, 4, 0xFFFFFF, 0.92);
    cv_circle(c, 20, my + 1, 6.0, 0x000000, 0.35);
    cv_circle(c, 20, my + 1.4, 5.2, 0xF2F4F8, 0.95);

    int x = 38;
    const char *menus[] = { "Anything", "File", "Edit", "View", "Window", "Help" };
    int i;
    for (i = 0; i < 6; i++) {
        text(c, f_menu, menus[i], x, 6, 0x1B1B1F, 0.92);
        x += gfx_text_width(f_menu, menus[i]) + 20;
    }

    char clk[64];
    menubar_clock(clk, sizeof clk);
    text_right(c, f_menu, clk, c->w - 14, 6, 0x000000, 0.88);

    /* The right-hand cluster, including the search pill, Wi-Fi, battery and
     * the Control Centre button. Painting and hit-testing both go through
     * shell.c so a glyph can never drift away from its click target. */
    menubar_status_draw(c, c->w, gfx_text_width(f_menu, clk),
                        cc.open, sp.open);
}

/* ------------------------------------------------------------------- dock */
static void dock_metrics(int *dx, int *dy, int *dw) {
    /* The dock is a capsule with real padding: DOCK_PAD on each side and a
     * gap between icons that is smaller than the padding, so the row reads as
     * a group floating inside a container rather than a strip of tiles that
     * happen to be near each other. */
    int total = NAPP * DOCK_ICON + (NAPP - 1) * DOCK_GAP;
    *dw = total + DOCK_PAD * 2;
    *dx = (SW - *dw) / 2;
    /* Floating, not bolted to the screen edge: a 12 px gap below the capsule
     * is what makes it read as a surface hovering over the desktop. The first
     * version sat flush on the bottom pixel row, which looked like a bar. */
    *dy = SH - DOCK_H - 12;
}

static void paint_dock(Canvas *c) {
    int dx, dy, dw;
    dock_metrics(&dx, &dy, &dw);
    int dh = DOCK_H;

    /* The dock is the showcase for the material, so it keeps the heaviest
     * blur in the system - the wallpaper's colour fields bloom through it.
     *
     * But it is also smoked rather than bleached. The first version tinted the
     * slab almost white on a light wallpaper, which made every pale icon
     * dissolve into it: a probe of that frame found the gap between two tiles
     * and the tiles themselves within two luminance steps of each other. A
     * mid-dark tint is what lets a white folder glyph and a pale calculator
     * tile both sit on it with a visible edge.
     */
    glass_shadow_draw(c, dx, dy, dw, dh, 26, 18, 0.52);
    ShapeGroup slab;
    sh_dock_slab(&slab, dx, dy, dw, dh);
    GlassOptics dopt = OPT_DOCK;
    dopt.tint = 0x0E1725;
    dopt.tint_alpha = 0.40;
    shell_glass_group(c, &slab, &dopt);
    /* A dark wash over the lens, which both steadies the backdrop and gives
     * the top rim something to sit against. */
    cv_round_rect(c, dx, dy, dw, dh, dh * 0.48, 0x0B1220, 0.34);
    /* Specular top edge and a soft inner glow, so the capsule has thickness. */
    cv_round_rect_ya(c, dx + 1, dy + 1, dw - 2, dh * 0.42, dh * 0.42,
                     0xFFFFFF, 0.13, 0.0);
    /* Rim: a hairline around the capsule, brighter along the top edge. */
    cv_rrect_stroke(c, dx, dy, dw, dh, dh * 0.48, 1.1, 0xFFFFFF, 0.13);
    cv_push_clip(c, dx, dy, dw, dh * 0.55, dh * 0.48);
    cv_rrect_stroke(c, dx, dy, dw, dh, dh * 0.48, 1.2, 0xFFFFFF, 0.30);
    cv_pop_clip(c);

    int i;
    for (i = 0; i < NAPP; i++) {
        int ix = dx + DOCK_PAD + i * (DOCK_ICON + DOCK_GAP);
        /* Vertically centred in the slab. Ten pixels above and twelve below
         * put every icon a little high, which the eye reads as a misaligned
         * row even when the spacing is exact. */
        int iy = dy + (dh - DOCK_ICON) / 2;
        int lift = (hover == i) ? 7 : 0;
        double sz = DOCK_ICON + (hover == i ? 5 : 0);
        int x = ix - (hover == i ? 2 : 0);
        int y = iy - lift;

        /* Dock tiles.
         *
         * The first version of this drew the rim as a ring of dots - one pixel
         * every two degrees - and the sheen as three overlapping bars. Probed
         * against the render, that is exactly what it looked like: each tile
         * came out as stippled grey noise with no readable glyph. A ring is a
         * ring (cv_ring), a stroke is a stroke (cv_seg), and a light falloff is
         * an alpha ramp (cv_round_rect_ya).
         *
         * Construction, identical for every tile so the row reads as one set:
         *
         *   1. body colour, flat;
         *   2. a top-to-bottom light ramp over it, so the tile is lit from above;
         *   3. a broad soft highlight in the upper third, the glassy cap;
         *   4. a darkening at the bottom, so the tile sits on its own shape;
         *   5. a bright inner rim, stronger along the top edge;
         *   6. a dark outer hairline, which stops the tile blurring into the
         *      dock behind it;
         *   7. a glyph drawn from strokes and shapes at full contrast.
         */
        struct { uint32_t top, bot, ink; } look;
        switch (i) {
            case 0: look = (typeof(look)){ 0x7FBEF8, 0x2C6AC8, 0xFFFFFF }; break; /* Files     */
            case 1: look = (typeof(look)){ 0x3C3C46, 0x14141A, 0x8CF0A0 }; break; /* Terminal  */
            case 2: look = (typeof(look)){ 0xFFE486, 0xEFA61A, 0xFFFDF5 }; break; /* Notes     */
            case 3: look = (typeof(look)){ 0xD3D9E2, 0x79828E, 0x39414C }; break; /* Settings  */
            case 4: look = (typeof(look)){ 0xA6AFBA, 0x555D67, 0xFFFFFF }; break; /* About     */
            /* Monitor is deliberately brighter than the Terminal tile beside
             * it: on the smoked dock slab a very dark tile disappears, and a
             * probe of the first pass measured only 11 luminance steps between
             * this tile and the slab behind it. */
            case 5: look = (typeof(look)){ 0x7C9CBC, 0x3A5372, 0xEAF7FF }; break; /* Monitor   */
            /* Calc sits below the smoked slab rather than above it. The slab
             * reads at luminance 78 once the material actually loads; the old
             * body sat at 60, which is 18 steps away - exactly on the line, and
             * a re-probe after the material fix found it on the wrong side of
             * it. Darkening keeps the tile distinct and matches the app's own
             * dark keypad panel. */
            default:look = (typeof(look)){ 0x2A3541, 0x12181F, 0xF2F6FB }; break; /* Calc      */
        }

        double r = sz * 0.245;
        double cx2 = x + sz * 0.5, cy2 = y + sz * 0.5;

        /* A tight contact shadow. The old one used spread 9 at alpha 0.30 on a
         * 44 px tile, so the shadow was nearly as large as the icon and bled
         * into the neighbouring tiles. */
        cv_shadow(c, x, y + 2.0, sz, sz, r, 4, hover == i ? 0.44 : 0.28);

        /* 1 + 2: body, then the light ramp. */
        cv_round_rect(c, x, y, sz, sz, r, look.bot, 0.99);
        cv_push_clip(c, x, y, sz, sz, r);
        cv_round_rect_ya(c, x, y, sz, sz, r, look.top, 0.94, 0.0);
        /* 3: the cap highlight. Kept low: a strong white wash over the top
         * half desaturates the tile and leaves the glyph sitting in haze. */
        cv_round_rect_ya(c, x, y, sz, sz * 0.46, r, 0xFFFFFF, 0.16, 0.0);
        /* 4: just enough weight at the bottom to seat the tile. */
        cv_round_rect_ya(c, x, y + sz * 0.66, sz, sz * 0.34, r,
                         0x000000, 0.0, 0.11);
        cv_pop_clip(c);

        /* 5: inner rim. Brighter where the light comes from. */
        cv_ring(c, cx2, cy2, sz * 0.5 - 1.0, 1.5, 0xFFFFFF, 0.16);
        cv_push_clip(c, x, y, sz, sz * 0.5, r);
        cv_ring(c, cx2, cy2, sz * 0.5 - 1.0, 1.5, 0xFFFFFF, 0.34);
        cv_pop_clip(c);
        /* 6: outer hairline. */
        cv_ring(c, cx2, cy2, sz * 0.5 - 0.4, 1.0, 0x000000, 0.16);

        /* 7: the glyph. */
        {
            double gx = cx2, gy = cy2;
            double u = sz / 44.0;
            uint32_t ink = look.ink;

            if (i == 0) {                          /* Files: a folder */
                /* Back plate, then the front face over it, so the tab is a
                 * real fold rather than a second rectangle stuck on top. */
                cv_round_rect(c, gx - 11 * u, gy - 9 * u, 11 * u, 6 * u,
                              2.2 * u, ink, 0.80);
                cv_round_rect(c, gx - 11 * u, gy - 6 * u, 22 * u, 15 * u,
                              3.0 * u, ink, 0.98);
                cv_round_rect_ya(c, gx - 11 * u, gy - 6 * u, 22 * u, 15 * u,
                                 3.0 * u, 0x000000, 0.0, 0.16);
                cv_seg(c, gx - 11 * u, gy - 3.4 * u, gx + 11 * u, gy - 3.4 * u,
                       1.2 * u, 0x2C6AC8, 0.35);
            } else if (i == 1) {                   /* Terminal: >_ */
                cv_seg(c, gx - 9 * u, gy - 6 * u, gx - 2.5 * u, gy,
                       2.6 * u, ink, 1.0);
                cv_seg(c, gx - 2.5 * u, gy, gx - 9 * u, gy + 6 * u,
                       2.6 * u, ink, 1.0);
                cv_seg(c, gx + 1.5 * u, gy + 6 * u, gx + 9.5 * u, gy + 6 * u,
                       2.6 * u, ink, 0.92);
            } else if (i == 2) {                   /* Notes: a ruled page */
                cv_round_rect(c, gx - 9 * u, gy - 11 * u, 18 * u, 22 * u,
                              3.2 * u, ink, 0.97);
                cv_round_rect_ya(c, gx - 9 * u, gy - 11 * u, 18 * u, 22 * u,
                                 3.2 * u, 0x000000, 0.0, 0.10);
                {
                    int k;
                    /* A short first line, as if a sentence were in progress. */
                    cv_seg(c, gx - 5 * u, gy - 6.5 * u, gx + 1 * u, gy - 6.5 * u,
                           1.6 * u, 0xD8A423, 0.85);
                    for (k = 0; k < 3; k++)
                        cv_seg(c, gx - 5 * u, gy - 2.0 * u + k * 4.4 * u,
                               gx + 5 * u, gy - 2.0 * u + k * 4.4 * u,
                               1.6 * u, 0x9A7A2E, (k == 2 ? 0.55 : 0.72));
                }
            } else if (i == 3) {                   /* Settings: a gear */
                int k;
                for (k = 0; k < 8; k++) {
                    double a2 = k * M_PI / 4 + M_PI / 8;
                    double tx = gx + cos(a2) * 10.6 * u;
                    double ty = gy + sin(a2) * 10.6 * u;
                    cv_round_rect(c, tx - 2.5 * u, ty - 2.5 * u,
                                  5.0 * u, 5.0 * u, 1.8 * u, ink, 0.95);
                }
                cv_ring(c, gx, gy, 7.4 * u, 5.4 * u, ink, 0.97);
                cv_circle(c, gx, gy, 3.2 * u, look.bot, 0.90);
            } else if (i == 4) {                   /* About: an info mark */
                cv_ring(c, gx, gy, 10.2 * u, 2.0 * u, ink, 0.96);
                cv_circle(c, gx, gy - 5.4 * u, 1.9 * u, ink, 1.0);
                cv_seg(c, gx, gy - 1.4 * u, gx, gy + 6.4 * u, 3.0 * u, ink, 1.0);
            } else if (i == 5) {                   /* Monitor: a pulse trace */
                /* A real polyline: flat, one spike, flat, a smaller dip, flat.
                 * Drawn as strokes, so the line is continuous at any width. */
                double px2[9] = { -13, -7, -4, -1, 1.5, 4.5, 8, 11, 13 };
                double py2[9] = {   1,  1,  1, -8,  1.5, 3.5, 1, -3, 1 };
                int k;
                for (k = 0; k < 8; k++)
                    cv_seg(c, gx + px2[k] * u, gy + py2[k] * u,
                           gx + px2[k + 1] * u, gy + py2[k + 1] * u,
                           2.2 * u, ink, 0.97);
                cv_seg(c, gx - 13 * u, gy + 12 * u, gx + 13 * u, gy + 12 * u,
                       1.4 * u, ink, 0.35);
            } else {                               /* Calc: display and keys */
                cv_round_rect(c, gx - 10 * u, gy - 12 * u, 20 * u, 6.0 * u,
                              1.8 * u, 0x2C3A4A, 0.95);
                cv_seg(c, gx - 7 * u, gy - 9 * u, gx + 2 * u, gy - 9 * u,
                       1.4 * u, 0xFFFFFF, 0.70);
                {
                    int r2, c2;
                    for (r2 = 0; r2 < 3; r2++)
                        for (c2 = 0; c2 < 3; c2++) {
                            uint32_t kc = (c2 == 2) ? 0xE8A93A : 0xF4F7FB;
                            cv_round_rect(c,
                                          gx - 10 * u + c2 * 7.0 * u,
                                          gy - 3.5 * u + r2 * 5.4 * u,
                                          5.6 * u, 4.0 * u, 1.4 * u, kc, 0.96);
                        }
                }
            }
        }

        /* Open indicator: a small dot under the tile, not on it. It used to
         * be drawn 2 px wide in the middle of the icon row, where it read as a
         * smudge on the tile rather than a marker beneath it. */
        {
            int j;
            for (j = 0; j < MAX_WIN; j++)
                if (wins[j].used && wins[j].app == i) {
                    cv_circle(c, x + sz * 0.5, dy + dh - 6.0, 2.1,
                              0xFFFFFF, 0.62);
                    cv_circle(c, x + sz * 0.5, dy + dh - 6.0, 1.6,
                              0x1B2A3C, 0.55);
                    break;
                }
        }
    }
}

/* ---------------------------------------------------------- window planes */

static void paint_files(Canvas *c, int x, int y, int w, int h) {
    int side = 158;

    /* The sidebar is its own slab of glass, fused into the window body by the
     * shape library. It is drawn first, then washed with a light tint so the
     * text stays legible while the frost and rim still show through. */
    ShapeGroup sg;
    sh_app_files(&sg, x, y, w, h, side);
    GlassOptics fo = OPT_WIDGET;
    fo.alpha = 0.55;
    shell_glass_group(c, &sg, &fo);

    cv_rect(c, x, y, side, h, 0xF2F2F6, 0.74);
    cv_rect(c, x + side - 1, y, 1, h, 0x000000, 0.10);

    text(c, f_ui_small, "FAVOURITES", x + 16, y + 14, C_DIM, 1.0);
    const char *fav[] = { "Desktop", "Documents", "Downloads", "Pictures" };
    int i;
    for (i = 0; i < 4; i++) {
        int ry = y + 34 + i * 28;
        if (i == 0) cv_round_rect(c, x + 8, ry - 4, side - 16, 24, 6, C_ACCENT, 0.16);
        text(c, f_ui, fav[i], x + 20, ry, C_TEXT, i == 0 ? 1.0 : 0.85);
    }

    const char *files[] = { "Applications", "Documents", "Downloads", "Pictures",
                            "Music", "Movies", "Anything", "Samples" };
    int cols = (w - side - 32) / 104;
    if (cols < 1) cols = 1;
    for (i = 0; i < 8; i++) {
        int cx = x + side + 20 + (i % cols) * 104;
        int cy = y + 34 + (i / cols) * 96;
        if (cy + 74 > y + h) break;
        cv_round_rect(c, cx, cy + 6, 54, 40, 5, 0x63A0DB, 1.0);
        cv_round_rect(c, cx, cy + 6, 54, 12, 5, 0x7FB6E6, 1.0);
        cv_round_rect(c, cx, cy - 2, 24, 12, 4, 0x7FB6E6, 1.0);
        text_center(c, f_ui_small, files[i], cx - 8, 70, cy + 54, C_TEXT, 0.9);
    }
    text(c, f_ui_small, "8 items  -  412 GB available", x + side + 20,
         y + h - 20, C_DIM, 1.0);
}

static void paint_terminal(Canvas *c, int x, int y, int w, int h) {
    /* The transcript comes from the running system. This used to be a
     * hardcoded list including a kernel version nothing had checked, which is
     * exactly the kind of invented value the rest of this tree avoids. */
    terminal_draw(c, x, y, w, h, &self_id, backend_reason);
}

static void paint_monitor(Canvas *c, int x, int y, int w, int h) {
    /* Refresh on paint, so the numbers in the window are the numbers now
     * rather than the numbers when the window opened. */
    monitor_refresh(&monitor);
    monitor_draw(c, x, y, w, h, &monitor);
}

static void paint_calculator(Canvas *c, int x, int y, int w, int h) {
    calcui_draw(c, x, y, w, h, &calc, calc_hover, calc_armed);
}

static void paint_notes(Canvas *c, int x, int y, int w, int h) {
    /* Paper colour is deliberate here: Notes is the one app that is not meant
     * to look like glass, so the glass is confined to the header strip, which
     * merges into the sheet along its bottom edge. */
    ShapeGroup ng;
    sh_app_notes(&ng, x, y, w, h, 46);
    GlassOptics no = OPT_WIDGET;
    no.alpha = 0.42;
    no.tint = 0xFFF3C8;
    no.tint_alpha = 0.40;
    shell_glass_group(c, &ng, &no);

    cv_rect(c, x, y, w, h, 0xFFFDF2, 0.94);
    cv_rect(c, x, y, w, 46, 0xFFF6D2, 0.80);
    cv_hline(c, x, y + 46, w, 0xE8DCA8, 1.0);
    text(c, f_title, "Release notes", x + 22, y + 13, C_TEXT, 1.0);
    const char *body[] = {
        "Anything OS 0.3",
        "",
        "The desktop is now a native X11",
        "program. It composites its own",
        "framebuffer in software and draws",
        "with the CPU, so it works in a",
        "virtual machine with no GPU.",
        "",
        "Run it:    anything-desktop",
        "Log out:   press Escape twice",
    };
    int i;
    for (i = 0; i < (int)(sizeof(body) / sizeof(body[0])); i++)
        text(c, f_ui, body[i], x + 24, y + 66 + i * 24, C_TEXT, 0.92);
}

/*
 * Settings, as an app window. The "Liquid Glass" pane is the real editor: it
 * writes into the live GlassParams, so dragging a slider changes the desktop
 * behind it on the very next frame. There is no separate copy of the values
 * to fall out of sync.
 */
static void paint_settings(Canvas *c, int x, int y, int w, int h) {
    /* The glass editor occupies the window on its own; the general settings
     * list it used to show is gone rather than left as decoration next to a
     * panel that actually works. */
    /* gs_draw lays itself out from the screen size, and win_open positions the
     * frame from the same function, so content and frame cannot drift. */
    gs_draw(c, &gsui, SW, SH);
    (void)w; (void)h; (void)x; (void)y;
    return;
}


static void paint_app(Canvas *c, Win *w, int cx, int cy, int cw, int ch) {
    switch (w->app) {
        case 0: paint_files(c, cx, cy, cw, ch); break;
        case 1: paint_terminal(c, cx, cy, cw, ch); break;
        case 2: paint_notes(c, cx, cy, cw, ch); break;
        case 3: paint_settings(c, cx, cy, cw, ch); break;
        case 4: about_draw(c, cx, cy, cw, ch, &self_id, backend_reason); break;
        case 5: paint_monitor(c, cx, cy, cw, ch); break;
        case 6: paint_calculator(c, cx, cy, cw, ch); break;
        default: break;
    }
}

static void paint_window(Canvas *c, Win *w) {
    int x = w->x, y = w->y, ww = w->w, hh = w->h;
    int focused = (w->z == ztop);
    double r = 12;

    /* A real drop shadow: broad, soft, and offset downwards, so the window
     * reads as floating above the wallpaper rather than pasted onto it. */
    glass_shadow_draw(c, x, y + 10, ww, hh, r, focused ? 30 : 18,
                      focused ? 0.55 : 0.35);

    /* Window body. The material is applied to the whole window so the title
     * bar area picks up the wallpaper's colour, as a real vibrancy surface
     * does; the content is then painted opaque on top and clipped to the
     * rounded shape. */
    ShapeGroup body;
    sh_window(&body, x, y, ww, hh, TITLEBAR_H, r);
    GlassOptics wo = OPT_WINDOW;
    if (!focused) { wo.alpha = 0.62; }
    shell_glass_group(c, &body, &wo);

    if (focused) {
        cv_hline(c, x + 14, y, ww - 28, 0xFFFFFF, 0.50);
    }

    /* Content, clipped so a rounded corner never shows a square of content. */
    cv_push_clip(c, x, y + TITLEBAR_H, ww, hh - TITLEBAR_H, r);
    paint_app(c, w, x + 1, y + TITLEBAR_H, ww - 2, hh - TITLEBAR_H - 1);
    cv_pop_clip(c);

    /* Title bar: a second, lighter glass strip on top of the body. */
    cv_push_clip(c, x, y, ww, TITLEBAR_H + r, r);
    ShapeGroup tb;
    sh_clear(&tb);
    sh_add(&tb, x, y, ww, TITLEBAR_H + r, r);
    GlassOptics to = OPT_MENU;
    if (!focused) to.alpha = 0.55;
    shell_glass_group(c, &tb, &to);
    cv_rect(c, x, y + TITLEBAR_H - 1, ww, 1, 0x000000, focused ? 0.16 : 0.09);
    cv_pop_clip(c);
    cv_hline(c, x + 2, y + TITLEBAR_H, ww - 4, 0xFFFFFF, focused ? 0.35 : 0.18);

    /* Traffic lights, with the glyphs macOS shows when the window is active. */
    int ly = y + TITLEBAR_H / 2;
    cv_circle(c, x + 17, ly, 6.2, 0x000000, 0.10);
    cv_circle(c, x + 17, ly, 6.0, 0xFF5F57, 1.0);
    cv_circle(c, x + 38, ly, 6.2, 0x000000, 0.10);
    cv_circle(c, x + 38, ly, 6.0, 0xFEBC2E, 1.0);
    cv_circle(c, x + 59, ly, 6.2, 0x000000, 0.10);
    cv_circle(c, x + 59, ly, 6.0, 0x28C840, 1.0);
    /* a soft highlight arc on each */
    cv_circle(c, x + 16, ly - 1.6, 3.4, 0xFFFFFF, 0.22);
    cv_circle(c, x + 37, ly - 1.6, 3.4, 0xFFFFFF, 0.22);
    cv_circle(c, x + 58, ly - 1.6, 3.4, 0xFFFFFF, 0.22);

    if (focused) {
        cv_rect(c, x + 14, ly - 0.8, 6.2, 1.6, 0x8E1B14, 0.85);
        cv_rect(c, x + 35, ly - 0.8, 2.0, 5.4, 0x8A6000, 0.85);
        cv_rect(c, x + 34, ly - 0.8, 6.0, 1.6, 0x8A6000, 0.85);
        cv_rect(c, x + 55, ly - 0.8, 6.0, 1.6, 0x0C5A1F, 0.85);
    }

    text_center(c, f_ui, specs[w->app].title, x, ww, y + 8, 0x000000,
                focused ? 0.88 : 0.42);

    /* A hairline frame, brighter on the top edge for a bevel feel. */
    cv_round_rect(c, x, y, ww, hh, r, 0x000000, 0.0);
    {
        int a;
        for (a = 0; a < 360; a += 2) {
            double rad = a * M_PI / 180.0;
            int px = (int)(x + ww / 2.0 + cos(rad) * (ww / 2.0 - 0.6));
            int py = (int)(y + hh / 2.0 + sin(rad) * (hh / 2.0 - 0.6));
            cv_blend_px(c, px, py, 0x000000, 0.10);
        }
    }
}

/* --------------------------------------------------------------- compose */

/* Continuous demo driver, defined further down with the other demo code. */
static int  demo_on;
static void demo_lens_draw(Canvas *c);

static void compose(void) {
    paint_wallpaper(&cv);

    /* One blurred backdrop per frame, shared by every glass surface. Doing
     * this per-surface would cost a full-screen blur per window.
     *
     * The GPU backend needs the same snapshot: it uploads the canvas and blurs
     * it on the graphics processor. Both are prepared here, and the active one
     * is chosen by use_gpu, so every surface below refracts one consistent
     * backdrop regardless of which renderer is running. */
    if (use_gpu) {
        if (!gl_glass_frame_prepare(&cv, G_K_FROST)) {
            /* The GPU fell over between frames. Degrade to the CPU renderer
             * for this and every later frame rather than drawing nothing. */
            snprintf(backend_reason, sizeof backend_reason,
                     "CPU renderer (GPU frame failed: %.200s)",
                     gl_glass_status());
            use_gpu = 0;
        }
    }
    if (!use_gpu) glass_frame_prepare(&cv);

    /* The animated demo lens sits above the wallpaper and refracts it. */
    if (demo_on) demo_lens_draw(&cv);

    int z;
    for (z = 1; z <= ztop; z++) {
        int i;
        for (i = 0; i < MAX_WIN; i++)
            if (wins[i].used && wins[i].z == z) paint_window(&cv, &wins[i]);
    }
    paint_menubar(&cv);
    paint_dock(&cv);

    /* Shell surfaces, back to front: notifications sit under the control
     * centre, and Spotlight floats above both because it is modal-ish - it
     * takes typing and should never be hidden behind a panel. */
    notice_draw(&cv, &notices, SW, SH);
    if (cc.open) cc_draw(&cv, &cc, SW, SH);
    if (sp.open) spotlight_draw(&cv, &sp, SW, SH);

    /* The installer is a modal sheet: it draws above the shell because while
     * it is up, nothing else should look interactive. The scrim underneath
     * makes that legibility literal rather than implied. */
    if (installer_on) {
        cv_rect(&cv, 0, 0, SW, SH, C_BLACK, 0.28);
        ins_draw(&cv, &installer, SW, SH);
    }

    if (menu_open) {
        /* The system menu: a floating pane of glass, blurred against whatever
         * is behind it, with a strong specular rim. */
        int x = 10, y = MENUBAR_H + 6, w = 248, h = 172;
        glass_shadow_draw(&cv, x, y, w, h, 14, 20, 0.40);
        ShapeGroup panel;
        sh_menu(&panel, x, y, w, h, 24);
        GlassOptics mo = OPT_MENU;
        mo.alpha = 0.95;
        shell_glass_group(&cv, &panel, &mo);
        cv_hline(&cv, x + 20, y + 1, w - 40, 0xFFFFFF, 0.45);

        const char *items[] = { "About This System", "System Settings",
                                "-", "Lock Screen", "Restart", "Shut Down" };
        int i;
        for (i = 0; i < 6; i++) {
            int ry = y + 10 + i * 26;
            if (!strcmp(items[i], "-")) {
                cv_hline(&cv, x + 12, ry + 12, w - 24, 0x000000, 0.12);
                continue;
            }
            if (i == 0) cv_round_rect(&cv, x + 6, ry - 2, w - 12, 24, 6,
                                      0x0A84FF, 0.90);
            text(&cv, f_ui, items[i], x + 18, ry,
                 i == 0 ? 0xFFFFFF : 0x000000, 0.95);
        }
    }

    XPutImage(g_dpy, root, wgc, ximg, 0, 0, 0, 0, SW, SH);
    XFlush(g_dpy);

    /* Drop the frame's backdrop. A later frame must build a fresh one; reusing
     * this snapshot would show a stale wallpaper under moved windows. */
    glass_frame_release();
    gl_glass_frame_release();
}

/* ------------------------------------------------------------------- WMs */
static void win_open(int app) {
    int i, slot = -1;
    for (i = 0; i < MAX_WIN; i++) {
        if (wins[i].used && wins[i].app == app) { wins[i].z = ++ztop; return; }
        if (!wins[i].used && slot < 0) slot = i;
    }
    if (slot < 0) return;
    Win *w = &wins[slot];
    w->used = 1; w->app = app;
    w->w = specs[app].w; w->h = specs[app].h;

    /* Settings is a fixed editor panel, so its window takes the panel's own
     * geometry. If the two disagreed, the glass would draw outside its frame
     * and the sliders would not line up with their clicks. */
    if (app == 3) {
        double px, py, pw, ph;
        gs_rect(SW, SH, &px, &py, &pw, &ph);
        w->x = (int)px;
        w->y = (int)py - TITLEBAR_H;
        w->w = (int)pw;
        w->h = (int)ph + TITLEBAR_H;
        w->z = ++ztop;
        return;
    }
    if (w->w > SW - 60) w->w = SW - 60;
    if (w->h > SH - MENUBAR_H - DOCK_H - 30)
        w->h = SH - MENUBAR_H - DOCK_H - 30;
    int off = slot * 32;
    w->x = (SW - w->w) / 2 - 40 + off;
    w->y = MENUBAR_H + 34 + off;
    if (w->x < 20) w->x = 20;
    w->z = ++ztop;
}

/* ----------------------------------------------------- spotlight actions */
/*
 * Spotlight items are named by shell.c, which knows nothing about windows.
 * This maps an item index onto a real effect, so a search result does the
 * thing it says - it does not just close the overlay.
 */
static void spotlight_do(int item) {
    sp.open = 0;
    switch (item) {
    case 0: win_open(0); break;              /* Files                 */
    case 1: win_open(1); break;              /* Terminal              */
    case 2: win_open(2); break;              /* Notes                 */
    case 3: win_open(3); break;              /* Settings              */
    case 4: win_open(4); break;              /* About This System     */
    case 5: win_open(5); break;              /* System Monitor        */
    case 6: win_open(6); break;              /* Calculator            */
    case 7: cc.open = 1; break;              /* Control Centre        */
    case 8:                                   /* Lock Screen: hide all */
        { int i; for (i = 0; i < MAX_WIN; i++) wins[i].used = 0;
          menu_open = 0; cc.open = 0; }
        break;
    default: break;
    }
}

static Win *win_at(int x, int y) {
    int i, best = -1;
    for (i = 0; i < MAX_WIN; i++) {
        if (!wins[i].used) continue;
        if (x >= wins[i].x && x < wins[i].x + wins[i].w &&
            y >= wins[i].y && y < wins[i].y + wins[i].h) {
            if (best < 0 || wins[i].z > wins[best].z) best = i;
        }
    }
    return best < 0 ? NULL : &wins[best];
}

static int dock_hit(int mx, int my) {
    int dx, dy, dw, i;
    dock_metrics(&dx, &dy, &dw);
    for (i = 0; i < NAPP; i++) {
        int ix = dx + DOCK_PAD + i * (DOCK_ICON + DOCK_GAP);
        int iy = dy + (DOCK_H - DOCK_ICON) / 2;
        if (mx >= ix && mx < ix + DOCK_ICON &&
            my >= iy - 4 && my < iy + DOCK_ICON + 6) return i;
    }
    return -1;
}

/* ------------------------------------------------------------------ demo */
/*
 * A scripted tour, used when recording the desktop: it opens windows, moves the
 * pointer over the dock, opens the system menu, and drags a window - all through
 * the same code paths as real input, so the recording shows the real shell
 * responding rather than a set of pre-drawn stills.
 */
typedef struct { int at_ms; int kind; int a, b, c; } DemoStep;
enum { D_MOVE, D_OPEN, D_MENU, D_CLOSE, D_DRAG };

static DemoStep demo[] = {
    {  1200, D_OPEN, 2, 0, 0 },   /* Notes        */
    {  3400, D_MOVE, 0, 0, 0 },   /* pointer to dock */
    {  5200, D_OPEN, 3, 0, 0 },   /* Settings     */
    {  7600, D_MENU, 0, 0, 0 },   /* open the system menu */
    {  9600, D_MENU, 0, 0, 0 },   /* close it */
    { 10600, D_MOVE, 1, 0, 0 },
    { 11800, D_OPEN, 4, 0, 0 },   /* About        */
    { 15000, D_MOVE, 0, 0, 0 },
};
#define NDEMO ((int)(sizeof(demo) / sizeof(demo[0])))
static int demo_i = 0;

/*
 * Continuous demo: a glass lens that springs between anchor points and squashes
 * on impact. It exists so a recording shows the material doing what it is for -
 * refracting a moving backdrop, merging with a neighbour, settling - rather
 * than showing a static screenshot with only cursor movement.
 *
 * It drives the real renderer every frame (glass_surface_draw with OPT_WIDGET),
 * so if the optics break, this visibly breaks too. No fake animation.
 */
static double lens_x = 260, lens_y = 300;
static double lens_vx = 0, lens_vy = 0;
static double lens_squash = 0;

static void demo_lens_tick(double dt) {
    /* The target travels a figure-eight, so the lens is always in motion and
     * always accelerating. A spring chasing a moving target is what gives the
     * glass its weight: it lags, overshoots and settles, rather than sliding
     * at constant speed like a UI element on rails. */
    static double t = 0.0;
    t += dt;

    double cx = 800.0, cy = 480.0;
    double tx = cx + sin(t * 0.90) * 460.0;
    double ty = cy + sin(t * 1.80) * 230.0;

    const double k = 45.0, damp = 7.5;
    lens_vx += (tx - lens_x) * k * dt - lens_vx * damp * dt;
    lens_vy += (ty - lens_y) * k * dt - lens_vy * damp * dt;
    lens_x += lens_vx * dt;
    lens_y += lens_vy * dt;

    /* Squash proportional to how hard it is being pulled, which reads as the
     * body deforming under its own momentum. */
    double pull = sqrt(lens_vx * lens_vx + lens_vy * lens_vy) / 900.0;
    if (pull > 1.0) pull = 1.0;
    lens_squash += (pull - lens_squash) * (dt * 8.0 > 1.0 ? 1.0 : dt * 8.0);
}

/* Draw the animated lens. Two overlapping shapes, so the smooth-min merge is
 * visible as it moves - that is the "liquid" part of Liquid Glass. */
static void demo_lens_draw(Canvas *c) {
    double w = 200.0, h = 120.0;
    double sq = 1.0 - lens_squash * 0.18;
    Lens pair[2] = {
        { lens_x - w * 0.5, lens_y - h * 0.5, w * sq, h / sq, 26 },
        { lens_x - w * 0.12, lens_y - h * 0.12, w * 0.62, h * 0.62, 20 }
    };
    GlassOptics go = OPT_WIDGET;
    go.alpha = 0.90;
    glass_shadow_draw(c, lens_x - w * 0.5, lens_y - h * 0.5 + 8, w, h, 26, 24, 0.42);
    glass_surface_draw(c, pair, 2, &go);
}
static double demo_t0 = 0;

/* ---------------------------------------------------------------- startup */
static XftFont *open_font(const char *family, double px, int bold) {
    return gfx_font_open(g_dpy, family, px, bold);
}

static void demo_dock_pointer(int idx) {
    int dx, dy, dw;
    dock_metrics(&dx, &dy, &dw);
    int ix = dx + DOCK_PAD + idx * (DOCK_ICON + DOCK_GAP) + DOCK_ICON / 2;
    int iy = dy + DOCK_H / 2;
    XWarpPointer(g_dpy, None, root, 0, 0, 0, 0, ix, iy);
    hover = idx;
    XFlush(g_dpy);
}

int main(int argc, char **argv) {
    int i;
    const char *shot = NULL;
    int shot_now = 0;
    int shot_exit = 0;   /* --screenshot-and-exit: one frame, then stop   */
    int clean_start = 0; /* --clean: no default windows at startup        */
    const char *force_cpu = NULL;
    const char *record = NULL;
    int record_frames = 0;
    const char *ui = NULL;

    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--screenshot") && i + 1 < argc) {
            shot = argv[++i]; shot_now = 1;
            /* A capture tool wants one frame and an exit status, not a
             * desktop that stays resident. Without this a scripted run leaves
             * a live shell behind, and the next run draws on top of it -
             * which produces a screenshot that is two desktops at once. */
            if (i + 1 < argc && !strcmp(argv[i + 1], "--exit")) {
                shot_exit = 1;
                i++;
            }
        } else if (!strcmp(argv[i], "--demo")) {
            demo_on = 1;
        } else if (!strcmp(argv[i], "--record") && i + 2 < argc) {
            record = argv[++i];
            record_frames = atoi(argv[++i]);
        } else if (!strcmp(argv[i], "--clean")) {
            clean_start = 1;
        } else if (!strcmp(argv[i], "--ui") && i + 1 < argc) {
            ui = argv[++i];
        } else if (!strcmp(argv[i], "--renderer") && i + 1 < argc) {
            force_cpu = argv[++i];
        } else if (!strcmp(argv[i], "--help")) {
            printf("anything-desktop [--screenshot FILE] [--demo]\n");
            printf("                  [--record DIR FRAMES]\n");
            printf("                  [--renderer cpu|gpu|auto]\n");
            printf("\n");
            printf("  --renderer cpu   force the software renderer\n");
            printf("  --renderer gpu   require the OpenGL path (exit if unusable)\n");
            printf("  --renderer auto  try the GPU, fall back to the CPU (default)\n");
            printf("  --record DIR N   write N animation frames as PNGs to DIR\n");
            printf("  --ui cc|spotlight|notify|glass|install[|-confirm|-progress]\n");
            printf("                   open a shell surface for the first frame\n");
            return 0;
        }
    }

    g_dpy = XOpenDisplay(NULL);
    if (!g_dpy) { fprintf(stderr, "cannot open display\n"); return 1; }
    int scr = DefaultScreen(g_dpy);
    root = RootWindow(g_dpy, scr);
    SW = DisplayWidth(g_dpy, scr);
    SH = DisplayHeight(g_dpy, scr);

    if (!cv_init(&cv, SW, SH)) { fprintf(stderr, "out of memory\n"); return 1; }

    /* Pick the glass renderer before the first frame. On a laptop with a
     * working driver this is the GPU path; anywhere else it is the CPU path,
     * and the desktop looks identical either way because both evaluate the
     * same optical model from native/material.h. */
    if (force_cpu && !strcmp(force_cpu, "cpu")) setenv("ANYTHING_RENDERER", "cpu", 1);
    glass_backend_init(SW, SH);
    if (force_cpu && !strcmp(force_cpu, "gpu") && !use_gpu) {
        fprintf(stderr, "anything-desktop: GPU renderer requested but unavailable: %s\n",
                backend_reason);
        return 2;
    }
    printf("glass renderer: %s\n", backend_reason);
    fflush(stdout);

    f_ui      = open_font("DejaVu Sans", 13, 0);
    f_ui_small= open_font("DejaVu Sans", 11, 0);
    f_title   = open_font("DejaVu Sans", 15, 1);
    f_menu    = open_font("DejaVu Sans", 13, 0);
    f_big     = open_font("DejaVu Sans", 44, 0);
    f_clock   = f_menu;

    /* The XImage wraps our own buffer, so a blit is one memcpy per row. */
    ximg = XCreateImage(g_dpy, DefaultVisual(g_dpy, scr),
                        (unsigned)DefaultDepth(g_dpy, scr), ZPixmap, 0,
                        (char *)cv.px, SW, SH, 32, 0);
    if (!ximg) { fprintf(stderr, "XCreateImage failed\n"); return 1; }
    wgc = XCreateGC(g_dpy, root, 0, NULL);

    /* Initialise the shell surfaces before the first frame, and give the
     * notification stack something real to show: these come from actual
     * startup facts, not from pretending a service exists. */
    cc_init(&cc);
    spotlight_init(&sp);
    notice_init(&notices);
    gs_init(&gsui);
    ins_init(&installer);
    ins_scan_disks(&installer);
    /* Load any saved material before the first frame, so the desktop comes up
     * with the user's tuning rather than the shipped look. */
    glass_params_load();

    /* The OS basics. sys_identity() is read once because it cannot change
     * while the session runs; the monitor keeps its own CPU sampler so its
     * figure is an interval rather than the since-boot average. */
    sys_identity(&self_id);
    calc_init(&calc);
    monitor_init(&monitor);
    monitor_refresh(&monitor);

    notice_push(&notices, "Anything OS",
                use_gpu ? "GPU renderer active" : "CPU renderer active");
    notice_push(&notices, "Desktop ready",
                "Press Super+Space to search");

    /* The default desktop: a terminal and Files, so a fresh session is not an
     * empty screen. `--clean` skips this, which is what an app screenshot
     * wants - otherwise the app under inspection is drawn on top of two other
     * windows and the frame shows three applications at once. */
    if (!clean_start) {
        win_open(1);
        win_open(0);
        wins[0].x = SW / 2 + 30;
        wins[0].y = MENUBAR_H + 70;
    }

    /* Open a shell surface for inspection/recording. This sets the same state
     * the real input path sets - it is not a separate drawing mode, so what a
     * screenshot shows is what a click produces. */
    if (ui && !strcmp(ui, "cc")) cc.open = 1;
    if (ui && !strcmp(ui, "spotlight")) {
        sp.open = 1;
        snprintf(sp.query, sizeof sp.query, "%s", "s");
    }
    if (ui && !strcmp(ui, "glass")) win_open(3);

    /* The OS basics, openable from the command line so each can be rendered
     * and inspected on its own. This is what makes a screenshot of an app a
     * claim with evidence behind it rather than a mock-up. */
    if (ui && !strcmp(ui, "calc")) {
        win_open(6);
        /* Show a finished sum, so the display and the pending-operation line
         * are both visible in the inspection frame. */
        const char *k = "12.5+7.25=";
        for (; *k; k++) calc_key(&calc, *k);
    }
    if (ui && !strcmp(ui, "calc-error")) {
        win_open(6);
        const char *k = "8/0=";
        for (; *k; k++) calc_key(&calc, *k);
    }
    if (ui && !strcmp(ui, "monitor")) {
        win_open(5);
        /* Two samples, so the CPU figure is a real interval rather than the
         * since-boot average the first read can only report. */
        monitor_refresh(&monitor);
        struct timespec tv = { 0, 120 * 1000 * 1000 };
        nanosleep(&tv, NULL);
        monitor_refresh(&monitor);
    }
    if (ui && !strcmp(ui, "about")) win_open(4);
    if (ui && !strcmp(ui, "terminal")) win_open(1);
    if (ui && !strcmp(ui, "install")) { installer_on = 1; installer.page = INS_PAGE_DISK; }
    if (ui && !strcmp(ui, "install-welcome")) {
        installer_on = 1;
        installer.page = INS_PAGE_WELCOME;
    }
    if (ui && !strcmp(ui, "install-done")) {
        installer_on = 1;
        installer.page = INS_PAGE_DONE;
        snprintf(installer.result, sizeof installer.result,
                 "Anything OS was installed on /dev/nvme0n1.");
    }
    if (ui && !strcmp(ui, "install-failed")) {
        installer_on = 1;
        installer.failed_step = INS_STEP_COPY;
        snprintf(installer.error, sizeof installer.error,
                 "Could not unpack the system image.\n"
                 "unsquashfs: failed to read /run/anything/filesystem.squashfs\n"
                 "unsquashfs: No such file or directory");
        installer.page = INS_PAGE_FAILED;
    }
    if (ui && !strcmp(ui, "install-confirm")) {
        installer_on = 1;
        installer.page = INS_PAGE_CONFIRM;
    }
    if (ui && !strcmp(ui, "install-progress")) {
        installer_on = 1;
        installer.page = INS_PAGE_INSTALL;
        installer.step = INS_STEP_COPY;
        installer.progress = 0.45;
        snprintf(installer.status, sizeof installer.status,
                 "Unpacking the system image...");
    }
    if (ui && !strcmp(ui, "notify")) {
        notice_push(&notices, "Files", "3 items copied to Desktop");
        notice_push(&notices, "Battery", "82% - about 4 hours left");
        /* A banner is pushed with age 0 and fades in over 220 ms, so the very
         * first frame draws it at zero opacity. Advance past the fade before
         * the inspection frame, otherwise the capture shows an empty corner
         * and it looks as though notifications do not work. */
        notice_tick(&notices, 0.40);
    }

    XSelectInput(g_dpy, root, ExposureMask | ButtonPressMask |
                 ButtonReleaseMask | PointerMotionMask | KeyPressMask |
                 StructureNotifyMask);
    XMapWindow(g_dpy, root);
    compose();

    if (shot_now) {
        /* Report the layout that was actually composed. A screenshot is only
         * evidence if the geometry in it is knowable; this lets a test probe
         * the exact rectangle a window occupies instead of inferring it from
         * pixel transitions in a busy frame. */
        int wi;
        for (wi = 0; wi < MAX_WIN; wi++)
            if (wins[wi].used)
                printf("window %d app=%d x=%d y=%d w=%d h=%d z=%d\n",
                       wi, wins[wi].app, wins[wi].x, wins[wi].y,
                       wins[wi].w, wins[wi].h, wins[wi].z);
        int wrote = cv_write_png(&cv, shot);
        if (wrote) printf("wrote %s\n", shot);
        if (shot_exit) {
            XCloseDisplay(g_dpy);
            cv_free(&cv);
            return wrote ? 0 : 1;
        }
    }

    /* ---------------------------------------------------------- recording --
     * Render the animation deterministically instead of trying to screen-grab
     * a live window.
     *
     * A frame of this desktop costs about a second on a software GL stack,
     * while a screen recorder samples by wall-clock time. The two rates have
     * nothing to do with each other, so a live capture of an animated frame
     * budget yields long runs of identical frames - which is exactly what the
     * first recording showed. Here the clock is the frame counter: each frame
     * advances the simulation by a fixed step, the real renderer draws it, and
     * the canvas is written out. The result is the actual pipeline, at a
     * guaranteed frame interval, with no duplication.
     */
    if (record && record_frames > 0) {
        /* The recording is about the animated material, so the demo lens must
         * be part of the frame; without this the recorder writes the same
         * static desktop N times. */
        demo_on = 1;
        mkdir(record, 0755);
        int f;
        for (f = 0; f < record_frames; f++) {
            demo_lens_tick(1.0 / 30.0);
            compose();
            char path[512];
            snprintf(path, sizeof path, "%s/frame-%04d.png", record, f);
            if (!cv_write_png(&cv, path)) {
                fprintf(stderr, "record: failed writing %s\n", path);
                return 1;
            }
            if ((f % 20) == 0) {
                printf("record: frame %d/%d lens=(%.0f,%.0f)\n",
                       f, record_frames, lens_x, lens_y);
                fflush(stdout);
            }
        }
        printf("record: %d frames written to %s\n", record_frames, record);
        return 0;
    }

    struct timespec t_start;
    clock_gettime(CLOCK_MONOTONIC, &t_start);
    demo_t0 = t_start.tv_sec + t_start.tv_nsec / 1e9;

    XEvent e;
    for (;;) {
        /* The demo runs on a timer; XPending keeps the loop responsive while
         * nothing is happening on the display. */
        if (demo_on) {
            struct timespec now;
            clock_gettime(CLOCK_MONOTONIC, &now);
            double el = (now.tv_sec + now.tv_nsec / 1e9) - demo_t0;

            /* Advance the spring on wall-clock time, so the animation is the
             * same speed whatever the frame rate. */
            static double last_el = -1;
            if (last_el < 0) last_el = el;
            double dt = el - last_el;
            last_el = el;
            /* Clamp rather than skip. A frame here can take well over a
             * quarter second on a software GL stack, and the original guard
             * dropped every such frame - which meant the animation never
             * advanced at all on exactly the machines that need it. A cap
             * keeps the motion stable when a frame is slow; dropping the
             * frame stops the demo dead. */
            if (dt > 0.05) dt = 0.05;
            demo_lens_tick(dt);
            compose();
            while (demo_i < NDEMO && el * 1000.0 >= demo[demo_i].at_ms) {
                DemoStep *d = &demo[demo_i++];
                if (d->kind == D_OPEN) win_open(d->a);
                else if (d->kind == D_MOVE) demo_dock_pointer(d->a);
                else if (d->kind == D_MENU) menu_open = !menu_open;
                else if (d->kind == D_CLOSE) wins[d->a].used = 0;
                compose();
            }
        }
        if (!XPending(g_dpy)) {
            /* Idle tick. Notifications fade in and expire on their own, so
             * the stack must advance even with no input - otherwise a banner
             * would sit on screen until the pointer happened to move. */
            /* Cap at 30 Hz. A full recompose is a whole-frame blur plus
             * every glass surface, so running this at the 60 Hz the loop
             * wakes at would burn the CPU for no visible gain. */
            struct timespec now;
            clock_gettime(CLOCK_MONOTONIC, &now);
            double el = now.tv_sec + now.tv_nsec / 1e9;
            static double last_tick = 0;
            if (last_tick == 0) {
                last_tick = el;
            } else if (el - last_tick >= 1.0 / 30.0) {
                double dt = el - last_tick;
                last_tick = el;
                int before = notices.n;
                if (before > 0) {
                    notice_tick(&notices, dt);
                    /* Only redraw while a banner is fading in or out; a stack
                     * sitting at full opacity does not need repainting. */
                    compose();
                }
            }
            usleep(16000);
            continue;
        }
        XNextEvent(g_dpy, &e);
        switch (e.type) {
        case Expose:
            if (e.xexpose.count == 0) compose();
            break;
        case ButtonPress: {
            int mx = e.xbutton.x, my = e.xbutton.y;

            /* Scroll wheel. X reports the wheel as buttons 4 and 5; they are
             * not press events in any other sense, so they are handled here
             * and never reach the click logic - otherwise a scroll over the
             * Settings sheet would count as a click on whatever row it
             * happened to be over. */
            if (e.xbutton.button == Button4 || e.xbutton.button == Button5) {
                int dir = (e.xbutton.button == Button4) ? -1 : 1;
                double gx, gy, gw, gh;
                gs_rect(SW, SH, &gx, &gy, &gw, &gh);
                if (mx >= gx && mx <= gx + gw && my >= gy && my <= gy + gh) {
                    if (gs_scroll(&gsui, SH, dir * 2)) compose();
                }
                break;
            }

            /* The installer is modal, so it gets the press before anything
             * else and swallows it even when the click lands outside the
             * sheet. A dialog that lets you reach the desktop behind it is a
             * dialog you can accidentally leave half-finished. */
            if (installer_on) {
                ins_click(&installer, SW, SH, mx, my);
                compose();
                break;
            }

            /* Order matters: the topmost surface gets first refusal. Spotlight
             * is above the Control Centre, which is above the windows. */
            if (sp.open) {
                int r = spotlight_hit(&sp, SW, SH, mx, my);
                if (r >= 0) {
                    spotlight_do(r);
                    compose();
                    break;
                }
                double sx, sy, sw2, sh2;
                spotlight_rect(SW, SH, &sx, &sy, &sw2, &sh2);
                if (mx >= sx && mx <= sx + sw2 && my >= sy && my <= sy + sh2) {
                    compose();   /* click inside the field: keep it open */
                    break;
                }
                /* Clicking away dismisses it, which is what every search
                 * overlay on any desktop does. */
                sp.open = 0;
                compose();
                break;
            }

            if (cc.open) {
                int t = cc_hit(&cc, SW, SH, mx, my);
                if (t >= 0) {
                    switch (t) {
                    case CC_TILE_WIFI:
                    case CC_TILE_BT:
                    case CC_TILE_NIGHT:
                        cc.on[t] = !cc.on[t];
                        break;
                    case CC_TILE_SOUND:
                    case CC_TILE_DISPLAY: {
                        /* Drag on the fader sets the level; a click jumps to
                         * the clicked value. Both use the same geometry the
                         * slider is drawn with. */
                        double px, py, pw, ph;
                        cc_rect(SW, SH, &px, &py, &pw, &ph);
                        double pad = 12, gap = 10;
                        double tw = (pw - pad * 2 - gap * (CC_COLS - 1)) / CC_COLS;
                        double th = (ph - pad * 2 - gap * (CC_ROWS - 1)) / CC_ROWS;
                        int col = t % CC_COLS, row = t / CC_COLS;
                        double txx = px + pad + col * (tw + gap);
                        /* y origin of the row, needed for the slider band */
                        double tyy = py + pad + row * (th + gap); (void)tyy;
                        double sx0 = txx + 26, swid = tw - 44;
                        double v = (mx - sx0) / swid;
                        if (v < 0) v = 0;
                        if (v > 1) v = 1;
                        if (t == CC_TILE_SOUND) cc.volume = v;
                        else                    cc.bright = v;
                        break;
                    }
                    default: break;   /* the Controls tile is a summary */
                    }
                    compose();
                    break;
                }
                double px, py, pw, ph;
                cc_rect(SW, SH, &px, &py, &pw, &ph);
                if (mx >= px && mx <= px + pw && my >= py && my <= py + ph) {
                    compose();
                    break;
                }
                cc.open = 0;
                compose();
                break;
            }

            /* The glass editor takes the press if the pointer is inside it.
             * This is checked before normal window handling so dragging a
             * slider never turns into dragging the window. */
            {
                int f = gs_hit(&gsui, SW, SH, mx, my);
                if (f >= 0) {
                    gsui.dragging = f;
                    gsui.hover = f;
                    if (gs_drag(&gsui, SW, SH, mx, my)) compose();
                    break;
                }
            }

            if (my < MENUBAR_H) {
                int hitm = menubar_hit(SW, menubar_clock_width(), mx, my);
                if (hitm == MB_CONTROL_CENTRE) {
                    cc.open = !cc.open;
                    menu_open = 0;
                } else if (hitm == MB_SPOTLIGHT) {
                    sp.open = !sp.open;
                    sp.query[0] = 0;
                    sp.selected = 0;
                    menu_open = 0;
                } else if (mx < 120) {
                    menu_open = !menu_open;
                } else {
                    menu_open = 0;
                }
                compose();
                break;
            }
            if (menu_open) { menu_open = 0; }

            /* Calculator keys. Checked before the generic window logic, and
             * before the title-bar drag, so pressing a key can never start
             * moving the window. The hit-test walks the same table the
             * painter does, through the same rect function. */
            {
                Win *cw = win_at(mx, my);
                if (cw && cw->app == 6) {
                    double px, py, pw, ph;
                    calcui_pad_rect(cw->x + 1, cw->y + TITLEBAR_H,
                                    cw->w - 2, cw->h - TITLEBAR_H - 1,
                                    &px, &py, &pw, &ph);
                    int k = calc_key_at(px, py, pw, ph, mx, my);
                    if (k >= 0) {
                        calc_armed = k;
                        calc_key(&calc, calc_keypad()[k].key);
                        compose();
                        break;
                    }
                }
            }

            int d = dock_hit(mx, my);
            if (d >= 0) { win_open(d); compose(); break; }
            Win *w = win_at(mx, my);
            if (w) {
                w->z = ++ztop;
                if (my < w->y + TITLEBAR_H) {
                    if (mx < w->x + 24) w->used = 0;
                    else { w->dragging = 1; w->dx = mx - w->x; w->dy = my - w->y; }
                }
            }
            compose();
            break;
        }
        case ButtonRelease: {
            for (i = 0; i < MAX_WIN; i++) wins[i].dragging = 0;
            if (calc_armed >= 0) { calc_armed = -1; compose(); }
            if (gsui.dragging >= 0) {
                /* Persist once, on release, not on every motion event: the
                 * file is only meant to change when the value settles. */
                gsui.dragging = -1;
                glass_params_save();
            }
            compose();
            break;
        }
        case MotionNotify: {
            if (installer_on) {
                if (ins_hover(&installer, SW, SH, e.xmotion.x, e.xmotion.y))
                    compose();
                break;
            }
            if (gsui.dragging >= 0) {
                if (gs_drag(&gsui, SW, SH, e.xmotion.x, e.xmotion.y))
                    compose();
                break;
            }
            int moved = 0;
            for (i = 0; i < MAX_WIN; i++)
                if (wins[i].dragging) {
                    wins[i].x = e.xmotion.x - wins[i].dx;
                    wins[i].y = e.xmotion.y - wins[i].dy;
                    if (wins[i].y < MENUBAR_H) wins[i].y = MENUBAR_H;
                    moved = 1;
                }
            /* A calculator key highlights under the pointer, from the same
             * table as its click target. */
            {
                int nhover = -1;
                Win *hw = win_at(e.xmotion.x, e.xmotion.y);
                if (hw && hw->app == 6) {
                    double px, py, pw, ph;
                    calcui_pad_rect(hw->x + 1, hw->y + TITLEBAR_H,
                                    hw->w - 2, hw->h - TITLEBAR_H - 1,
                                    &px, &py, &pw, &ph);
                    nhover = calc_key_at(px, py, pw, ph,
                                         e.xmotion.x, e.xmotion.y);
                }
                static int last_calc_hover = -1;
                if (nhover != last_calc_hover) {
                    last_calc_hover = nhover;
                    calc_hover = nhover;
                    compose();
                }
            }

            int nh = dock_hit(e.xmotion.x, e.xmotion.y);
            int ncc = cc.open ? cc_hit(&cc, SW, SH, e.xmotion.x, e.xmotion.y) : -1;

            /* Hovering a Spotlight row selects it, so the pointer and the
             * arrow keys address the same thing. The row index is resolved
             * through the same filter the painter uses. */
            int nsel = sp.selected;
            int nsp = sp.open ? spotlight_hit(&sp, SW, SH,
                                              e.xmotion.x, e.xmotion.y) : -1;
            if (nsp >= 0) {
                int match[16];
                int nm = spotlight_match_count(&sp, match);
                int r;
                for (r = 0; r < nm; r++)
                    if (match[r] == nsp) { nsel = r; break; }
            }

            int ngs = gs_hit(&gsui, SW, SH, e.xmotion.x, e.xmotion.y);
            if (nh != hover || moved || ncc != cc.hover || nsel != sp.selected ||
                ngs != gsui.hover) {
                hover = nh;
                cc.hover = ncc;
                sp.selected = nsel;
                gsui.hover = ngs;
                compose();
            }
            break;
        }
        case KeyPress: {
            KeySym ks = XLookupKeysym(&e.xkey, 0);
            unsigned kmod = e.xkey.state;

            /* Super+Space toggles Spotlight, the same gesture the rest of the
             * world uses. Handled before anything else so it works from any
             * state, including while typing into a field. */
            if (installer_on) {
                /* The installer owns the keyboard while it is up: typing the
                 * confirmation word must not be intercepted as a shortcut. */
                char buf[8];
                int n = XLookupString(&e.xkey, buf, sizeof buf, NULL, NULL);
                ins_key(&installer, ks, n > 0 ? buf : NULL, n);
                compose();
                break;
            }

            if ((kmod & Mod4Mask) && (ks == XK_space || ks == XK_F1)) {
                sp.open = !sp.open;
                sp.query[0] = 0;
                sp.selected = 0;
                cc.open = 0;
                compose();
                break;
            }

            if (sp.open) {
                if (ks == XK_Escape) {
                    sp.open = 0;
                    compose();
                    break;
                }
                if (ks == XK_Return || ks == XK_KP_Enter) {
                    int it = spotlight_selected_item(&sp);
                    if (it >= 0) spotlight_do(it);
                    compose();
                    break;
                }
                if (ks == XK_Up) {
                    sp.selected = sp.selected > 0 ? sp.selected - 1 : 0;
                    compose();
                    break;
                }
                if (ks == XK_Down) {
                    int match[16];
                    int nm = spotlight_match_count(&sp, match);
                    if (sp.selected + 1 < nm) sp.selected++;
                    compose();
                    break;
                }
                if (ks == XK_BackSpace) {
                    size_t ql = strlen(sp.query);
                    if (ql > 0) { sp.query[ql - 1] = 0; sp.selected = 0; }
                    compose();
                    break;
                }
                /* Printable characters type into the field. XLookupString is
                 * the correct call here: it applies the keyboard map and any
                 * compose state, so non-US layouts produce what the user
                 * actually pressed rather than raw keycodes. */
                {
                    char buf[16];
                    KeySym sym;
                    int n = XLookupString(&e.xkey, buf, sizeof buf, &sym, NULL);
                    if (n > 0 && buf[0] >= 32 && buf[0] < 127) {
                        size_t ql = strlen(sp.query);
                        if (ql + 1 < sizeof sp.query) {
                            sp.query[ql] = buf[0];
                            sp.query[ql + 1] = 0;
                            sp.selected = 0;
                        }
                        compose();
                    }
                }
                break;
            }

            /* The calculator takes the keyboard when it is the front window.
             * A calculator you have to click one key at a time is not usable,
             * and the engine already speaks plain characters, so the mapping
             * from key to engine is the character itself. */
            {
                Win *fw = NULL;
                for (i = 0; i < MAX_WIN; i++)
                    if (wins[i].used && wins[i].z == ztop) fw = &wins[i];
                if (fw && fw->app == 6) {
                    char k = 0;
                    if (ks >= XK_0 && ks <= XK_9) k = (char)('0' + (ks - XK_0));
                    else if (ks >= XK_KP_0 && ks <= XK_KP_9)
                        k = (char)('0' + (ks - XK_KP_0));
                    else if (ks == XK_plus || ks == XK_KP_Add) k = '+';
                    else if (ks == XK_minus || ks == XK_KP_Subtract) k = '-';
                    else if (ks == XK_asterisk || ks == XK_KP_Multiply) k = '*';
                    else if (ks == XK_slash || ks == XK_KP_Divide) k = '/';
                    else if (ks == XK_period || ks == XK_KP_Decimal) k = '.';
                    else if (ks == XK_Return || ks == XK_KP_Enter ||
                             ks == XK_equal) k = '=';
                    else if (ks == XK_percent) k = '%';
                    else if (ks == XK_BackSpace) k = 'B';
                    else if (ks == XK_Delete || ks == XK_Escape) k = 'C';
                    if (k) {
                        calc_key(&calc, k);
                        compose();
                        break;
                    }
                }
            }

            if (ks == XK_Escape) {
                int closed = 0;
                for (i = 0; i < MAX_WIN; i++)
                    if (wins[i].used && wins[i].z == ztop) {
                        wins[i].used = 0; closed = 1; break;
                    }
                if (!closed) { XCloseDisplay(g_dpy); return 0; }
                compose();
            }
            break;
        }
        }
        boot_frames++;
    }
    (void)dummy;
    return 0;
}
