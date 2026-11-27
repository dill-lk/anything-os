/*
 * Text rendering for the software canvas.
 *
 * Xft can draw straight into an X window, but here everything is composited in
 * our own buffer first, so each string is drawn into a small 1-bit X pixmap,
 * read back, and blended into the canvas. Results are cached by (font, text,
 * colour) because a desktop redraws the same labels constantly.
 */
#include "gfx.h"
#include "text.h"
#include <X11/Xlib.h>
#include <X11/Xft/Xft.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern Display *g_dpy;
extern Pixmap g_mask_pixmap;

/* A rasterised string. */
typedef struct CacheEnt {
    struct CacheEnt *next;
    char key[160];
    int w, h, baseline;
    unsigned char *cov;   /* coverage, w*h */
} CacheEnt;

static CacheEnt *cache;

static CacheEnt *rasterise(XftFont *font, const char *text) {
    XGlyphInfo ext;
    XftTextExtentsUtf8(g_dpy, font, (const FcChar8 *)text,
                       (int)strlen(text), &ext);
    int w = ext.xOff, h = font->ascent + font->descent;
    if (w <= 0 || h <= 0) {
        CacheEnt *e = calloc(1, sizeof *e);
        e->w = e->h = 0;
        return e;
    }

    /*
     * Rasterise into an 8-bit alpha surface, not a 1-bit bitmap.
     *
     * A 1-bit mask records coverage as either 0 or 255, so every glyph edge is
     * a hard on/off step: no antialiasing, no subpixel weight, and small text
     * in particular reads as harsh and noisy. Xft's whole point is that it
     * produces a grey coverage ramp, so the mask has to be deep enough to keep
     * it. Depth 8 gives the real ramp.
     */
    Pixmap pm = XCreatePixmap(g_dpy, DefaultRootWindow(g_dpy), w, h, 8);
    GC gc = XCreateGC(g_dpy, pm, 0, NULL);
    XSetForeground(g_dpy, gc, 0);
    XFillRectangle(g_dpy, pm, gc, 0, 0, w, h);

    XftDraw *d = XftDrawCreateAlpha(g_dpy, pm, 8);
    if (!d) {
        /* No alpha surface available (unusual). Fall back to the 1-bit path
         * rather than drawing nothing, and say so once at startup. */
        static int warned;
        if (!warned) { fprintf(stderr, "text: no alpha draw, using 1-bit mask\n"); warned = 1; }
        XFreeGC(g_dpy, gc);
        XFreePixmap(g_dpy, pm);
        pm = XCreatePixmap(g_dpy, DefaultRootWindow(g_dpy), w, h, 1);
        gc = XCreateGC(g_dpy, pm, 0, NULL);
        XSetForeground(g_dpy, gc, 0);
        XFillRectangle(g_dpy, pm, gc, 0, 0, w, h);
        XSetForeground(g_dpy, gc, 1);
        d = XftDrawCreateBitmap(g_dpy, pm);
    }

    XftColor col;
    XRenderColor rc = { 0xffff, 0xffff, 0xffff, 0xffff };
    XftColorAllocValue(g_dpy, DefaultVisual(g_dpy, DefaultScreen(g_dpy)),
                       DefaultColormap(g_dpy, DefaultScreen(g_dpy)), &rc, &col);
    XftDrawStringUtf8(d, &col, font, 0, font->ascent,
                      (const FcChar8 *)text, (int)strlen(text));
    XftColorFree(g_dpy, DefaultVisual(g_dpy, DefaultScreen(g_dpy)),
                 DefaultColormap(g_dpy, DefaultScreen(g_dpy)), &col);
    XftDrawDestroy(d);
    XFreeGC(g_dpy, gc);

    CacheEnt *e = calloc(1, sizeof *e);
    e->w = w; e->h = h; e->baseline = font->ascent;
    e->cov = malloc((size_t)w * h);

    XImage *img = XGetImage(g_dpy, pm, 0, 0, w, h, AllPlanes, ZPixmap);
    if (img) {
        int x, y;
        for (y = 0; y < h; y++)
            for (x = 0; x < w; x++) {
                /* On an 8-bit surface the pixel value *is* the coverage. On
                 * the 1-bit fallback it is 0 or 1, so scale it. */
                unsigned long p = XGetPixel(img, x, y);
                e->cov[(size_t)y * w + x] =
                    (unsigned char)(img->depth >= 8 ? (p & 0xFF)
                                                    : (p ? 255 : 0));
            }
        XDestroyImage(img);
    } else {
        memset(e->cov, 0, (size_t)w * h);
    }
    XFreePixmap(g_dpy, pm);
    return e;
}

static CacheEnt *lookup(XftFont *font, const char *text) {
    char key[160];
    snprintf(key, sizeof key, "%p|%s", (void *)font, text);
    CacheEnt *e;
    for (e = cache; e; e = e->next)
        if (!strcmp(e->key, key)) return e;
    e = rasterise(font, text);
    snprintf(e->key, sizeof e->key, "%s", key);
    e->next = cache;
    cache = e;
    return e;
}

/* Put text with the given top-left corner. */
void gfx_text_topleft(Canvas *c, XftFont *font, const char *text,
                      int x, int y, uint32_t rgb, double alpha) {
    CacheEnt *e = lookup(font, text);
    if (!e || e->w <= 0) return;
    int r = (rgb >> 16) & 0xFF, g = (rgb >> 8) & 0xFF, b = rgb & 0xFF;
    int iy, ix;
    for (iy = 0; iy < e->h; iy++)
        for (ix = 0; ix < e->w; ix++) {
            unsigned char cov = e->cov[(size_t)iy * e->w + ix];
            if (!cov) continue;
            uint32_t *d = NULL;
            int dx = x + ix, dy = y + iy;
            if (dx < 0 || dy < 0 || dx >= c->w || dy >= c->h) continue;
            d = &c->px[(size_t)dy * c->w + dx];
            double a = (cov / 255.0) * alpha;
            int dr = (*d >> 16) & 0xFF, dg = (*d >> 8) & 0xFF, db = *d & 0xFF;
            int nr = (int)(r * a + dr * (1 - a) + 0.5);
            int ng = (int)(g * a + dg * (1 - a) + 0.5);
            int nb = (int)(b * a + db * (1 - a) + 0.5);
            *d = 0xFF000000u | ((uint32_t)nr << 16) | ((uint32_t)ng << 8) | (uint32_t)nb;
        }
}

int gfx_text_width(XftFont *font, const char *text) {
    XGlyphInfo ext;
    XftTextExtentsUtf8(g_dpy, font, (const FcChar8 *)text,
                       (int)strlen(text), &ext);
    return ext.xOff;
}

/* Open a font by family/size with a guaranteed fallback.
 *
 * The image ships DejaVu; if a preferred family is absent this still returns
 * a usable font instead of NULL, so a missing font degrades the look rather
 * than crashing the desktop. */
XftFont *gfx_font_open(Display *dpy, const char *family, double px, int bold) {
    char pat[256];
    snprintf(pat, sizeof pat,
             "%s:pixelsize=%.0f:weight=%s:antialias=true:hinting=slight:rgba=none",
             family, px, bold ? "bold" : "medium");
    XftFont *f = XftFontOpenName(dpy, DefaultScreen(dpy), pat);
    if (!f) f = XftFontOpenName(dpy, DefaultScreen(dpy), "sans:pixelsize=13");
    return f;
}
