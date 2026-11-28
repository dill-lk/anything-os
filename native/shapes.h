/*
 * Anything OS - authored glass geometry.
 *
 * The optical model lives in material.h and is shared by both renderers. This
 * file is the other half: the *shapes* the material is poured into. Every
 * surface in the system gets its silhouette written out here, by hand, instead
 * of every panel being "a rectangle with radius 12".
 *
 * Why a separate module rather than inline numbers at each call site:
 *
 *   - A shape is a design decision, not an implementation detail. Files has a
 *     sidebar that must merge into its body; the About window puts its mark in
 *     a circle; the menubar is full-bleed with square ends. Those are different
 *     ideas, and they should be readable side by side rather than buried in
 *     five paint functions.
 *   - Groups are multi-lens. The smooth minimum in the renderer merges nearby
 *     lenses into one body, so a shape can be "these two slabs, fused", which
 *     is what gives Liquid Glass its gooey seam. Composing that as data keeps
 *     both renderers honest: they receive the same lens list.
 *
 * No drawing happens here. This module only produces geometry, so it stays
 * testable without a display and identical on the CPU and GPU paths.
 */
#ifndef ANYTHING_SHAPES_H
#define ANYTHING_SHAPES_H

#include "optics.h"

/* Enough for the busiest surface (a dock slab plus its icon tiles). */
#define SH_MAX 16

typedef struct {
    Lens v[SH_MAX];
    int  n;
} ShapeGroup;

void sh_clear(ShapeGroup *g);

/* Add one lens. Radius is clamped by the renderer, so passing a large value is
 * a legitimate way to ask for "as round as this box allows" (a pill or disc). */
void sh_add(ShapeGroup *g, double x, double y, double w, double h, double r);

/* ------------------------------------------------------ Anything surfaces */

/* Full-bleed top bar. Square ends: a menubar that rounds its corners reads as
 * a floating widget rather than as the edge of the screen. */
void sh_menubar(ShapeGroup *g, double w, double h);

/* The dock: one slab, with a lifted tile per running app laid over it. The
 * tiles are returned separately so the caller can draw icon bodies on top. */
void sh_dock_slab(ShapeGroup *g, double x, double y, double w, double h);

/* The system menu: a pane with a small pointer notch fused to its top-left, so
 * the panel appears to grow out of the menubar it belongs to. */
void sh_menu(ShapeGroup *g, double x, double y, double w, double h,
             double notch_x);

/* A window: two fused bodies. The title bar is its own slab, merged into the
 * content body with a small smooth radius, which is what gives the top of a
 * window that soft shoulder instead of a hard corner meeting a seam. */
void sh_window(ShapeGroup *g, double x, double y, double w, double h,
               double title_h, double r);

/* --------------------------------------------------------- app interiors */

/*
 * Interior glass per app. These are the panels *inside* a window that are made
 * of the material rather than painted flat, so each app expresses the glass in
 * its own geometry:
 *
 *   Files     a tall sidebar slab fused into the body, plus a row of tiles
 *   Terminal  one deep inset screen, tighter corners, no merge
 *   Notes     a header strip fused to the sheet
 *   Settings  a stack of separate rounded rows, deliberately unmerged
 *   About     a circular mark over a single wide row
 */
void sh_app_files(ShapeGroup *g, double x, double y, double w, double h,
                  double side_w);
void sh_app_terminal(ShapeGroup *g, double x, double y, double w, double h);
void sh_app_notes(ShapeGroup *g, double x, double y, double w, double h,
                  double head_h);
void sh_app_settings(ShapeGroup *g, double x, double y, double w, double h,
                     int rows);
void sh_app_about(ShapeGroup *g, double x, double y, double w, double h);

/* ------------------------------------------------------------ v2 surfaces */

/*
 * Control Center. A grid of tiles, each its own lens, sitting on a parent
 * pane. Tiles are spaced past the merge radius so they stay separate: a
 * control grid whose cells melted together would stop reading as buttons.
 */
void sh_control_center(ShapeGroup *g, double x, double y, double w, double h,
                       int cols, int rows, double gap);

/* Spotlight. One wide pill - the only surface in the system that is a true
 * capsule rather than a rounded rectangle, because it is a search field and
 * should read as an input, not a panel. */
void sh_spotlight(ShapeGroup *g, double x, double y, double w, double h);

/* A notification banner. One lens, one silhouette: the accent spine is painted
 * inside the radius rather than fused on as a second shape, which used to
 * bulge the left edge and leave a refraction seam. */
void sh_notification(ShapeGroup *g, double x, double y, double w, double h,
                     double radius);

/* The traffic-light cluster, as separate discs. Returned as geometry so the
 * hover state and the focus ring use the same shapes the renderer draws. */
void sh_traffic_lights(ShapeGroup *g, double x, double y, double r,
                       double gap);

/* ------------------------------------------------------- installer surfaces */

/* The installer window: a single wide pane with a footer strip fused to its
 * bottom edge, so the navigation controls read as part of the sheet rather
 * than as buttons floating over it. */
void sh_installer_panel(ShapeGroup *g, double x, double y, double w, double h,
                        double footer_h);

/* A disk row. Separate lenses, spaced past the merge radius: rows are choices,
 * and choices that melted together would hide the fact that you pick one. */
void sh_installer_rows(ShapeGroup *g, double x, double y, double w, double h,
                       int rows, double gap);

/* The progress track: a shallow capsule, deliberately thin so it reads as a
 * filled bar rather than as another glass slab. */
void sh_installer_track(ShapeGroup *g, double x, double y, double w, double h);

/* ------------------------------------------------------------- OS basics */

/*
 * Calculator display. One inset pane with tight corners and no merge: a screen
 * is recessed into the device, so it must not fuse with the body around it.
 */
void sh_calc_display(ShapeGroup *g, double x, double y, double w, double h);

/*
 * System Monitor: a column of meters. Each meter is two fused lenses - a
 * shallow track and a shorter fill sitting inside it - so the fill reads as
 * liquid inside a channel rather than as a coloured rectangle painted on top.
 */
void sh_meter(ShapeGroup *g, double x, double y, double w, double h);

/* A panel row, used for the process and disk lists. Separate lenses, spaced
 * apart, for the same reason the installer's disk rows are separate: a list of
 * rows that melted together stops looking like a list of choices. */
void sh_panel_rows(ShapeGroup *g, double x, double y, double w, double h,
                   int rows, double gap);

/* A rounded card. The generic container the newer app interiors use, so a
 * section can be a card without every caller inventing its radius. */
void sh_card(ShapeGroup *g, double x, double y, double w, double h,
             double radius);

/* A key on the calculator. Radius is a fraction of the shorter side, and the
 * caller insets it from its cell: the gap is what keeps the keys apart in the
 * smooth minimum. */
void sh_calc_key(ShapeGroup *g, double x, double y, double w, double h);

#endif
