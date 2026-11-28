/*
 * Anything OS - shell surfaces. Implementation.
 *
 * Control Centre, Spotlight, and the notification stack.
 *
 * Every surface here is drawn with the Liquid Glass material from glass.h and
 * gets its silhouette from shapes.c. Nothing in this file invents optical
 * constants; the material is shared with the rest of the system.
 *
 * Geometry lives in cc_rect/spotlight_rect/notice rects rather than being
 * computed inline, because the same function feeds both the drawing and the
 * hit-testing. A click can therefore never miss a button that is visibly
 * there.
 */
#include "shell.h"
#include "shapes.h"
#include "theme.h"
#include "text.h"
#include "glass.h"
#include "optics.h"
#include "material.h"
#include "glassparams.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

/* Fonts are owned by desktop.c, which opens them once at startup. */
extern XftFont *f_ui, *f_ui_small, *f_title, *f_menu;

/* The one drawing funnel, shared with the rest of the desktop. */
extern int  shell_glass_group(Canvas *c, const ShapeGroup *g,
                              const GlassOptics *o);
extern void shell_glass_shadow(Canvas *c, double x, double y, double w,
                               double h, double r, double spread, double a);

static void t(Canvas *c, XftFont *f, const char *s, int x, int y,
              uint32_t rgb, double a) {
    gfx_text_topleft(c, f, s, x, y, rgb, a);
}

static void t_center(Canvas *c, XftFont *f, const char *s, int x, int w,
                     int y, uint32_t rgb, double a) {
    t(c, f, s, x + (w - gfx_text_width(f, s)) / 2, y, rgb, a);
}

/* ===================================================== menubar cluster */
/*
 * The right-hand cluster of the menubar. Its geometry is computed once here
 * and read by both the painter and the hit-test, because a status item that
 * draws in one place and clicks in another is the classic shell bug.
 *
 * The clock is drawn by desktop.c (it needs strftime); everything to its left
 * is here, so this function only needs the clock's measured width.
 */
void menubar_status_geom(int sw, int clock_w, int *spot_cx, int *cc_cx) {
    int bx = sw - 14 - clock_w - 16;   /* battery block start  */
    int wx = bx - 42;                  /* Wi-Fi                */
    int sx = wx - 26;                  /* search pill centre   */
    *spot_cx = sx - 4;
    *cc_cx   = sx - 40;                /* Control Centre icon  */
}

int menubar_hit(int sw, int clock_w, int mx, int my) {
    if (my < 0 || my >= MENUBAR_H) return MB_NONE;
    int scx, ccx;
    menubar_status_geom(sw, clock_w, &scx, &ccx);

    /* Generous vertical band: the glyphs are 11-16 px tall inside a 26 px bar,
     * so testing the whole bar height avoids a fiddly 4 px target. */
    if (mx >= scx - 12 && mx <= scx + 12) return MB_SPOTLIGHT;
    if (mx >= ccx - 12 && mx <= ccx + 12) return MB_CONTROL_CENTRE;
    return MB_NONE;
}

static void mb_sliders(Canvas *c, int cx, int cy, int open) {
    /* Two miniature faders, drawn as geometry so no icon asset is needed.
     * The knob positions differ per row, which is what makes it read as
     * controls rather than as a pair of lines. */
    double a = open ? 1.0 : 0.72;
    int row;
    for (row = 0; row < 2; row++) {
        int y = cy - 3 + row * 7;
        cv_round_rect(c, cx - 7, y, 14, 1.6, 0.8, C_BLACK, 0.45 * a);
        double kx = cx - 7 + (row == 0 ? 4.0 : 9.0);
        cv_circle(c, kx, y + 0.8, 2.4, C_BLACK, 0.62 * a);
    }
    if (open) {
        /* A faint capsule behind the glyph marks the open panel, so the icon
         * reports state instead of only acting as a button. */
        cv_round_rect(c, cx - 10, cy - 8, 20, 17, 8, C_WHITE, 0.26);
    }
}

