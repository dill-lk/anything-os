/*
 * Software renderer implementation. See gfx.h.
 */
#include "gfx.h"
#include <X11/Xlib.h>
#include <X11/Xft/Xft.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

int cv_init(Canvas *c, int w, int h) {
    c->w = w; c->h = h;
    c->px = calloc((size_t)w * h, sizeof(uint32_t));
    return c->px != NULL;
}

void cv_free(Canvas *c) { free(c->px); c->px = NULL; }

static inline uint32_t pack(int r, int g, int b) {
    if (r < 0) r = 0;
    if (r > 255) r = 255;
    if (g < 0) g = 0;
    if (g > 255) g = 255;
    if (b < 0) b = 0;
    if (b > 255) b = 255;
    return 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

double cv_clip_alpha(int px, int py);

void cv_blend_px(Canvas *c, int x, int y, uint32_t rgb, double a) {
    if (x < 0 || y < 0 || x >= c->w || y >= c->h) return;
    if (a <= 0.0) return;
    if (a > 1.0) a = 1.0;
    /* Any active clip attenuates coverage, so every primitive - including
     * text and gradients - respects rounded window corners. */
    a *= cv_clip_alpha(x, y);
    if (a <= 0.0) return;
    uint32_t *d = &c->px[(size_t)y * c->w + x];
    int dr = (*d >> 16) & 0xFF, dg = (*d >> 8) & 0xFF, db = *d & 0xFF;
    int sr = (rgb >> 16) & 0xFF, sg = (rgb >> 8) & 0xFF, sb = rgb & 0xFF;
    int r = (int)(sr * a + dr * (1.0 - a) + 0.5);
    int g = (int)(sg * a + dg * (1.0 - a) + 0.5);
    int b = (int)(sb * a + db * (1.0 - a) + 0.5);
    *d = pack(r, g, b);
}

void cv_clear(Canvas *c, uint32_t argb) {
    size_t n = (size_t)c->w * c->h, i;
    for (i = 0; i < n; i++) c->px[i] = argb;
}

/* Signed distance to a rounded rectangle; negative inside. */
static double rrect_sdf(double px, double py, double cx, double cy,
                        double hw, double hh, double r) {
    double qx = fabs(px - cx) - (hw - r);
    double qy = fabs(py - cy) - (hh - r);
    double ax = qx > 0 ? qx : 0, ay = qy > 0 ? qy : 0;
    /* Only the outside term contributes when the point is beyond an edge; the
     * inside term must be clamped to zero. Without that clamp the two terms
     * add on the interior as well, which shifts the zero contour inward by r/2
     * and draws every rounded rect too small. */
    double inside = (qx > qy ? qx : qy);
    if (inside > 0) inside = 0;
    return sqrt(ax * ax + ay * ay) + inside - r;
}

void cv_round_rect(Canvas *c, double x, double y, double w, double h,
                   double r, uint32_t rgb, double alpha) {
    if (w <= 0 || h <= 0) return;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    double cx = x + w / 2, cy = y + h / 2, hw = w / 2, hh = h / 2;
    int x0 = (int)floor(x) - 1, x1 = (int)ceil(x + w) + 1;
    int y0 = (int)floor(y) - 1, y1 = (int)ceil(y + h) + 1;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > c->w) x1 = c->w;
    if (y1 > c->h) y1 = c->h;
    int py, px;
    for (py = y0; py < y1; py++) {
        for (px = x0; px < x1; px++) {
            double d = rrect_sdf(px + 0.5, py + 0.5, cx, cy, hw, hh, r);
            /* 1px-wide coverage ramp at the edge */
            double cov = 0.5 - d;
            if (cov <= 0) continue;
            if (cov > 1) cov = 1;
            cv_blend_px(c, px, py, rgb, cov * alpha);
        }
    }
}

void cv_rect(Canvas *c, double x, double y, double w, double h,
             uint32_t rgb, double alpha) {
    cv_round_rect(c, x, y, w, h, 0, rgb, alpha);
}

