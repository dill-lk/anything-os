/*
 * Anything OS - installer drawing.
 *
 * Kept apart from the install logic in install.c so the state machine, the
 * confirmation gate and the failure handling can be tested without an X server
 * or a font. Everything here is presentation; everything that decides or
 * writes anything is over there.
 */
#include "install.h"
#include "shell.h"
#include "shapes.h"
#include "theme.h"
#include "text.h"
#include "optics.h"
#include "material.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

extern XftFont *f_ui, *f_ui_small, *f_title, *f_menu;
extern int  shell_glass_group(Canvas *c, const ShapeGroup *g,
                              const GlassOptics *o);
extern void shell_glass_shadow(Canvas *c, double x, double y, double w,
                               double h, double r, double spread, double a);

#define INS_FOOTER_H 62

/* ------------------------------------------------------------------ draw */

static void t(Canvas *c, XftFont *f, const char *s, int x, int y,
              uint32_t rgb, double a) {
    gfx_text_topleft(c, f, s, x, y, rgb, a);
}

static void t_center(Canvas *c, XftFont *f, const char *s, double x, double w,
                     int y, uint32_t rgb, double a) {
    t(c, f, s, (int)(x + (w - gfx_text_width(f, s)) / 2), y, rgb, a);
}

static void draw_button(Canvas *c, double bx, double by, double bw, double bh,
                        const char *label, int primary, int hover, int enabled) {
    if (!enabled) {
        cv_round_rect(c, bx, by, bw, bh, 9, C_BLACK, 0.10);
        t_center(c, f_ui, label, bx, bw, (int)by + 9, C_TEXT, 0.34);
        return;
    }
    if (primary) {
        cv_round_rect(c, bx, by, bw, bh, 9, C_ACCENT, hover ? 1.0 : 0.90);
        /* A specular cap, consistent with every other raised surface. */
        cv_round_rect(c, bx, by, bw, bh * 0.5, 9, C_WHITE, 0.16);
        t_center(c, f_ui, label, bx, bw, (int)by + 9, C_WHITE, 0.99);
    } else {
        cv_round_rect(c, bx, by, bw, bh, 9, C_WHITE, hover ? 0.62 : 0.42);
        t_center(c, f_ui, label, bx, bw, (int)by + 9, C_TEXT, 0.90);
    }
}

static const char *page_title(InsPage p) {
    switch (p) {
    case INS_PAGE_WELCOME: return "Install Anything OS";
    case INS_PAGE_DISK:    return "Choose a disk";
    case INS_PAGE_CONFIRM: return "Confirm";
    case INS_PAGE_INSTALL: return "Installing";
    case INS_PAGE_DONE:    return "Installation complete";
    case INS_PAGE_FAILED:  return "Installation failed";
    }
    return "";
}

static const char *step_name(InsStep s) {
    switch (s) {
    case INS_STEP_PARTITION:  return "Partitioning";
    case INS_STEP_FORMAT:     return "Formatting";
    case INS_STEP_COPY:       return "Copying the system";
    case INS_STEP_BOOTLOADER: return "Installing the bootloader";
    case INS_STEP_DONE:       return "Finished";
    default: return "";
    }
}

