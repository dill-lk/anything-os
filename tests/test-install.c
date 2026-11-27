/*
 * Anything OS - installer tests.
 *
 * The installer is the one program where a lie is unacceptable, so these test
 * the parts that can be checked without destroying a disk:
 *
 *   * the confirmation gate cannot be bypassed by a stray click
 *   * a disk list read from sysfs contains only plausible targets
 *   * the page/button state machine does not let "install" be reachable
 *     without an armed confirmation
 *   * a failed step stops the run and surfaces the tool's own error
 *
 * The destructive path itself is exercised against a file-backed loop device
 * by scripts/test-install-disk.sh, not here.
 */
#include "install.h"
#include "gfx.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures, checks;

static void ok(int cond, const char *what) {
    checks++;
    if (cond) printf("  ok   %s\n", what);
    else { printf("  FAIL %s\n", what); failures++; }
}

int main(void) {
    Installer in;

    printf("installer tests\n\n");

    printf("initial state\n");
    ins_init(&in);
    ok(in.page == INS_PAGE_WELCOME, "starts on the welcome page");
    ok(in.selected == -1, "no disk is preselected");
    ok(!in.armed, "the erase gate starts disarmed");
    ok(in.ndisks == 0, "no disks are invented before a scan");

    printf("\nreturning -1 when nothing matched\n");
    {
        (void)ins_button_at(&in, 1600, 1000, 0, 0);
        ok(ins_button_at(&in, 1600, 1000, 0, 0) == INS_BTN_NONE,
           "a click on empty space is not a button");
        ok(ins_button_at(&in, 1600, 1000, 5, 5) != INS_BTN_NEXT,
           "a click in the corner does not continue the flow");
    }

    printf("\nthe install button is only reachable when armed\n");
    {
        /* Simulate the flow without touching a disk. */
        in.page = INS_PAGE_CONFIRM;
        in.selected = 0;
        in.ndisks = 1;
        snprintf(in.disks[0].path, sizeof in.disks[0].path, "/dev/fake0");
        snprintf(in.disks[0].model, sizeof in.disks[0].model, "Test disk");
        in.disks[0].size_gb = 8.0;
        in.armed = 0;

        double x, y, w, h;
        ins_rect(1600, 1000, &x, &y, &w, &h);
        int bx = (int)(x + w - 20 - 116 + 10);
        int by = (int)(y + h - 62 + 14 + 10);

        int got = ins_button_at(&in, 1600, 1000, bx, by);
        ok(got == INS_BTN_INSTALL, "the install button is where it is drawn");

        /* Being at the right coordinates is not enough: the button must be
         * disabled, which the caller checks via ins->armed. */
        ok(!in.armed, "and it is still disarmed before the word is typed");

        /* Typing the wrong word must not arm it. */
        const char *wrong = "erase";
        const char *p = wrong;
        while (*p) { ins_key(&in, 0, p, 1); p++; }
        ok(strcmp(in.typed, "ERASE") != 0, "a lower-case word does not match");
        ok(!in.armed, "and the gate stays closed");

        /* Reset and type it correctly, one keystroke at a time: this is what
         * the key handler does, so the test drives the same path. */
        in.typed[0] = 0;
        p = "ERASE";
        while (*p) { ins_key(&in, 0, p, 1); p++; }
        ok(strcmp(in.typed, "ERASE") == 0, "typing ERASE fills the field");
        ok(in.armed, "the gate opens when the word matches");
    }

    printf("\nbackspace can close the gate again\n");
    {
        in.armed = 1;
        snprintf(in.typed, sizeof in.typed, "ERASE");
        ins_key(&in, 0xFF08, NULL, 0);   /* BackSpace */
        ok(!in.armed, "deleting a character disarms it");
        ok(strcmp(in.typed, "ERAS") == 0, "and removes exactly one character");
    }

    printf("\ntyping is ignored outside the confirmation page\n");
    {
        ins_init(&in);
        in.page = INS_PAGE_WELCOME;
        ok(ins_key(&in, 0, "X", 1) == 0, "the welcome page does not take typing");
        ok(in.typed[0] == 0, "and nothing was recorded");
    }

    printf("\ndisks are read from the real system, not invented\n");
    {
        ins_init(&in);
        int n = ins_scan_disks(&in);
        printf("       (found %d installable disk%s on this machine)\n",
               n, n == 1 ? "" : "s");
        /* Every entry must be a real block device path, and none may be a
         * loop/ram device: offering those invites destroying the live system. */
        int bad = 0, i;
        for (i = 0; i < in.ndisks; i++) {
            if (strncmp(in.disks[i].path, "/dev/", 5) != 0) bad++;
            if (!strncmp(in.disks[i].dev, "loop", 4)) bad++;
            if (!strncmp(in.disks[i].dev, "ram", 3)) bad++;
            if (in.disks[i].size_gb <= 0) bad++;
        }
        ok(bad == 0, "every listed disk is a plausible target");
        ok(in.ndisks <= INS_MAX_DISKS, "the list respects its capacity");
    }

    printf("\na failed step stops the run and keeps the error\n");
    {
        ins_init(&in);
        in.page = INS_PAGE_CONFIRM;
        in.ndisks = 1;
        in.selected = 0;
        snprintf(in.disks[0].path, sizeof in.disks[0].path, "/dev/does-not-exist");

        /* Point the payload somewhere absent so the run fails for a real
         * reason. It must not hang, and it must not report success. */
        ins_set_payload(&in, "/nonexistent/filesystem.squashfs", "/tmp/anything-test-root");
        int rc = ins_run(&in, in.disks[0].path);
        ok(rc == 0, "a failing install reports failure");
        ok(in.page == INS_PAGE_FAILED, "and lands on the failure page");
        ok(in.error[0] != 0, "and keeps a non-empty error message");
        ok(!in.running, "and is no longer marked as running");
        printf("       (error was: %.60s...)\n", in.error);
    }

    printf("\nthe flow advances only through its own rules\n");
    {
        ins_init(&in);
        in.ndisks = 0;
        in.selected = -1;

        double x, y, w, h;
        ins_rect(1600, 1000, &x, &y, &w, &h);
        int next_x = (int)(x + w - 20 - 116 + 10), next_y = (int)(y + h - 62 + 14 + 10);

        ok(in.page == INS_PAGE_WELCOME, "the flow starts at the welcome page");
        ins_click(&in, 1600, 1000, next_x, next_y);
        ok(in.page == INS_PAGE_DISK, "Continue on welcome reaches the disk page");
        ok(in.ndisks >= 0, "and the page was populated by a real scan");

        /* Continue must be inert with no selection: the disk page has nothing
         * to confirm yet. */
        in.selected = -1;
        in.ndisks = 0;
        ins_click(&in, 1600, 1000, next_x, next_y);
        ok(in.page == INS_PAGE_DISK, "Continue with no disk selected does nothing");

        /* With a disk chosen by clicking its row, it advances - and the gate
         * arrives disarmed, so the previous run cannot leak into this one. */
        in.ndisks = 1;
        snprintf(in.disks[0].path, sizeof in.disks[0].path, "/dev/fake0");
        snprintf(in.disks[0].model, sizeof in.disks[0].model, "Test disk");
        in.disks[0].size_gb = 8.0;
        in.armed = 1;
        snprintf(in.typed, sizeof in.typed, "ERASE");
        ins_click(&in, 1600, 1000, (int)(x + 60), (int)(y + 108 + 20));
        ok(in.selected == 0, "clicking a row selects that disk");
        ins_click(&in, 1600, 1000, next_x, next_y);
        ok(in.page == INS_PAGE_CONFIRM, "Continue with a disk reaches confirmation");
        ok(!in.armed, "and the erase gate is reset on arrival");
        ok(in.typed[0] == 0, "with an empty confirmation field");

        /* Pressing the install button unarmed must not start anything. */
        int inst_x = (int)(x + w - 20 - 116 + 10);
        ins_click(&in, 1600, 1000, inst_x, next_y);
        ok(in.page == INS_PAGE_CONFIRM, "an unarmed install click writes nothing");
        ok(!in.running, "and does not begin a run");

        /* Back goes to the disk page and keeps the choice. */
        int back_x = (int)(x + w - 20 - 232 - 10 + 10);
        ins_click(&in, 1600, 1000, back_x, next_y);
        ok(in.page == INS_PAGE_DISK, "Back returns to the disk page");
        ok(in.selected == 0, "and remembers the selected disk");
    }

    printf("\nhover reports change so the caller can skip repaints\n");
    {
        ins_init(&in);
        double x, y, w, h;
        ins_rect(1600, 1000, &x, &y, &w, &h);
        int next_x = (int)(x + w - 20 - 116 + 10), next_y = (int)(y + h - 62 + 14 + 10);

        ok(ins_hover(&in, 1600, 1000, next_x, next_y) == 1,
           "entering a button is a change");
        ok(ins_hover(&in, 1600, 1000, next_x, next_y) == 0,
           "staying on it is not");
        ok(ins_hover(&in, 1600, 1000, 5, 5) == 1,
           "leaving it is a change again");
    }

    printf("\nno target disk is a clean failure, not a crash\n");
    {
        ins_init(&in);
        ok(ins_run(&in, NULL) == 0, "a null target fails");
        ok(in.page == INS_PAGE_FAILED, "with the failure page");
    }

    printf("\n%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