void cv_circle(Canvas *c, double cx, double cy, double r,
               uint32_t rgb, double alpha) {
    int x0 = (int)floor(cx - r) - 1, x1 = (int)ceil(cx + r) + 1;
    int y0 = (int)floor(cy - r) - 1, y1 = (int)ceil(cy + r) + 1;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > c->w) x1 = c->w;
    if (y1 > c->h) y1 = c->h;
    int py, px;
    for (py = y0; py < y1; py++)
        for (px = x0; px < x1; px++) {
            double dx = px + 0.5 - cx, dy = py + 0.5 - cy;
            double d = sqrt(dx * dx + dy * dy) - r;
            double cov = 0.5 - d;
            if (cov <= 0) continue;
            if (cov > 1) cov = 1;
            cv_blend_px(c, px, py, rgb, cov * alpha);
        }
}

void cv_gradient(Canvas *c, int x, int y, int w, int h,
                 uint32_t top, uint32_t bot) {
    int i;
    if (h <= 0) return;
    for (i = 0; i < h; i++) {
        double t = (double)i / (h - 1 > 0 ? h - 1 : 1);
        int r = (int)(((top >> 16) & 0xFF) * (1 - t) + ((bot >> 16) & 0xFF) * t);
        int g = (int)(((top >> 8) & 0xFF) * (1 - t) + ((bot >> 8) & 0xFF) * t);
        int b = (int)((top & 0xFF) * (1 - t) + (bot & 0xFF) * t);
        uint32_t col = pack(r, g, b);
        int px;
        int py = y + i;
        if (py < 0 || py >= c->h) continue;
        for (px = x; px < x + w; px++)
            if (px >= 0 && px < c->w) c->px[(size_t)py * c->w + px] = 0xFF000000u | (col & 0xFFFFFF);
    }
}

void cv_round_rect_ya(Canvas *c, double x, double y, double w, double h,
                      double r, uint32_t rgb, double a_top, double a_bot) {
    if (w <= 0 || h <= 0) return;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    double cx = x + w / 2, cy = y + h / 2, hw = w / 2, hh = h / 2;
    int x0 = (int)floor(x) - 1, x1 = (int)ceil(x + w) + 1;
    int y0 = (int)floor(y) - 1, y1 = (int)ceil(y + h) + 1;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > c->w) x1 = c->w;
    if (y1 > c->h) y1 = c->h;
    int py, px;
    for (py = y0; py < y1; py++) {
        double t = (py + 0.5 - y) / h;
        if (t < 0) t = 0;
        if (t > 1) t = 1;
        double a = a_top + (a_bot - a_top) * t;
        if (a <= 0.0005) continue;
        for (px = x0; px < x1; px++) {
            double d = rrect_sdf(px + 0.5, py + 0.5, cx, cy, hw, hh, r);
            double cov = 0.5 - d;
            if (cov <= 0) continue;
            if (cov > 1) cov = 1;
            cv_blend_px(c, px, py, rgb, cov * a);
        }
    }
}

void cv_rrect_stroke(Canvas *c, double x, double y, double w, double h,
                     double r, double thickness, uint32_t rgb, double alpha) {
    if (w <= 0 || h <= 0) return;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    double cx = x + w / 2, cy = y + h / 2;
    /* Inset by half the stroke so the outline sits *inside* the given rect,
     * which is what a rim on a surface means. */
    double hw = w / 2 - thickness * 0.5, hh = h / 2 - thickness * 0.5;
    double rr = r - thickness * 0.5;
    if (rr < 0) rr = 0;
    int py, px;
    int x0 = (int)floor(x) - 1, x1 = (int)ceil(x + w) + 1;
    int y0 = (int)floor(y) - 1, y1 = (int)ceil(y + h) + 1;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > c->w) x1 = c->w;
    if (y1 > c->h) y1 = c->h;
    for (py = y0; py < y1; py++)
        for (px = x0; px < x1; px++) {
            double d = fabs(rrect_sdf(px + 0.5, py + 0.5, cx, cy, hw, hh, rr));
            double cov = 0.5 - (d - thickness * 0.5);
            if (cov <= 0) continue;
            if (cov > 1) cov = 1;
            cv_blend_px(c, px, py, rgb, cov * alpha);
        }
}

void cv_ring(Canvas *c, double cx, double cy, double radius, double thickness,
             uint32_t rgb, double alpha) {
    double outer = radius + thickness * 0.5;
    int x0 = (int)floor(cx - outer) - 1, x1 = (int)ceil(cx + outer) + 1;
    int y0 = (int)floor(cy - outer) - 1, y1 = (int)ceil(cy + outer) + 1;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > c->w) x1 = c->w;
    if (y1 > c->h) y1 = c->h;
    int py, px;
    for (py = y0; py < y1; py++)
        for (px = x0; px < x1; px++) {
            double dx = px + 0.5 - cx, dy = py + 0.5 - cy;
            double d = fabs(sqrt(dx * dx + dy * dy) - radius) - thickness * 0.5;
            double cov = 0.5 - d;
            if (cov <= 0) continue;
            if (cov > 1) cov = 1;
            cv_blend_px(c, px, py, rgb, cov * alpha);
        }
}

