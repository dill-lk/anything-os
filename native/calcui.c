/*
 * Anything OS - the calculator window.
 *
 * Three regions, each a different idea expressed in the material:
 *
 *   display   a deep inset pane, so the number reads as being *inside* the
 *             device rather than printed on its surface
 *   history   the pending operation, small and dim above the display
 *   keypad    separate round keys, deliberately far enough apart that the
 *             smooth minimum cannot fuse them - a keypad that melted into one
 *             slab would stop reading as pressable
 *
 * All geometry comes from calc_key_rect(), the same function the hit-test
 * uses, so a key is always pressable exactly where it is drawn.
 *
 * Drawing only. The arithmetic is in calc.c and is tested without a display.
 */
#include "calc.h"
#include "shell.h"
#include "shapes.h"
#include "theme.h"
#include "text.h"
#include "optics.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

extern XftFont *f_ui, *f_ui_small, *f_title, *f_big, *f_clock, *f_menu;
extern int  shell_glass_group(Canvas *c, const ShapeGroup *g,
                              const GlassOptics *o);

#define CALC_DISPLAY_H 92
#define CALC_PAD       14
#define CALC_KEY_INSET 5

/* The rectangle the keypad occupies. One function, used by the painter and by
 * the input handler, so the two cannot disagree about where the keys are. */
void calcui_pad_rect(int x, int y, int w, int h,
                     double *px, double *py, double *pw, double *ph) {
    double top = y + CALC_DISPLAY_H + CALC_PAD;
    double left = x + CALC_PAD;
    double width = w - 2.0 * CALC_PAD;
    double height = (y + h) - top - CALC_PAD;
    if (height < 10) height = 10;
    if (px) *px = left;
    if (py) *py = top;
    if (pw) *pw = width;
    if (ph) *ph = height;
}

static void t(Canvas *c, XftFont *f, const char *s, int x, int y,
              uint32_t rgb, double a) {
    gfx_text_topleft(c, f, s, x, y, rgb, a);
}

static void t_right(Canvas *c, XftFont *f, const char *s, int right, int y,
                    uint32_t rgb, double a) {
    t(c, f, s, right - gfx_text_width(f, s), y, rgb, a);
}

/* Width of a string in the largest font, so a long result can be stepped down
 * to fit the display instead of running off the edge of the window. */
static void draw_result(Canvas *c, const char *s, int x, int w, int y,
                        uint32_t rgb, double a) {
    XftFont *f = f_big;
    int tw = gfx_text_width(f, s);
    if (tw > w - 8) {
        /* Long results step down once to the UI font. A second step would make
         * them unreadable, at which point exponent form has already kicked in
         * inside calc_format(). */
        f = f_title;
        tw = gfx_text_width(f, s);
    }
    if (tw > w - 8) {
        /* Still too wide: draw it clipped against the right edge, which is
         * what a calculator display does - the least significant digits fall
         * off the end rather than the number shrinking into nothing. */
        t_right(c, f, s, x + w - 8, y, rgb, a);
        return;
    }
    t_right(c, f, s, x + w - 8, y, rgb, a);
}

