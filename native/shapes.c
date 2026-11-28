/*
 * Anything OS - authored glass geometry. Implementation.
 *
 * Every function here writes lens rectangles and nothing else. No colour, no
 * text, no image access: geometry only. That is deliberate - it means the same
 * output can be handed to the CPU rasteriser or uploaded to the GPU shader, and
 * a shape bug shows up as a shape bug in both.
 *
 * Two rules run through the whole file:
 *
 *   1. Merge deliberately. Two lenses closer than the renderer's smooth radius
 *      fuse into one body. Use that for a shoulder or a notch; avoid it for a
 *      list of rows that should stay visually separate.
 *   2. Radius is a clamp, not a request. The renderers cap the radius at half
 *      the shorter side, so passing 9999 is the honest way to say "make this a
 *      disc or a pill" without recomputing the cap in every caller.
 */
#include "shapes.h"

void sh_clear(ShapeGroup *g) { g->n = 0; }

void sh_add(ShapeGroup *g, double x, double y, double w, double h, double r) {
    if (!g || g->n >= SH_MAX) return;
    if (w <= 0 || h <= 0) return;
    Lens *L = &g->v[g->n++];
    L->x = x; L->y = y; L->w = w; L->h = h; L->r = r;
}

/* ------------------------------------------------------ Anything surfaces */

void sh_menubar(ShapeGroup *g, double w, double h) {
    sh_clear(g);
    /* Square ends on purpose. The bar is the top edge of the display, not a
     * card floating on it, so rounding it would misread the surface. */
    sh_add(g, 0, 0, w, h, 0);
}

void sh_dock_slab(ShapeGroup *g, double x, double y, double w, double h) {
    sh_clear(g);
    /* A single slab. Its radius is nearly half the height, which is what makes
     * the dock read as a rounded capsule - the shape Apple's dock has had for
     * years, and the one that best shows the magnification at both ends. */
    sh_add(g, x, y, w, h, h * 0.48);
}

void sh_menu(ShapeGroup *g, double x, double y, double w, double h,
             double notch_x) {
    sh_clear(g);
    sh_add(g, x, y, w, h, 13);
    /* The notch: a small tab overlapping the pane's top edge. Because the
     * renderer smooth-merges overlapping lenses, this fuses into a pointer
     * rather than sitting on top as a separate pill. */
    double nw = 26, nh = 14;
    double nx = notch_x - nw * 0.5;
    if (nx < x + 10) nx = x + 10;
    if (nx + nw > x + w - 10) nx = x + w - 10 - nw;
    sh_add(g, nx, y - nh * 0.55, nw, nh, nh * 0.45);
}

void sh_window(ShapeGroup *g, double x, double y, double w, double h,
               double title_h, double r) {
    sh_clear(g);
    /* Body first: the content plane. */
    sh_add(g, x, y, w, h, r);
    /* Title slab, overlapping the body by a few pixels so the two merge along
     * their shared edge. The overlap is what produces the soft shoulder. */
    double lap = 6;
    sh_add(g, x, y, w, title_h + lap, r);
}

/* --------------------------------------------------------- app interiors */

void sh_app_files(ShapeGroup *g, double x, double y, double w, double h,
                  double side_w) {
    sh_clear(g);
    /* Sidebar fused into the body: they overlap by a pixel so the merge runs
     * down the whole seam and the panel reads as one piece of glass with a
     * denser region, rather than as two cards butted together. */
    sh_add(g, x, y, w, h, 10);
    sh_add(g, x, y, side_w, h, 10);
}

void sh_app_terminal(ShapeGroup *g, double x, double y, double w, double h) {
    sh_clear(g);
    /* One slab, tight radius, no merge. A terminal is a single dark pane; the
     * glass here is mostly the rim and the frost, so the shape gets out of the
     * way. */
    sh_add(g, x, y, w, h, 6);
}

void sh_app_notes(ShapeGroup *g, double x, double y, double w, double h,
                  double head_h) {
    sh_clear(g);
    sh_add(g, x, y, w, h, 10);
    sh_add(g, x, y, w, head_h, 10);
}

void sh_app_settings(ShapeGroup *g, double x, double y, double w, double h,
                     int rows) {
    sh_clear(g);
    /* Rows are separated by more than the merge radius, so they stay distinct
     * shapes. Settings is a list, and a list that melted into one slab would
     * destroy the grouping the rows exist to express. */
    double gap = 10, pad = 20;
    double rh = (h - pad * 2 - gap * (rows - 1)) / (rows > 0 ? rows : 1);
    if (rh > 44) rh = 44;
    int i;
    for (i = 0; i < rows; i++)
        sh_add(g, x + pad, y + pad + i * (rh + gap), w - pad * 2, rh, 11);
}

void sh_app_about(ShapeGroup *g, double x, double y, double w, double h) {
    sh_clear(g);
    /* The mark: a disc, which the radius clamp turns a square into. Then one
     * wide row beneath it for the build information. */
    double d = 64;
    sh_add(g, x + w * 0.5 - d * 0.5, y + 20, d, d, 9999);
    sh_add(g, x + w * 0.30, y + 104, w * 0.40, 1.5, 1.0);
}