void menubar_status_draw(Canvas *c, int sw, int clock_w,
                         int cc_open, int spot_open) {
    int scx, ccx;
    menubar_status_geom(sw, clock_w, &scx, &ccx);

    /* Control Centre icon. */
    mb_sliders(c, ccx, 13, cc_open);

    /* Search affordance; a filled pill while Spotlight is open, so the bar
     * reflects the window state. */
    cv_round_rect(c, scx - 10, 5, 19, 16, 8, spot_open ? C_WHITE : C_BLACK,
                  spot_open ? 0.55 : 0.18);
    {
        int a;
        for (a = 0; a < 360; a += 8) {
            double rad = a * M_PI / 180.0;
            cv_circle(c, scx - 2 + cos(rad) * 3.2, 12 + sin(rad) * 3.2, 0.9,
                      C_BLACK, 0.62);
        }
        cv_rect(c, scx, 14, 4, 1.4, C_BLACK, 0.62);
    }

    /* Wi-Fi: three concentric arcs over a dot. */
    {
        int bx = sw - 14 - clock_w - 16;
        int wx = bx - 42;
        int k;
        for (k = 0; k < 3; k++) {
            double rr = 3.6 + k * 3.4;
            int a;
            for (a = -56; a <= 56; a += 5) {
                double rad = a * M_PI / 180.0;
                cv_circle(c, wx + sin(rad) * rr, 19 - cos(rad) * rr, 1.05,
                          C_BLACK, 0.66);
            }
        }
        cv_circle(c, wx, 19, 1.6, C_BLACK, 0.75);

        /* Battery. */
        cv_round_rect(c, bx - 24, 7, 22, 11, 3, C_BLACK, 0.28);
        cv_rect(c, bx - 1, 10, 2, 5, C_BLACK, 0.28);
        cv_round_rect(c, bx - 22, 9, 15, 7, 2, 0x34C759, 1.0);
    }
}

/* ======================================================= Control Centre */

void cc_init(ControlCentre *cc) {
    memset(cc, 0, sizeof *cc);
    cc->hover = -1;
    cc->on[CC_TILE_WIFI] = 1;
    cc->on[CC_TILE_BT] = 1;
    cc->bright = 0.78;
    cc->volume = 0.55;
}

void cc_rect(int sw, int sh, double *x, double *y, double *w, double *h) {
    *w = 296;
    *h = 300;
    *x = sw - *w - 12;
    *y = MENUBAR_H + 8;
    (void)sh;
}

int cc_hit(const ControlCentre *cc, int sw, int sh, int mx, int my) {
    double x, y, w, h;
    cc_rect(sw, sh, &x, &y, &w, &h);
    if (mx < x || my < y || mx > x + w || my > y + h) return -1;

    /* Mirror the tile layout computed in sh_control_center exactly. */
    double pad = 12, gap = 10;
    double tw = (w - pad * 2 - gap * (CC_COLS - 1)) / CC_COLS;
    double th = (h - pad * 2 - gap * (CC_ROWS - 1)) / CC_ROWS;
    int c = (int)((mx - x - pad) / (tw + gap));
    int r = (int)((my - y - pad) / (th + gap));
    if (c < 0 || c >= CC_COLS || r < 0 || r >= CC_ROWS) return -1;

    /* Reject the gap between tiles rather than snapping to the nearest one:
     * a click in the gutter should do nothing, not toggle a neighbour. */
    double lx = mx - (x + pad + c * (tw + gap));
    double ly = my - (y + pad + r * (th + gap));
    if (lx > tw || ly > th) return -1;

    (void)cc;
    return r * CC_COLS + c;
}

static void cc_tile(Canvas *c, double x, double y, double w, double h,
                    int on, int hover, const char *label, const char *value) {
    /* A tile is glass, then a wash on top so the label stays readable. On
     * state gets a stronger accent wash; that difference is the whole
     * affordance, so it is deliberately not just a colour swap on the icon. */
    if (on) {
        cv_round_rect(c, x, y, w, h, 13, C_ACCENT, hover ? 0.80 : 0.66);
    } else {
        cv_round_rect(c, x, y, w, h, 13, C_WHITE, hover ? 0.34 : 0.22);
    }
    cv_hline(c, (int)x + 10, (int)y + 1, (int)w - 20, C_WHITE, 0.30);

    t(c, f_ui_small, label, (int)x + 10, (int)y + 8,
      on ? C_WHITE : C_TEXT, on ? 0.98 : A_TEXT_WEAK);
    t(c, f_ui, value, (int)x + 10, (int)y + h - 24,
      on ? C_WHITE : C_TEXT, on ? 0.98 : A_TEXT_STRONG);
}