void cv_seg(Canvas *c, double x0, double y0, double x1, double y1,
            double width, uint32_t rgb, double alpha) {
    double hw = width * 0.5;
    double ax = x0 < x1 ? x0 : x1, bx = x0 < x1 ? x1 : x0;
    double ay = y0 < y1 ? y0 : y1, by = y0 < y1 ? y1 : y0;
    int px0 = (int)floor(ax - hw) - 1, px1 = (int)ceil(bx + hw) + 1;
    int py0 = (int)floor(ay - hw) - 1, py1 = (int)ceil(by + hw) + 1;
    if (px0 < 0) px0 = 0;
    if (py0 < 0) py0 = 0;
    if (px1 > c->w) px1 = c->w;
    if (py1 > c->h) py1 = c->h;

    double vx = x1 - x0, vy = y1 - y0;
    double len2 = vx * vx + vy * vy;
    int py, px;
    for (py = py0; py < py1; py++)
        for (px = px0; px < px1; px++) {
            double qx = px + 0.5 - x0, qy = py + 0.5 - y0;
            double t = len2 > 1e-9 ? (qx * vx + qy * vy) / len2 : 0;
            if (t < 0) t = 0;
            if (t > 1) t = 1;
            double ex = qx - vx * t, ey = qy - vy * t;
            double d = sqrt(ex * ex + ey * ey) - hw;
            double cov = 0.5 - d;
            if (cov <= 0) continue;
            if (cov > 1) cov = 1;
            cv_blend_px(c, px, py, rgb, cov * alpha);
        }
}

void cv_shadow(Canvas *c, double x, double y, double w, double h,
               double r, double spread, double alpha) {
    /* Layered soft edges: cheap, and close enough to a gaussian falloff. */
    int step;
    for (step = (int)spread; step >= 1; step--) {
        double t = 1.0 - (double)step / (spread + 1);
        double a = alpha * t * t * 0.55;
        cv_round_rect(c, x - step, y - step + spread * 0.4,
                      w + step * 2, h + step * 2, r + step, 0x000000, a);
    }
    cv_round_rect(c, x, y, w, h, r, 0x000000, alpha * 0.75);
}

void cv_hline(Canvas *c, int x, int y, int w, uint32_t rgb, double alpha) {
    int i;
    if (y < 0 || y >= c->h) return;
    for (i = 0; i < w; i++) cv_blend_px(c, x + i, y, rgb, alpha);
}

/* --------------------------------------------------------------- clipping */

/* A clip is a stack of rounded rects; only one level is needed by the shell,
 * but a stack keeps nesting (window -> content) honest. */
#define MAX_CLIP 8

static struct {
    int active;
    double x, y, w, h, r;
} clips[MAX_CLIP];
static int nclip = 0;

void cv_push_clip(Canvas *c, double x, double y, double w, double h, double r) {
    (void)c;
    if (nclip >= MAX_CLIP) return;
    clips[nclip].active = 1;
    clips[nclip].x = x; clips[nclip].y = y;
    clips[nclip].w = w; clips[nclip].h = h;
    clips[nclip].r = r;
    nclip++;
}

void cv_pop_clip(Canvas *c) {
    (void)c;
    if (nclip > 0) nclip--;
}

/* Coverage multiplier from the active clip, 1 when nothing is clipped. */
double cv_clip_alpha(int px, int py);

double cv_clip_alpha(int px, int py) {
    if (nclip == 0) return 1.0;
    int i = nclip - 1;
    double hw = clips[i].w / 2, hh = clips[i].h / 2;
    double cx = clips[i].x + hw, cy = clips[i].y + hh;
    double r = clips[i].r;
    if (r > hw) r = hw;
    if (r > hh) r = hh;
    double px_ = px + 0.5, py_ = py + 0.5;
    double hw2 = hw - r, hh2 = hh - r;
    double qx = fabs(px_ - cx) - hw2;
    double qy = fabs(py_ - cy) - hh2;
    double ax = qx > 0 ? qx : 0, ay = qy > 0 ? qy : 0;
    double inside = (qx > qy ? qx : qy);
    if (inside > 0) inside = 0;
    double d = sqrt(ax * ax + ay * ay) + inside - r;
    double cov = 0.5 - d;
    if (cov <= 0) return 0.0;
    if (cov > 1) return 1.0;
    return cov;
}