void ins_draw(Canvas *c, const Installer *in, int sw, int sh) {
    double x, y, w, h;
    ins_rect(sw, sh, &x, &y, &w, &h);

    shell_glass_shadow(c, x, y + 12, w, h, 20, 34, 0.55);

    ShapeGroup pg;
    sh_installer_panel(&pg, x, y, w, h, INS_FOOTER_H);
    GlassOptics po = OPT_WINDOW;
    po.alpha = 0.97;
    shell_glass_group(c, &pg, &po);

    /* Rim highlight: one hairline along the top, matching the rest of the
     * system, so the installer is visibly part of the same desktop. */
    cv_hline(c, x + 22, y + 1, w - 44, C_WHITE, 0.55);

    t(c, f_title, page_title(in->page), (int)x + 30, (int)y + 24,
      C_TEXT, 0.97);

    /* A step counter on the right of the header, so the user knows how much
     * is left rather than guessing from the page name. */
    {
        char buf[64];
        int n = 0;
        switch (in->page) {
        case INS_PAGE_WELCOME: n = 1; break;
        case INS_PAGE_DISK:    n = 2; break;
        case INS_PAGE_CONFIRM: n = 3; break;
        case INS_PAGE_INSTALL: n = 4; break;
        default: n = 4; break;
        }
        snprintf(buf, sizeof buf, "Step %d of 4", n);
        t(c, f_ui_small, buf,
          (int)(x + w - 30 - gfx_text_width(f_ui_small, buf)),
          (int)y + 30, C_DIM, 0.90);
    }
    cv_hline(c, x + 30, y + 56, w - 60, C_BLACK, 0.10);

    double cy = y + 78;

    switch (in->page) {
    case INS_PAGE_WELCOME: {
        t(c, f_ui, "This will install Anything OS on this computer.",
          (int)x + 30, (int)cy, C_TEXT, 0.92);
        t(c, f_ui_small, "The installer writes to a disk you choose and can "
                         "destroy its contents.", (int)x + 30, (int)cy + 26,
          C_TEXT, 0.70);
        t(c, f_ui_small, "Nothing is written until you confirm on the next "
                         "pages.", (int)x + 30, (int)cy + 46, C_TEXT, 0.70);
        t(c, f_ui_small, "A backup of anything important is a good idea.",
          (int)x + 30, (int)cy + 76, C_DIM, 0.85);
        break;
    }

    case INS_PAGE_DISK: {
        t(c, f_ui_small, "Disks found on this computer",
          (int)x + 30, (int)(cy), C_DIM, 0.90);

        double lx = x + 28, lw = w - 56;
        double ly = y + 108, rh = 58, gap = 10;

        if (in->ndisks == 0) {
            t(c, f_ui, "No installable disk was found.",
              (int)x + 30, (int)ly + 10, C_TEXT, 0.92);
            t(c, f_ui_small, "Check that a disk is attached, then reopen this "
                             "page.", (int)x + 30, (int)ly + 34, C_DIM, 0.90);
        }

        ShapeGroup rg;
        sh_installer_rows(&rg, lx, ly, lw, in->ndisks * rh +
                          (in->ndisks > 0 ? (in->ndisks - 1) * gap : 0),
                          in->ndisks, gap);
        if (in->ndisks > 0) {
            GlassOptics ro = OPT_WIDGET;
            ro.alpha = 0.55;
            shell_glass_group(c, &rg, &ro);
        }

        int i;
        for (i = 0; i < in->ndisks; i++) {
            const InsDisk *d = &in->disks[i];
            double ry = ly + i * (rh + gap);
            int sel = (i == in->selected);
            int hov = (i == in->hover_disk);

            if (sel)
                cv_round_rect(c, lx, ry, lw, rh, 12, C_ACCENT, 0.92);
            else if (hov)
                cv_round_rect(c, lx, ry, lw, rh, 12, C_WHITE, 0.34);

            /* Selection dot, so the choice is legible without relying on the
             * fill colour alone. */
            cv_circle(c, lx + 26, ry + rh / 2, 7,
                      sel ? C_WHITE : 0xC7C7CC, sel ? 0.98 : 1.0);
            if (sel)
                cv_circle(c, lx + 26, ry + rh / 2, 3.2, C_ACCENT, 1.0);

            t(c, f_ui, d->model, (int)lx + 46, (int)ry + 11,
              sel ? C_WHITE : C_TEXT, sel ? 0.99 : 0.94);

            char sub[128];
            snprintf(sub, sizeof sub, "%s   %.1f GB%s", d->path, d->size_gb,
                     d->removable ? "   removable" : "");
            t(c, f_ui_small, sub, (int)lx + 46, (int)ry + 33,
              sel ? C_WHITE : C_DIM, sel ? 0.92 : 0.88);
        }
        break;
    }

    case INS_PAGE_CONFIRM: {
        if (in->selected >= 0 && in->selected < in->ndisks) {
            const InsDisk *d = &in->disks[in->selected];
            char buf[256];
            snprintf(buf, sizeof buf, "Everything on %s will be erased.",
                     d->path);
            t(c, f_ui, buf, (int)x + 30, (int)cy, 0xE03131, 0.98);
            snprintf(buf, sizeof buf, "%s   %.1f GB", d->model, d->size_gb);
            t(c, f_ui_small, buf, (int)x + 30, (int)cy + 26, C_TEXT, 0.85);
        }
        t(c, f_ui_small, "Type the word below to enable the install button.",
          (int)x + 30, (int)cy + 58, C_TEXT, 0.80);

        /* The gate: an obvious field, and the word spelled out next to it so
         * it is a deliberate act rather than a memorised one. */
        double fx = x + 30, fy = cy + 82, fw = 260, fh = 40;
        cv_round_rect(c, fx, fy, fw, fh, 10, C_WHITE, 0.55);
        cv_round_rect(c, fx, fy, fw, fh, 10, C_BLACK, 0.10);
        if (in->armed)
            cv_round_rect(c, fx, fy, fw, fh, 10, 0x2F9E44, 0.55);

        t(c, f_ui, in->typed[0] ? in->typed : "type here",
          (int)fx + 14, (int)fy + 11, C_TEXT,
          in->typed[0] ? 0.95 : 0.34);

        t(c, f_ui_small, ins_confirm_word(), (int)(fx + fw + 16),
          (int)fy + 13, C_TEXT, 0.70);

        if (in->armed)
            t(c, f_ui_small, "Confirmed. This cannot be undone.",
              (int)x + 30, (int)(fy + fh + 14), 0x2F9E44, 0.95);
        break;
    }

    case INS_PAGE_INSTALL: {
        t(c, f_ui, in->status[0] ? in->status : "Starting...",
          (int)x + 30, (int)cy, C_TEXT, 0.94);

        /* Overall progress: completed steps plus the fraction of this one. */
        double frac = ((double)(in->step - 1) + in->progress) /
                      (double)(INS_STEP_COUNT - 2);
        if (frac < 0) frac = 0;
        if (frac > 1) frac = 1;

        double tx = x + 30, ty = cy + 40, tw = w - 60, th = 10;
        ShapeGroup trk;
        sh_installer_track(&trk, tx, ty, tw, th);
        GlassOptics to = OPT_WIDGET;
        to.alpha = 0.35;
        shell_glass_group(c, &trk, &to);
        cv_round_rect(c, tx, ty, tw, th, th / 2, C_BLACK, 0.16);
        if (frac > 0.001)
            cv_round_rect(c, tx, ty, tw * frac, th, th / 2, C_ACCENT, 0.95);
        cv_hline(c, (int)tx + 4, (int)(ty + 1), (int)(tw - 8), C_WHITE, 0.35);

        char pct[32];
        snprintf(pct, sizeof pct, "%d%%", (int)(frac * 100 + 0.5));
        t(c, f_ui_small, pct,
          (int)(x + w - 30 - gfx_text_width(f_ui_small, pct)),
          (int)(ty + 22), C_TEXT, 0.85);

        /* The step list, with the current one marked. */
        int i;
        double ly = ty + 52;
        for (i = INS_STEP_PARTITION; i < INS_STEP_COUNT; i++) {
            int done = (i < (int)in->step);
            int now  = (i == (int)in->step);
            double ry = ly + (i - 1) * 26;
            cv_circle(c, x + 36, ry + 6, 4.5,
                      done ? 0x2F9E44 : (now ? C_ACCENT : 0xC7C7CC), 1.0);
            t(c, f_ui_small, step_name((InsStep)i), (int)x + 50, (int)ry,
              C_TEXT, done ? 0.92 : (now ? 0.92 : 0.45));
        }
        break;
    }

    case INS_PAGE_DONE: {
        t(c, f_ui, in->result[0] ? in->result : "The system was installed.",
          (int)x + 30, (int)cy, C_TEXT, 0.95);
        t(c, f_ui_small, "Remove the installation medium and reboot.",
          (int)x + 30, (int)cy + 28, C_TEXT, 0.80);
        break;
    }

    case INS_PAGE_FAILED: {
        t(c, f_ui, "The installation stopped.", (int)x + 30, (int)cy,
          0xE03131, 0.98);
        if (in->failed_step != INS_STEP_NONE)
            t(c, f_ui_small, step_name((InsStep)in->failed_step),
              (int)x + 30, (int)cy + 26, C_TEXT, 0.85);

        /* The tool's own words, not a paraphrase: this is what someone needs
         * to fix the problem or report it. */
        double ex = x + 30, ey = cy + 52, ew = w - 60, eh = 190;
        cv_round_rect(c, ex, ey, ew, eh, 10, C_BLACK, 0.10);
        const char *p = in->error;
        int line = 0;
        while (*p && line < 9) {
            const char *nl = strchr(p, '\n');
            int len = nl ? (int)(nl - p) : (int)strlen(p);
            char buf[256];
            if (len > (int)sizeof buf - 1) len = sizeof buf - 1;
            memcpy(buf, p, len);
            buf[len] = 0;
            t(c, f_ui_small, buf, (int)ex + 12, (int)ey + 12 + line * 18,
              C_TEXT, 0.86);
            line++;
            if (!nl) break;
            p = nl + 1;
        }
        break;
    }
    }

    /* Footer separator and buttons. */
    cv_hline(c, x + 1, y + h - INS_FOOTER_H, w - 2, C_BLACK, 0.12);

    int nbtn = 0;
    int ids[5];
    switch (in->page) {
    case INS_PAGE_WELCOME: ids[nbtn++] = INS_BTN_NEXT; break;
    case INS_PAGE_DISK:    ids[nbtn++] = INS_BTN_BACK; ids[nbtn++] = INS_BTN_NEXT; break;
    case INS_PAGE_CONFIRM: ids[nbtn++] = INS_BTN_BACK; ids[nbtn++] = INS_BTN_INSTALL; break;
    case INS_PAGE_DONE:    ids[nbtn++] = INS_BTN_REBOOT; break;
    case INS_PAGE_FAILED:  ids[nbtn++] = INS_BTN_BACK; break;
    default: break;
    }

    int i;
    for (i = 0; i < nbtn; i++) {
        double bx, by, bw, bh;
        ins_button_rect(sw, sh, ids[i], &bx, &by, &bw, &bh);
        const char *label = "Continue";
        int primary = 0, enabled = 1;
        switch (ids[i]) {
        case INS_BTN_BACK:    label = "Back"; break;
        case INS_BTN_NEXT:    label = "Continue"; primary = 1;
                              if (in->page == INS_PAGE_DISK && in->selected < 0)
                                  enabled = 0;
                              break;
        case INS_BTN_INSTALL: label = "Erase and Install"; primary = 1;
                              enabled = in->armed;
                              break;
        case INS_BTN_REBOOT:  label = "Reboot"; primary = 1; break;
        default: break;
        }
        draw_button(c, bx, by, bw, bh, label, primary,
                    in->hover_button == ids[i], enabled);
    }
}