static void cc_slider(Canvas *c, double x, double y, double w, double v,
                      const char *glyph) {
    cv_round_rect(c, x, y, w, 7, 3.5, C_BLACK, 0.20);
    cv_round_rect(c, x, y, w * v, 7, 3.5, C_WHITE, 0.86);
    cv_circle(c, x + w * v, y + 3.5, 8.5, C_WHITE, 0.95);
    cv_circle(c, x + w * v, y + 3.5, 5.5, C_ACCENT, 0.55);
    t(c, f_ui_small, glyph, (int)x - 22, (int)y - 6, C_TEXT, A_TEXT_BODY);
}

void cc_draw(Canvas *c, const ControlCentre *cc, int sw, int sh) {
    double x, y, w, h;
    cc_rect(sw, sh, &x, &y, &w, &h);

    shell_glass_shadow(c, x, y + 6, w, h, 20, 26, 0.50);

    /* Pane then tiles: one lens group, so the tiles merge slightly into the
     * pane the way a control cluster should, while the gap keeps them
     * individually readable. */
    ShapeGroup sg;
    sh_control_center(&sg, x, y, w, h, CC_COLS, CC_ROWS, 10);
    GlassOptics go = OPT_MENU;
    go.alpha = 0.94;
    shell_glass_group(c, &sg, &go);

    double pad = 12, gap = 10;
    double tw = (w - pad * 2 - gap * (CC_COLS - 1)) / CC_COLS;
    double th = (h - pad * 2 - gap * (CC_ROWS - 1)) / CC_ROWS;

    int i;
    for (i = 0; i < CC_TILES; i++) {
        int col = i % CC_COLS, row = i / CC_COLS;
        double tx = x + pad + col * (tw + gap);
        double ty = y + pad + row * (th + gap);
        int hov = (cc->hover == i);

        switch (i) {
        case CC_TILE_CONTROLS:
            cc_tile(c, tx, ty, tw, th, 0, hov, "Controls", "Wi-Fi  BT");
            break;
        case CC_TILE_WIFI:
            cc_tile(c, tx, ty, tw, th, cc->on[i], hov, "Wi-Fi", "Anything 5G");
            break;
        case CC_TILE_BT:
            cc_tile(c, tx, ty, tw, th, cc->on[i], hov, "Bluetooth", "On");
            break;
        case CC_TILE_SOUND:
            cc_tile(c, tx, ty, tw, th, 0, hov, "Sound", "");
            cc_slider(c, tx + 26, ty + th - 36, tw - 44, cc->volume, "");
            break;
        case CC_TILE_DISPLAY:
            cc_tile(c, tx, ty, tw, th, 0, hov, "Display", "");
            cc_slider(c, tx + 26, ty + th - 36, tw - 44, cc->bright, "");
            break;
        default: /* night shift */
            cc_tile(c, tx, ty, tw, th, cc->on[i], hov, "Night Shift",
                    cc->on[i] ? "On" : "Off");
            break;
        }
    }
}

/* ============================================================ Spotlight */

void spotlight_init(Spotlight *sp) {
    memset(sp, 0, sizeof *sp);
    sp->query[0] = 0;
}

void spotlight_rect(int sw, int sh, double *x, double *y,
                    double *w, double *h) {
    *w = 620;
    *h = 58;
    *x = (sw - *w) / 2;
    *y = sh * 0.22;
}

static const char *spot_items[] = {
    "Files", "Terminal", "Notes", "Settings", "About This System",
    "System Monitor", "Calculator",
    "Control Centre", "Lock Screen",
};
#define NSPOT ((int)(sizeof(spot_items) / sizeof(spot_items[0])))

/* One filter, used by the painter, the hit-test and the Enter key. If these
 * ever diverged, Enter would launch a different item than the one highlighted. */
static int spot_filter(const char *query, int *match) {
    int i, nm = 0;
    size_t ql = strlen(query);
    for (i = 0; i < NSPOT; i++) {
        if (ql == 0 || strstr(spot_items[i], query) != NULL)
            match[nm++] = i;
    }
    return nm;
}

int spotlight_item_count(void) { return NSPOT; }

int spotlight_match_count(const Spotlight *sp, int *out) {
    int match[NSPOT];
    int nm = spot_filter(sp->query, match);
    int i;
    for (i = 0; i < nm; i++) out[i] = match[i];
    return nm;
}