void calcui_draw(Canvas *c, int x, int y, int w, int h,
                 const CalcState *cs, int hover_key, int armed_key) {
    /* The calculator is a dark instrument panel floating in a light window.
     *
     * That inversion is deliberate and matters for legibility: a calculator is
     * read at a glance, and a dark body with light digits and one accented key
     * gives the number and the equals sign the highest contrast in the window.
     * A pale glass body washed the digits out against the wallpaper, which is
     * the one thing a calculator cannot afford.
     *
     * The body is still glass - it refracts the window behind it - but at high
     * opacity, so the material contributes a rim and a soft interior variation
     * rather than letting the backdrop through the numbers.
     */
    double radius = 20;
    if (radius > w * 0.08) radius = w * 0.08;

    /* 1. The body. One lens, near-opaque, cold tint. */
    ShapeGroup bg;
    sh_card(&bg, x, y, w, h, radius);
    GlassOptics bo = OPT_MENU;
    bo.alpha = 0.94;
    bo.tint = 0x141C26;
    bo.tint_alpha = 0.85;
    shell_glass_group(c, &bg, &bo);
    cv_round_rect(c, x, y, w, h, radius, 0x151C25, 0.86);
    /* A specular cap along the top edge, so the slab reads as lit. */
    cv_round_rect(c, x + 8, y + 1.2, w - 16, 2.0, 1.0, 0xFFFFFF, 0.16);

    /* 2. The display: darker still, and inset, so the number sits *inside*
     * the device. */
    {
        double dx = x + CALC_PAD, dy = y + CALC_PAD;
        double dw = w - 2.0 * CALC_PAD, dh = CALC_DISPLAY_H;
        ShapeGroup dg;
        sh_calc_display(&dg, dx, dy, dw, dh);
        GlassOptics dopt = OPT_WIDGET;
        dopt.alpha = 0.92;
        dopt.tint = 0x0A1017;
        dopt.tint_alpha = 0.90;
        shell_glass_group(c, &dg, &dopt);
        cv_round_rect(c, dx, dy, dw, dh, 15, 0x0A1017, 0.78);
        /* An inner shadow at the top of the recess, so it looks cut in. */
        cv_round_rect(c, dx, dy, dw, 10, 8, 0x000000, 0.30);
    }

    /* 3. The pending operation, dim above the number. */
    {
        char pend[64] = "";
        if (cs->pending) {
            char acc[40];
            calc_format(cs->accumulator, acc, sizeof acc);
            snprintf(pend, sizeof pend, "%s %c", acc, cs->pending);
        } else if (cs->just_evaluated && cs->last_op) {
            snprintf(pend, sizeof pend, "%c %g =", cs->last_op, cs->last_rhs);
        }
        if (pend[0])
            t_right(c, f_ui_small, pend, x + w - CALC_PAD - 14,
                    y + CALC_PAD + 13, 0x7E93A8, 0.98);
    }

    /* 4. The number. White on near-black is the highest contrast available,
     * which is what makes a long result readable at a glance. */
    {
        char disp[64];
        calc_display(cs, disp, sizeof disp);
        uint32_t col = 0xF7FAFF;
        double alpha = 1.0;
        if (cs->error != CALC_OK) { col = 0xFF9F97; alpha = 0.99; }
        draw_result(c, disp, x + CALC_PAD, w - 2.0 * CALC_PAD,
                    y + CALC_PAD + CALC_DISPLAY_H - 48, col, alpha);
    }

    /* ------------------------------------------------------------ keypad */
    double px, py, pw, ph;
    calcui_pad_rect(x, y, w, h, &px, &py, &pw, &ph);

    int i;
    for (i = 0; i < CALC_NKEYS; i++) {
        double kx, ky, kw, kh;
        calc_key_rect(px, py, pw, ph, i, &kx, &ky, &kw, &kh);

        /* Inset each cell so the keys are visibly apart. The renderer receives
         * this inset rectangle, and the hit-test resolves against the cell, so
         * a click anywhere in a cell presses the key drawn in it. */
        double bx = kx + CALC_KEY_INSET, by = ky + CALC_KEY_INSET;
        double bw = kw - 2 * CALC_KEY_INSET, bh = kh - 2 * CALC_KEY_INSET;
        if (bw < 2 || bh < 2) continue;

        const CalcKey *k = &calc_keypad()[i];
        int digit = (k->key >= '0' && k->key <= '9') || k->key == '.';
        int op    = (k->key == '+' || k->key == '-' ||
                     k->key == '*' || k->key == '/');
        int eq    = (k->key == '=');
        int util  = !digit && !op && !eq && k->key != '%';

        double kr = (bw < bh ? bw : bh) * 0.34;
        if (kr > 17) kr = 17;

        /* Body: a rounded key, lighter than the panel so it reads as raised.
         * Each key is its own lens, spaced past the merge radius on purpose -
         * a keypad whose keys fused would stop looking pressable. */
        double press = (armed_key == i) ? 1.5 : 0.0;

        ShapeGroup kg;
        sh_clear(&kg);
        sh_add(&kg, bx, by + press, bw, bh - press, kr);
        GlassOptics ko = OPT_WIDGET;
        ko.alpha = 0.70;
        ko.tint = eq ? 0x2C7BE8 : util ? 0x38434F : op ? 0x333F4C : 0x2A3542;
        ko.tint_alpha = 0.80;
        shell_glass_group(c, &kg, &ko);

        /* The painted fill. Uneven alphas: the equals key is the primary
         * action and must not be mistaken for another operator. */
        if (eq) {
            cv_round_rect(c, bx, by + press, bw, bh - press, kr, 0x0A84FF, 0.96);
            cv_round_rect(c, bx, by + press, bw, (bh - press) * 0.5, kr,
                          C_WHITE, 0.18);
        } else if (op) {
            cv_round_rect(c, bx, by + press, bw, bh - press, kr, 0x4A5866, 0.94);
            cv_round_rect(c, bx, by + press, bw, (bh - press) * 0.5, kr,
                          C_WHITE, 0.10);
        } else if (util) {
            cv_round_rect(c, bx, by + press, bw, bh - press, kr, 0x414C59, 0.94);
        } else {
            cv_round_rect(c, bx, by + press, bw, bh - press, kr, 0x35404D, 0.94);
            cv_round_rect(c, bx, by + press, bw, (bh - press) * 0.5, kr,
                          C_WHITE, 0.08);
        }

        /* Hover is a lift in lightness, not a change of shape: the key must
         * not move under the pointer. */
        if (hover_key == i && armed_key != i)
            cv_round_rect(c, bx, by, bw, bh, kr, C_WHITE, 0.12);
        if (armed_key == i)
            cv_round_rect(c, bx, by + press, bw, bh - press, kr, C_BLACK, 0.18);

        /* A hairline rim, brighter on top, which is what makes a key look
         * moulded rather than painted. */
        {
            int a2;
            for (a2 = 0; a2 < 360; a2 += 3) {
                double rad = a2 * M_PI / 180.0;
                double sy = sin(rad);
                int hx = (int)(bx + bw / 2 + cos(rad) * (bw / 2 - 0.7));
                int hy = (int)(by + press + (bh - press) / 2 +
                               sy * ((bh - press) / 2 - 0.7));
                cv_blend_px(c, hx, hy, sy < 0 ? 0xFFFFFF : 0x000000,
                            sy < 0 ? 0.16 : 0.22);
            }
        }

        /* Labels. White on every key except the two utility keys, which are
         * greyed slightly so the digits stay dominant. */
        uint32_t label_col = 0xF4F8FF;
        double label_a = 1.0;
        if (util) { label_col = 0xD4DEEA; label_a = 0.92; }

        XftFont *lf = f_ui;
        if (lf && gfx_text_width(lf, k->label) > bw - 12) lf = f_ui_small;
        int asc = lf ? lf->ascent : 12;
        int desc = lf ? lf->descent : 4;
        t(c, lf, k->label,
          (int)(bx + (bw - gfx_text_width(lf, k->label)) / 2),
          (int)(by + press + ((bh - press) - (asc + desc)) / 2) + 1,
          label_col, label_a);
    }
}
