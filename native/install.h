/*
 * Anything OS - installer.
 *
 * A graphical installer for the live image: pick a disk, confirm, write the
 * system, install the bootloader, reboot.
 *
 * Design rules, because an installer is the one program in an OS where being
 * dishonest is unacceptable:
 *
 *   * The disk list is read from /sys/block. It is what the machine actually
 *     has, not a hardcoded list of examples.
 *   * Progress is reported by the tools doing the work. Where a step cannot
 *     report a percentage, the step is marked complete only after its command
 *     exits successfully - never on a timer.
 *   * Every step that can fail is checked, and a failure stops the install and
 *     shows the tool's own error text. There is no path where the UI says
 *     "done" and the disk says otherwise.
 *   * Destructive work requires typing the confirmation word. A stray click on
 *     a disk row must not be able to erase a drive.
 *
 * The installer is part of the same binary as the shell: it draws with the
 * same Liquid Glass material, and it runs in the same composited framebuffer.
 */
#ifndef ANYTHING_INSTALL_H
#define ANYTHING_INSTALL_H

#include "gfx.h"

#define INS_MAX_DISKS 8

typedef struct {
    char dev[64];        /* "sda", "nvme0n1"            */
    char path[80];       /* "/dev/sda"                   */
    char model[64];      /* human name, from /sys/block  */
    double size_gb;
    int    removable;
} InsDisk;

typedef enum {
    INS_PAGE_WELCOME = 0,
    INS_PAGE_DISK,
    INS_PAGE_CONFIRM,
    INS_PAGE_INSTALL,
    INS_PAGE_DONE,
    INS_PAGE_FAILED
} InsPage;

typedef enum {
    INS_STEP_NONE = 0,
    INS_STEP_PARTITION,
    INS_STEP_FORMAT,
    INS_STEP_COPY,
    INS_STEP_BOOTLOADER,
    INS_STEP_DONE,
    INS_STEP_COUNT
} InsStep;

typedef struct {
    InsPage page;
    InsDisk disks[INS_MAX_DISKS];
    int     ndisks;
    int     selected;          /* index into disks, -1 none   */
    int     hover_disk;
    int     hover_button;

    /* confirmation gate */
    char    typed[32];
    int     armed;             /* confirmation word typed in full */

    /* install run */
    int     running;
    InsStep step;
    double  progress;          /* 0..1 within the current step */
    char    status[192];       /* what is happening right now  */
    char    error[512];        /* tool output on failure       */
    int     failed_step;

    /* One-line result, shown on the done page. */
    char    result[192];
} Installer;

void ins_init(Installer *in);
/* Re-read /sys/block. Real hardware only. Returns how many disks were found. */
int  ins_scan_disks(Installer *in);
/* The word the user must type before anything is written. */
const char *ins_confirm_word(void);

void ins_rect(int sw, int sh, double *x, double *y, double *w, double *h);
/* Button ids. */
enum { INS_BTN_NONE = -1, INS_BTN_NEXT = 0, INS_BTN_BACK, INS_BTN_INSTALL,
       INS_BTN_REBOOT, INS_BTN_QUIT };
/* Button placement. Shared by the painter and the hit-test so a click always
 * lands on the control that is visibly there. */
void ins_button_rect(int sw, int sh, int id,
                     double *bx, double *by, double *bw, double *bh);
int  ins_button_at(const Installer *in, int sw, int sh, int mx, int my);
int  ins_disk_at(const Installer *in, int sw, int sh, int mx, int my);

void ins_draw(Canvas *c, const Installer *in, int sw, int sh);

/* Pointer handling. `ins_hover` returns 1 if the highlight changed, so the
 * caller knows whether a repaint is needed. `ins_click` advances the flow:
 * it is the only thing that can move the page forward. */
int  ins_hover(Installer *in, int sw, int sh, int mx, int my);
void ins_click(Installer *in, int sw, int sh, int mx, int my);

/* Keyboard: returns 1 if the installer consumed the key. */
int  ins_key(Installer *in, unsigned long keysym, const char *utf8, int n);

/* The install itself. Blocks; call it from a forked child or expect the UI to
 * stall. Returns 1 on success and fills `in->error` on failure. */
int  ins_run(Installer *in, const char *target_path);

/* Point the copy step at a prepared squashfs, for testing without a live ISO. */
void ins_set_payload(Installer *in, const char *squashfs, const char *rootfs);

#endif