int spotlight_selected_item(const Spotlight *sp) {
    int match[NSPOT];
    int nm = spot_filter(sp->query, match);
    if (nm == 0) return -1;
    int sel = sp->selected;
    if (sel < 0) sel = 0;
    if (sel >= nm) sel = nm - 1;
    return match[sel];
}

int spotlight_hit(const Spotlight *sp, int sw, int sh, int mx, int my) {
    double x, y, w, h;
    spotlight_rect(sw, sh, &x, &y, &w, &h);
    if (!sp->open) return -1;

    int match[NSPOT];
    int nm = spot_filter(sp->query, match);
    double lh = 30;
    if (my < y + h + 6 || my > y + h + 6 + nm * lh) return -1;
    if (mx < x || mx > x + w) return -1;
    int row = (int)((my - (y + h + 6)) / lh);
    if (row < 0 || row >= nm) return -1;
    return match[row];   /* item index, not row index */
}

void spotlight_draw(Canvas *c, Spotlight *sp, int sw, int sh) {
    double x, y, w, h;
    spotlight_rect(sw, sh, &x, &y, &w, &h);

    int match[NSPOT];
    int nm = spot_filter(sp->query, match);
    int i;
    if (sp->selected >= nm) sp->selected = nm > 0 ? nm - 1 : 0;

    /* The results panel is sized to the number of hits, so an empty query
     * still opens a sensible box instead of a full-height slab. */
    /* Row metrics. macOS Spotlight uses a tall row with generous side padding
     * and the highlight inset from the panel edge; matching those proportions
     * is most of what makes it read as Spotlight rather than as a list. */
    double lh = SPOT_ROW_H;
    double pad_v = 6;
    double ph = nm > 0 ? nm * lh + pad_v * 2 : 0;
    if (ph > 0) {
        shell_glass_shadow(c, x, y + h + 4, w, ph, 18, 20, 0.38);
        ShapeGroup res;
        sh_clear(&res);
        sh_add(&res, x, y + h + 6, w, ph, 18);
        GlassOptics ro = OPT_MENU;
        ro.alpha = 0.94;
        shell_glass_group(c, &res, &ro);
        /* One rim highlight, matching the search field's, so the two panes
         * read as a single object rather than two stacked ones. */
        cv_hline(c, x + 20, y + h + 6, w - 40, C_WHITE, 0.40);
    }

    shell_glass_shadow(c, x, y + 5, w, h, h * 0.5, 24, 0.55);
    ShapeGroup spg;
    sh_spotlight(&spg, x, y, w, h);
    GlassOptics so = OPT_MENUBAR;
    so.alpha = 0.95;
    shell_glass_group(c, &spg, &so);

    /* Magnifier glyph, drawn geometrically so it needs no icon asset. */
    {
        int a;
        for (a = 0; a < 360; a += 6) {
            double rad = a * M_PI / 180.0;
            cv_blend_px(c, (int)(x + 28 + cos(rad) * 6.5),
                        (int)(y + h / 2 - 1 + sin(rad) * 6.5), C_BLACK, 0.55);
        }
        cv_rect(c, x + 33, y + h / 2 + 5, 6, 1.8, C_BLACK, 0.55);
    }

    if (sp->query[0])
        t(c, f_ui, sp->query, (int)x + 48, (int)y + (int)(h - 18) / 2,
          C_TEXT, A_TEXT_STRONG);
    else
        t(c, f_ui, "Search anything", (int)x + 48, (int)y + (int)(h - 18) / 2,
          C_TEXT, 0.34);

    /* A caret, so the field reads as focused even in a still frame. */
    {
        int cw = sp->query[0] ? gfx_text_width(f_ui, sp->query) : 0;
        cv_rect(c, x + 49 + cw, y + h / 2 - 9, 1.6, 18, C_ACCENT, 0.85);
    }

    for (i = 0; i < nm; i++) {
        int ry = (int)(y + h + 6 + pad_v + i * lh);
        /* Text is vertically centred in the row: the highlight is tall, so
         * anchoring text to the row top leaves it visibly high. */
        int ty = ry + (int)((lh - 18) / 2);
        if (i == sp->selected) {
            /* Inset from the panel edge and rounded to the same radius family
             * as the panel, sitting inside its padding. A highlight that
             * spans the full width reads as a table row, not as a selection. */
            cv_round_rect(c, x + SPOT_ROW_INSET, ry, w - SPOT_ROW_INSET * 2,
                          lh, 7, C_ACCENT, 0.92);
            t(c, f_ui, spot_items[match[i]], (int)x + SPOT_TEXT_X, ty,
              C_WHITE, 0.99);
        } else {
            t(c, f_ui, spot_items[match[i]], (int)x + SPOT_TEXT_X, ty,
              C_TEXT, A_TEXT_BODY);
        }
    }
}