void cv_saturate_region(Canvas *c, int x, int y, int w, int h, double s) {
    int px, py;
    for (py = y; py < y + h; py++) {
        if (py < 0 || py >= c->h) continue;
        for (px = x; px < x + w; px++) {
            if (px < 0 || px >= c->w) continue;
            uint32_t *d = &c->px[(size_t)py * c->w + px];
            uint32_t p = *d;
            double r = (p >> 16) & 0xFF, g = (p >> 8) & 0xFF, b = p & 0xFF;
            double l = 0.2126 * r + 0.7152 * g + 0.0722 * b;
            r = l + (r - l) * s;
            g = l + (g - l) * s;
            b = l + (b - l) * s;
            int ir = r < 0 ? 0 : (r > 255 ? 255 : (int)(r + 0.5));
            int ig = g < 0 ? 0 : (g > 255 ? 255 : (int)(g + 0.5));
            int ib = b < 0 ? 0 : (b > 255 ? 255 : (int)(b + 0.5));
            *d = 0xFF000000u | ((uint32_t)ir << 16) | ((uint32_t)ig << 8) | (uint32_t)ib;
        }
    }
}

/* ---------------------------------------------------------------- output */

int cv_write_ppm(const Canvas *c, const char *path) {
    FILE *f = fopen(path, "wb");
    if (!f) return 0;
    fprintf(f, "P6\n%d %d\n255\n", c->w, c->h);
    int i;
    for (i = 0; i < c->w * c->h; i++) {
        uint32_t p = c->px[i];
        fputc((p >> 16) & 0xFF, f);
        fputc((p >> 8) & 0xFF, f);
        fputc(p & 0xFF, f);
    }
    fclose(f);
    return 1;
}

/* Minimal PNG writer: filters every row with "none" and deflates it. */
static void put32(unsigned char *b, uint32_t v) {
    b[0] = (v >> 24) & 0xFF; b[1] = (v >> 16) & 0xFF;
    b[2] = (v >> 8) & 0xFF;  b[3] = v & 0xFF;
}

static void chunk(FILE *f, const char *type, const unsigned char *data, uint32_t len) {
    unsigned char hdr[8];
    put32(hdr, len);
    memcpy(hdr + 4, type, 4);
    fwrite(hdr, 1, 8, f);
    if (len) fwrite(data, 1, len, f);
    uLong crc = crc32(0, (const Bytef *)type, 4);
    if (len) crc = crc32(crc, data, len);
    unsigned char tail[4];
    put32(tail, (uint32_t)crc);
    fwrite(tail, 1, 4, f);
}

int cv_write_png(const Canvas *c, const char *path) {
    size_t rowbytes = (size_t)c->w * 3 + 1;
    unsigned char *raw = malloc(rowbytes * c->h);
    if (!raw) return 0;
    int y, x;
    for (y = 0; y < c->h; y++) {
        unsigned char *row = raw + y * rowbytes;
        row[0] = 0;
        for (x = 0; x < c->w; x++) {
            uint32_t p = c->px[(size_t)y * c->w + x];
            row[1 + x * 3] = (p >> 16) & 0xFF;
            row[2 + x * 3] = (p >> 8) & 0xFF;
            row[3 + x * 3] = p & 0xFF;
        }
    }
    uLongf clen = compressBound(rowbytes * c->h);
    unsigned char *comp = malloc(clen);
    if (!comp || compress(comp, &clen, raw, rowbytes * c->h) != Z_OK) {
        free(raw); free(comp); return 0;
    }
    FILE *f = fopen(path, "wb");
    if (!f) { free(raw); free(comp); return 0; }
    fwrite("\x89PNG\r\n\x1a\n", 1, 8, f);
    unsigned char ihdr[13];
    put32(ihdr, c->w); put32(ihdr + 4, c->h);
    ihdr[8] = 8; ihdr[9] = 2; ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;
    chunk(f, "IHDR", ihdr, 13);
    chunk(f, "IDAT", comp, (uint32_t)clen);
    chunk(f, "IEND", NULL, 0);
    fclose(f);
    free(raw); free(comp);
    return 1;
}