/* ------------------------------------------------------------ v2 surfaces */

void sh_control_center(ShapeGroup *g, double x, double y, double w, double h,
                       int cols, int rows, double gap) {
    sh_clear(g);
    if (cols < 1) cols = 1;
    if (rows < 1) rows = 1;

    /* The pane the tiles sit on. Radius is generous because Control Center is
     * a floating card, unlike the menubar which owns the screen edge. */
    sh_add(g, x, y, w, h, 20);

    /* Tiles. Each is inset from the pane edge and separated by `gap`, which is
     * larger than the renderer's merge radius, so they stay as distinct
     * buttons instead of melting into one slab. */
    double pad = 12;
    double tw = (w - pad * 2 - gap * (cols - 1)) / cols;
    double th = (h - pad * 2 - gap * (rows - 1)) / rows;
    int r, c;
    for (r = 0; r < rows; r++)
        for (c = 0; c < cols; c++)
            sh_add(g,
                   x + pad + c * (tw + gap),
                   y + pad + r * (th + gap),
                   tw, th, 13);
}

void sh_spotlight(ShapeGroup *g, double x, double y, double w, double h) {
    sh_clear(g);
    /* A capsule: radius half the height. This is the one place a full capsule
     * is correct, because a search field should look like an input. */
    sh_add(g, x, y, w, h, h * 0.5);
}

void sh_notification(ShapeGroup *g, double x, double y, double w, double h,
                     double radius) {
    (void)radius;
    /* One lens, and only one.
     *
     * This used to add a second narrow lens over the leading edge to suggest
     * an accent spine. That shape was 16 px wide with radius 16, which clamps
     * to 8 and turns into a full pill - so the banner grew a bulging rounded
     * left edge - and the second lens also produced a visible refraction seam
     * running top to bottom. The accent spine is now a plain painted bar,
     * drawn inside the corner radius, and the body stays a single clean lens
     * with one silhouette and one rim. */
    sh_clear(g);
    sh_add(g, x, y, w, h, radius > 0 ? radius : 18);
}

void sh_traffic_lights(ShapeGroup *g, double x, double y, double r,
                       double gap) {
    sh_clear(g);
    int i;
    for (i = 0; i < 3; i++) {
        double cx = x + i * gap;
        /* Radius far beyond the box is the documented way to request a disc;
         * the renderers clamp it to half the shorter side. */
        sh_add(g, cx - r, y - r, r * 2, r * 2, 9999);
    }
}

/* ------------------------------------------------------- installer surfaces */

void sh_installer_panel(ShapeGroup *g, double x, double y, double w, double h,
                        double footer_h) {
    sh_clear(g);
    sh_add(g, x, y, w, h, 20);
    /* The footer overlaps the body by a wide margin so the smooth-min merge
     * joins them into one sheet instead of leaving a seam. It is inset from
     * the sides so the fused strip reads as a base, not as a second card. */
    if (footer_h > 0)
        sh_add(g, x + 1, y + h - footer_h - 1, w - 2, footer_h, 16);
}

void sh_installer_rows(ShapeGroup *g, double x, double y, double w, double h,
                       int rows, double gap) {
    sh_clear(g);
    if (rows < 1) rows = 1;
    double rh = (h - gap * (rows - 1)) / rows;
    int i;
    for (i = 0; i < rows; i++)
        sh_add(g, x, y + i * (rh + gap), w, rh, 12);
}

void sh_installer_track(ShapeGroup *g, double x, double y, double w, double h) {
    sh_clear(g);
    /* Radius half the height is a capsule, which is what a progress track
     * should be; the renderers clamp it, so asking for it is safe. */
    sh_add(g, x, y, w, h, h * 0.5);
}

/* ---------------------------------------------------------------- OS basics */

void sh_calc_display(ShapeGroup *g, double x, double y, double w, double h) {
    sh_clear(g);
    /* Tight corners and no companion lens: the display is recessed into the
     * device, and a recess does not merge with the face around it. */
    sh_add(g, x, y, w, h, 15);
}

void sh_meter(ShapeGroup *g, double x, double y, double w, double h) {
    sh_clear(g);
    /* The track is the full width and a capsule, so the fill inside it reads
     * as liquid in a channel. `h` is the track height; the fill is added by
     * the painter at its measured fraction, because only it knows the value. */
    sh_add(g, x, y, w, h, h * 0.5);
}

void sh_panel_rows(ShapeGroup *g, double x, double y, double w, double h,
                   int rows, double gap) {
    sh_clear(g);
    if (rows < 1) rows = 1;
    double rh = (h - gap * (rows - 1)) / rows;
    int i;
    for (i = 0; i < rows; i++)
        sh_add(g, x, y + i * (rh + gap), w, rh, 10);
}

void sh_card(ShapeGroup *g, double x, double y, double w, double h,
             double radius) {
    sh_clear(g);
    sh_add(g, x, y, w, h, radius);
}

void sh_calc_key(ShapeGroup *g, double x, double y, double w, double h) {
    sh_clear(g);
    double r = (w < h ? w : h) * 0.30;
    if (r > 16) r = 16;
    sh_add(g, x, y, w, h, r);
}