/* ======================================================= notifications */

void notice_init(NoticeStack *ns) { memset(ns, 0, sizeof *ns); }

void notice_push(NoticeStack *ns, const char *title, const char *body) {
    int i;
    /* Newest at the top, oldest dropped. A stack, not a queue: the most recent
     * notification is what the user needs to see. */
    if (ns->n == MAX_NOTICE) {
        for (i = 1; i < MAX_NOTICE; i++) ns->v[i - 1] = ns->v[i];
        ns->n = MAX_NOTICE - 1;
    }
    Notice *n = &ns->v[ns->n++];
    memset(n, 0, sizeof *n);
    n->used = 1;
    snprintf(n->title, sizeof n->title, "%s", title);
    snprintf(n->body, sizeof n->body, "%s", body);
}

void notice_tick(NoticeStack *ns, double dt) {
    int i, w = 0;
    for (i = 0; i < ns->n; i++) {
        ns->v[i].age_ms += (int)(dt * 1000.0);
        /* Expired banners are removed here rather than skipped in the painter,
         * so the stack cannot fill up with dead entries. */
        if (ns->v[i].age_ms < NOTICE_LIFE_MS)
            ns->v[w++] = ns->v[i];
    }
    ns->n = w;
}

void notice_draw(Canvas *c, const NoticeStack *ns, int sw, int sh) {
    int i;
    /* One set of metrics for the whole stack. The gap is deliberately smaller
     * than the banner's own padding, so a stack reads as a group rather than
     * as separate cards that happen to be near each other. */
    double w = NOTICE_W, h = NOTICE_H, x = sw - w - NOTICE_MARGIN;
    for (i = 0; i < ns->n; i++) {
        const Notice *n = &ns->v[i];
        double y = MENUBAR_H + NOTICE_TOP + i * (h + NOTICE_GAP);

        /* The banner fades in over its first 220 ms, so a new notification
         * does not appear as a hard cut. Below zero it is clamped away. */
        double a = n->age_ms < 220 ? n->age_ms / 220.0 : 1.0;
        int left = NOTICE_LIFE_MS - n->age_ms;
        if (left < 500) a *= left / 500.0;
        if (a <= 0.0) continue;

        shell_glass_shadow(c, x, y + 4, w, h, NOTICE_R, 18, 0.34 * a);
        ShapeGroup ng;
        sh_notification(&ng, x, y, w, h, NOTICE_R);
        GlassOptics no = OPT_MENU;
        no.alpha = 0.95 * a;
        shell_glass_group(c, &ng, &no);

        /* The rim highlight every glass surface carries, so a banner matches
         * the panels instead of sitting on them as a different material. */
        cv_hline(c, x + NOTICE_R, y + 1, w - NOTICE_R * 2, C_WHITE, 0.42 * a);

        /* The accent spine: a thin saturated bar inset from the leading edge,
         * inside the corner radius so it follows the shape rather than
         * cutting across it. */
        cv_round_rect(c, x + 9, y + 13, 3, h - 26, 1.5, C_ACCENT, 0.92 * a);

        t(c, f_ui, n->title, (int)(x + 21), (int)y + 13, C_TEXT,
          A_TEXT_STRONG * a);
        t(c, f_ui_small, n->body, (int)(x + 21), (int)y + 34, C_TEXT,
          0.70 * a);
    }
}

/* ====================================================== glass settings ==
 *
 * The painter for the material editor. The model - field table, ranges,
 * hit-testing, drag-to-value - lives in glassui.c so it can be tested without
 * an X server; this file only draws what that model reports.
 */
void gs_draw(Canvas *c, const GlassSettingsUI *ui, int sw, int sh) {
    double x, y, w, h;
    gs_rect(sw, sh, &x, &y, &w, &h);

    shell_glass_shadow(c, x, y + 8, w, h, 22, 28, 0.52);

    /* One pane, with a header strip. The pane is a single lens: a settings
     * sheet is one object, unlike the Control Centre's tile grid. */
    ShapeGroup pg;
    sh_clear(&pg);
    sh_add(&pg, x, y, w, h, 22);
    GlassOptics po = OPT_MENU;
    po.alpha = 0.96;
    shell_glass_group(c, &pg, &po);
    cv_hline(c, x + 22, y + 1, w - 44, C_WHITE, 0.55);

    t(c, f_title, "Liquid Glass", (int)x + 24, (int)y + 18, C_TEXT, 0.97);
    int bw = gfx_text_width(f_ui_small, "Blur & Noise");
    t(c, f_ui_small, "live - changes apply on the next frame",
      (int)(x + w - 24 - bw), (int)y + 23, C_DIM, 0.85);
    cv_hline(c, x + 22, y + 46, w - 44, C_BLACK, 0.12);

    int first = (int)ui->scroll;
    int vis = gs_visible_rows(sh);
    int last = first + vis;
    if (last > GS_FIELDS) last = GS_FIELDS;

    /* The rows are clipped to the sheet body: a scrolled row must not paint
     * over the header or the rounded bottom edge. */
    cv_push_clip(c, x + 2, y + 50, w - 4, h - 52, 18);

    int i;
    for (i = first; i < last; i++) {
        double ry = y + GS_PAD_TOP + (i - first) * GS_ROW_H;

        /* Section headings sit between the groups of controls. */
        if (i == 0)
            t(c, f_ui_small, "Blur & Noise", (int)x + 24, (int)ry - 6,
              C_DIM, 0.90);
        if (i == GS_GLOW_WEIGHT)
            t(c, f_ui_small, "Glow", (int)x + 24, (int)ry - 6,
              C_DIM, 0.90);
        if (i == GS_VIBRANCY)
            t(c, f_ui_small, "Vibrancy & Body", (int)x + 24, (int)ry - 6,
              C_DIM, 0.90);

        if (ui->hover == i || ui->dragging == i)
            cv_round_rect(c, x + 14, ry + 2, w - 28, GS_ROW_H - 6, 8,
                          C_WHITE, 0.42);

        t(c, f_ui, gs_label(i), (int)x + 24, (int)ry + 9, C_TEXT, 0.92);

        double lo, hi, step;
        gs_range(i, &lo, &hi, &step);
        double v = gs_get(i);
        double tval = (hi > lo) ? (v - lo) / (hi - lo) : 0.0;
        if (tval < 0) tval = 0;
        if (tval > 1) tval = 1;

        double sx = x + GS_SLIDER_X;
        double swid = (w - GS_SLIDER_X - GS_SLIDER_INSET_R);
        cv_round_rect(c, sx, ry + 14, swid, 5, 2.5, C_BLACK, 0.22);
        cv_round_rect(c, sx, ry + 14, swid * tval, 5, 2.5, C_ACCENT, 0.90);
        cv_circle(c, sx + swid * tval, ry + 16.5, 8.0, C_WHITE, 0.98);
        cv_circle(c, sx + swid * tval, ry + 16.5, 8.0, C_BLACK, 0.10);

        /* The number, formatted by step so "3" does not read as "3.00". */
        char buf[32];
        if (i == GS_BLUR_ITERS) snprintf(buf, sizeof buf, "%d", (int)v);
        else if (step >= 1.0)   snprintf(buf, sizeof buf, "%.0f", v);
        else if (step >= 0.1)   snprintf(buf, sizeof buf, "%.1f", v);
        else                    snprintf(buf, sizeof buf, "%.3f", v);
        t(c, f_ui_small, buf, (int)(x + w - 24 - gfx_text_width(f_ui_small, buf)),
          (int)ry + 9, C_DIM, 0.95);
    }
    cv_pop_clip(c);

    /* A scroll indicator, only when there is something to scroll. It is drawn
     * as the position of the visible window over the whole list, so it reports
     * both where you are and how much is left. */
    {
        int maxs = GS_FIELDS - vis;
        if (maxs > 0) {
            double track_y = y + 52;
            double track_h = h - 70;
            double th = track_h * ((double)vis / GS_FIELDS);
            if (th < 24) th = 24;
            double ty = track_y + (track_h - th) * ((double)ui->scroll / maxs);
            cv_round_rect(c, x + w - 8, ty, 3, th, 1.5, C_BLACK, 0.22);
        }
    }
}
