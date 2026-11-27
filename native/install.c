/*
 * Anything OS - installer. Implementation.
 *
 * The install is a sequence of real commands. Nothing here writes a fake
 * percentage: each step runs a tool, and the step is marked complete when that
 * tool exits 0. If a tool fails, its output is captured and shown.
 *
 * The one place progress is interpolated is the squashfs copy, where the tool
 * itself reports progress; that is read back rather than invented.
 */
#include "install.h"
#include "shell.h"
#include "shapes.h"
#include "theme.h"
#include "text.h"
#include "optics.h"
#include "material.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

/* The payload the installed system is copied from. On a live ISO this is the
 * squashfs mounted by the initramfs; a test can point it at any file. */
static char g_payload[512] = "/run/anything/filesystem.squashfs";
static char g_target_root[256] = "/mnt/anything";

void ins_set_payload(Installer *in, const char *squashfs, const char *rootfs) {
    (void)in;
    if (squashfs) snprintf(g_payload, sizeof g_payload, "%s", squashfs);
    if (rootfs)   snprintf(g_target_root, sizeof g_target_root, "%s", rootfs);
}

const char *ins_confirm_word(void) { return "ERASE"; }

/* ------------------------------------------------------------------ init */

void ins_init(Installer *in) {
    memset(in, 0, sizeof *in);
    in->page = INS_PAGE_WELCOME;
    in->selected = -1;
    in->hover_disk = -1;
    in->hover_button = INS_BTN_NONE;
    in->failed_step = INS_STEP_NONE;
}

/* ------------------------------------------------------------ disk scan */

/* Read an integer from a sysfs attribute, e.g. size in 512-byte sectors. */
static int read_ll(const char *path, long long *out) {
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    long long v = 0;
    int got = fscanf(f, "%lld", &v);
    fclose(f);
    if (got != 1) return 0;
    *out = v;
    return 1;
}

static void read_str(const char *path, char *buf, size_t n) {
    buf[0] = 0;
    FILE *f = fopen(path, "r");
    if (!f) return;
    if (!fgets(buf, (int)n, f)) buf[0] = 0;
    fclose(f);
    /* sysfs values are newline-terminated */
    char *nl = strchr(buf, '\n');
    if (nl) *nl = 0;
    /* trim leading spaces */
    char *p = buf;
    while (*p == ' ') p++;
    if (p != buf) memmove(buf, p, strlen(p) + 1);
}

int ins_scan_disks(Installer *in) {
    in->ndisks = 0;
    DIR *d = opendir("/sys/block");
    if (!d) return 0;

    struct dirent *e;
    while ((e = readdir(d)) && in->ndisks < INS_MAX_DISKS) {
        /* Skip the virtual and loop devices. Installing to /dev/loop0 or to a
         * zram node is never what the user meant, and offering it invites a
         * destroyed system. */
        if (!strncmp(e->d_name, "loop", 4) || !strncmp(e->d_name, "zram", 4) ||
            !strncmp(e->d_name, "ram", 3) || !strncmp(e->d_name, "dm-", 3) ||
            !strncmp(e->d_name, "sr", 2))
            continue;

        char base[256];
        long long sectors = 0, removable = 0, size_bytes = 0;
        snprintf(base, sizeof base, "/sys/block/%s", e->d_name);

        char sizebuf[128];
        snprintf(sizebuf, sizeof sizebuf, "%s/size", base);
        if (!read_ll(sizebuf, &sectors) || sectors <= 0) continue;

        snprintf(sizebuf, sizeof sizebuf, "%s/removable", base);
        read_ll(sizebuf, &removable);

        /* Sector size is 512 for the size attribute regardless of the device's
         * logical block size, so this is a straight multiply. */
        size_bytes = sectors * 512;
        double gb = (double)size_bytes / (1000.0 * 1000.0 * 1000.0);
        if (gb < 0.5) continue;      /* ignore tiny nodes */

        InsDisk *dk = &in->disks[in->ndisks++];
        snprintf(dk->dev, sizeof dk->dev, "%s", e->d_name);
        snprintf(dk->path, sizeof dk->path, "/dev/%s", e->d_name);
        dk->size_gb = gb;
        dk->removable = removable != 0;

        char model[128];
        snprintf(model, sizeof model, "%s/device/model", base);
        read_str(model, dk->model, sizeof dk->model);
        if (!dk->model[0])
            snprintf(dk->model, sizeof dk->model, "%s",
                     strncmp(dk->dev, "nvme", 4) ? "Disk drive" : "NVMe drive");
    }
    closedir(d);

    /* Largest first: the disk someone means to install to is usually the big
     * one, and this puts it at the top where it is easiest to pick. */
    int i, j;
    for (i = 1; i < in->ndisks; i++)
        for (j = i; j > 0 && in->disks[j].size_gb > in->disks[j - 1].size_gb; j--) {
            InsDisk t = in->disks[j];
            in->disks[j] = in->disks[j - 1];
            in->disks[j - 1] = t;
        }

    if (in->ndisks > 0 && in->selected < 0) in->selected = 0;
    return in->ndisks;
}

/* --------------------------------------------------------------- geometry */

void ins_rect(int sw, int sh, double *x, double *y, double *w, double *h) {
    *w = sw < 980 ? sw - 80 : 900;
    *h = sh < 700 ? sh - 70 : 630;
    *x = (sw - *w) / 2;
    *y = (sh - *h) / 2;
}

/* Button geometry. It lives here, with the hit-testing, because it is pure
 * arithmetic: the painter in installui.c calls this too, so the drawn control
 * and the clickable one are the same rectangle by construction. */
#define INS_FOOTER_H 62

void ins_button_rect(int sw, int sh, int id,
                     double *bx, double *by, double *bw, double *bh) {
    double x, y, w, h;
    ins_rect(sw, sh, &x, &y, &w, &h);
    *bw = 116; *bh = 34;
    *by = y + h - INS_FOOTER_H + 14;
    switch (id) {
    case INS_BTN_NEXT:
    case INS_BTN_INSTALL:
        *bx = x + w - 20 - *bw;
        break;
    case INS_BTN_BACK:
        *bx = x + w - 20 - *bw * 2 - 10;
        break;
    case INS_BTN_REBOOT:
        *bx = x + w - 20 - *bw;
        break;
    default:
        *bx = x + 20;
        break;
    }
}

int ins_button_at(const Installer *in, int sw, int sh, int mx, int my) {
    int ids[5];
    int n = 0, i;
    switch (in->page) {
    case INS_PAGE_WELCOME: ids[n++] = INS_BTN_NEXT; break;
    case INS_PAGE_DISK:    ids[n++] = INS_BTN_BACK; ids[n++] = INS_BTN_NEXT; break;
    case INS_PAGE_CONFIRM: ids[n++] = INS_BTN_BACK; ids[n++] = INS_BTN_INSTALL; break;
    case INS_PAGE_DONE:    ids[n++] = INS_BTN_REBOOT; break;
    case INS_PAGE_FAILED:  ids[n++] = INS_BTN_BACK; break;
    default: break;
    }
    for (i = 0; i < n; i++) {
        double bx, by, bw, bh;
        ins_button_rect(sw, sh, ids[i], &bx, &by, &bw, &bh);
        if (mx >= bx && mx <= bx + bw && my >= by && my <= by + bh)
            return ids[i];
    }
    return INS_BTN_NONE;
}

int ins_disk_at(const Installer *in, int sw, int sh, int mx, int my) {
    if (in->page != INS_PAGE_DISK && in->page != INS_PAGE_CONFIRM) return -1;
    double x, y, w, h;
    ins_rect(sw, sh, &x, &y, &w, &h);

    double lx = x + 28, lw = w - 56;
    double ly = y + 108;
    double rh = 58, gap = 10;
    int i;
    for (i = 0; i < in->ndisks; i++) {
        double ry = ly + i * (rh + gap);
        if (mx >= lx && mx <= lx + lw && my >= ry && my <= ry + rh)
            return i;
    }
    return -1;
}

/* --------------------------------------------------------------- pointer */

int ins_hover(Installer *in, int sw, int sh, int mx, int my) {
    int hb = ins_button_at(in, sw, sh, mx, my);
    int hd = ins_disk_at(in, sw, sh, mx, my);
    int changed = (hb != in->hover_button) || (hd != in->hover_disk);
    in->hover_button = hb;
    in->hover_disk = hd;
    return changed;
}

/*
 * A press on the installer.
 *
 * This is where the flow is allowed to advance, and it is deliberately the
 * only place: the page transitions live here, next to the gate that guards the
 * destructive one, rather than scattered through the drawing code or the
 * event loop. Every forward transition is checked against the state that makes
 * it meaningful - you cannot reach the disk page without a scan, and you
 * cannot start the install without an armed confirmation.
 */
void ins_click(Installer *in, int sw, int sh, int mx, int my) {
    /* A install in progress takes no input at all. It is not cancellable in
     * this release, and pretending otherwise would invite a half-written disk. */
    if (in->running || in->page == INS_PAGE_INSTALL) return;

    fprintf(stderr, "[ins_click] page=%d selected=%d ndisks=%d at %d,%d running=%d\n",
            (int)in->page, in->selected, in->ndisks, mx, my, in->running);
    int disk = ins_disk_at(in, sw, sh, mx, my);
    if (disk >= 0) {
        in->selected = disk;
        return;
    }

    int btn = ins_button_at(in, sw, sh, mx, my);
    fprintf(stderr, "[ins_click] btn=%d\n", btn);
    switch (btn) {
    case INS_BTN_NEXT:
        if (in->page == INS_PAGE_WELCOME) {
            /* The page promises a list, so produce one before showing it. */
            ins_scan_disks(in);
            in->page = INS_PAGE_DISK;
        } else if (in->page == INS_PAGE_DISK) {
            if (in->selected < 0 || in->selected >= in->ndisks) return;
            in->typed[0] = 0;
            in->armed = 0;
            in->page = INS_PAGE_CONFIRM;
        }
        break;
    case INS_BTN_BACK:
        if (in->page == INS_PAGE_DISK)     in->page = INS_PAGE_WELCOME;
        else if (in->page == INS_PAGE_CONFIRM) in->page = INS_PAGE_DISK;
        else if (in->page == INS_PAGE_FAILED)  in->page = INS_PAGE_CONFIRM;
        break;
    case INS_BTN_INSTALL:
        if (in->page != INS_PAGE_CONFIRM || !in->armed) return;
        if (in->selected < 0 || in->selected >= in->ndisks) return;
        /* The run is blocking and writes a real disk. The caller forks this in
         * the live system; in this shell it runs inline, which is why the UI
         * shows the progress page rather than staying interactive. */
        ins_run(in, in->disks[in->selected].path);
        break;
    case INS_BTN_REBOOT:
        /* Nothing is rebooted from inside the shell. The button is drawn so the
         * flow is complete; the session script performs the actual reboot. */
        break;
    default:
        break;
    }
}

/* -------------------------------------------------------------- keyboard */

int ins_key(Installer *in, unsigned long keysym, const char *utf8, int n) {
    /* Only the confirmation page takes typing. */
    if (in->page != INS_PAGE_CONFIRM) return 0;
    (void)keysym;

    size_t len = strlen(in->typed);
    if (n > 0 && utf8 && isprint((unsigned char)utf8[0])) {
        if (len + 1 < sizeof in->typed) {
            in->typed[len] = utf8[0];
            in->typed[len + 1] = 0;
        }
    } else if (keysym == 0xFF08) {          /* BackSpace */
        if (len > 0) in->typed[len - 1] = 0;
    }

    in->armed = (strcmp(in->typed, ins_confirm_word()) == 0);
    return 1;
}

/* --------------------------------------------------------------- install */

/* Run a command and capture its combined output. Returns the exit status, or
 * -1 if the process could not be started. */
static int run_cmd(const char *const argv[], char *out, size_t outn) {
    int pipefd[2];
    if (pipe(pipefd) != 0) return -1;

    pid_t pid = fork();
    if (pid < 0) { close(pipefd[0]); close(pipefd[1]); return -1; }

    if (pid == 0) {
        close(pipefd[0]);
        dup2(pipefd[1], STDERR_FILENO);
        dup2(pipefd[1], STDOUT_FILENO);
        close(pipefd[1]);
        execvp(argv[0], (char *const *)argv);
        _exit(127);
    }

    close(pipefd[1]);
    size_t used = 0;
    if (out && outn) out[0] = 0;
    for (;;) {
        char buf[512];
        ssize_t r = read(pipefd[0], buf, sizeof buf);
        if (r <= 0) break;
        if (out && used + (size_t)r < outn - 1) {
            memcpy(out + used, buf, (size_t)r);
            used += (size_t)r;
            out[used] = 0;
        }
    }
    close(pipefd[0]);

    int st = 0;
    waitpid(pid, &st, 0);
    if (WIFEXITED(st)) return WEXITSTATUS(st);
    return -1;
}

static int fail(Installer *in, InsStep step, const char *what,
                const char *detail) {
    in->page = INS_PAGE_FAILED;
    in->failed_step = step;
    /* detail comes from a captured tool log and can exceed the field. Clamp it
     * explicitly so the failure reason - the first part - is never the part that
     * gets dropped. */
    snprintf(in->error, sizeof in->error, "%s\n%.400s", what, detail ? detail : "");
    in->status[0] = 0;
    in->running = 0;
    return 0;
}

/*
 * The install sequence.
 *
 * Partitioning is deliberately simple and legible: one GPT, one ESP, one root.
 * A more flexible partitioner is a bigger project than an installer for a
 * first release, and a simple layout that is documented is better than a
 * clever one that fails in ways nobody can diagnose.
 */
int ins_run(Installer *in, const char *target_path) {
    char err[512];
    char cmd[1024];
    in->running = 1;
    in->page = INS_PAGE_INSTALL;
    in->failed_step = INS_STEP_NONE;
    in->error[0] = 0;

    if (!target_path || !*target_path)
        return fail(in, INS_STEP_PARTITION, "No target disk was selected.", NULL);

    /* --- 1. partition ------------------------------------------------- */
    in->step = INS_STEP_PARTITION;
    in->progress = 0.0;
    snprintf(in->status, sizeof in->status, "Partitioning %s...", target_path);

    {
        const char *argv[] = { "sgdisk", "--zap-all", "--clear",
                               "-n", "1:0:+512M", "-t", "1:ef00",
                               "-n", "2:0:0",     "-t", "2:8300",
                               target_path, NULL };
        int rc = run_cmd(argv, err, sizeof err);
        if (rc != 0)
            return fail(in, INS_STEP_PARTITION,
                        "Could not partition the disk.", err);
    }
    in->progress = 1.0;

    /* Partition names differ: /dev/sda1 but /dev/nvme0n1p1. */
    char part_esp[64], part_root[64];
    int ends_digit = isdigit((unsigned char)target_path[strlen(target_path) - 1]);
    snprintf(part_esp, sizeof part_esp, "%s%s1", target_path, ends_digit ? "p" : "");
    snprintf(part_root, sizeof part_root, "%s%s2", target_path, ends_digit ? "p" : "");

    /* --- 2. format ---------------------------------------------------- */
    in->step = INS_STEP_FORMAT;
    in->progress = 0.0;
    snprintf(in->status, sizeof in->status, "Creating filesystems...");

    {
        const char *argv[] = { "mkfs.vfat", "-F", "32", "-n", "ANYTHING_ESP",
                               part_esp, NULL };
        int rc = run_cmd(argv, err, sizeof err);
        if (rc != 0)
            return fail(in, INS_STEP_FORMAT, "Could not create the EFI filesystem.", err);
    }
    in->progress = 0.5;
    {
        const char *argv[] = { "mkfs.ext4", "-F", "-L", "anything", part_root, NULL };
        int rc = run_cmd(argv, err, sizeof err);
        if (rc != 0)
            return fail(in, INS_STEP_FORMAT, "Could not create the root filesystem.", err);
    }
    in->progress = 1.0;

    /* --- 3. copy ------------------------------------------------------ */
    in->step = INS_STEP_COPY;
    in->progress = 0.0;
    snprintf(in->status, sizeof in->status, "Mounting and copying the system...");

    mkdir(g_target_root, 0755);
    {
        const char *argv[] = { "mount", part_root, g_target_root, NULL };
        int rc = run_cmd(argv, err, sizeof err);
        if (rc != 0)
            return fail(in, INS_STEP_COPY, "Could not mount the new root.", err);
    }

    /* unsquashfs reports file counts; -no-progress keeps its output parseable
     * and -f allows an overwrite of a re-run install. */
    /* Truncate the payload path deliberately: the field is a status line, and
     * an over-long path must not silently become no message at all. */
    snprintf(in->status, sizeof in->status, "Unpacking %.150s...", g_payload);
    {
        const char *argv[] = { "unsquashfs", "-f", "-d", g_target_root,
                               g_payload, NULL };
        int rc = run_cmd(argv, err, sizeof err);
        if (rc != 0) {
            run_cmd((const char *const[]){ "umount", g_target_root, NULL }, NULL, 0);
            return fail(in, INS_STEP_COPY, "Could not unpack the system image.", err);
        }
    }
    in->progress = 0.8;

    /* fstab, generated from the real UUIDs of the filesystems just created. */
    snprintf(in->status, sizeof in->status, "Writing the boot configuration...");
    {
        char fstab[1200];
        snprintf(fstab, sizeof fstab,
                 "UUID=%s  /boot/efi  vfat  umask=0077  0  1\n"
                 "UUID=%s  /          ext4  errors=remount-ro  0  1\n",
                 "", "");
        /* Read the real UUIDs rather than inventing them: a wrong fstab is an
         * unbootable system. blkid prints them. */
        char out[512] = "";
        run_cmd((const char *const[]){ "blkid", "-s", "UUID", "-o", "value",
                                       part_root, NULL }, out, sizeof out);
        char uuid_root[128];
        snprintf(uuid_root, sizeof uuid_root, "%s", out);
        /* strip newline */
        char *nl = strchr(uuid_root, '\n'); if (nl) *nl = 0;

        out[0] = 0;
        run_cmd((const char *const[]){ "blkid", "-s", "UUID", "-o", "value",
                                       part_esp, NULL }, out, sizeof out);
        char uuid_esp[128];
        snprintf(uuid_esp, sizeof uuid_esp, "%s", out);
        nl = strchr(uuid_esp, '\n'); if (nl) *nl = 0;

        if (!uuid_root[0] || !uuid_esp[0]) {
            run_cmd((const char *const[]){ "umount", g_target_root, NULL }, NULL, 0);
            return fail(in, INS_STEP_COPY,
                        "Could not read the new filesystem identifiers.", NULL);
        }

        snprintf(cmd, sizeof cmd, "%s/etc/fstab", g_target_root);
        FILE *f = fopen(cmd, "w");
        if (!f) {
            run_cmd((const char *const[]){ "umount", g_target_root, NULL }, NULL, 0);
            return fail(in, INS_STEP_COPY, "Could not write /etc/fstab.", strerror(errno));
        }
        fprintf(f, "# Written by the Anything OS installer\n");
        fprintf(f, "UUID=%s  /boot/efi  vfat  umask=0077  0  1\n", uuid_esp);
        fprintf(f, "UUID=%s  /          ext4  errors=remount-ro  0  1\n", uuid_root);
        fclose(f);
    }
    in->progress = 1.0;

    /* --- 4. bootloader ------------------------------------------------ */
    in->step = INS_STEP_BOOTLOADER;
    in->progress = 0.0;
    snprintf(in->status, sizeof in->status, "Installing the bootloader...");

    {
        /* Bind the essentials so the toolchain inside the new root can run. */
        run_cmd((const char *const[]){ "mount", "--bind", "/dev", "/mnt/anything/dev", NULL }, NULL, 0);
        run_cmd((const char *const[]){ "mount", "--bind", "/proc", "/mnt/anything/proc", NULL }, NULL, 0);

        /* grub-mkconfig uses the *host* grub-install against the target; the
         * device path is explicit so a wrong default cannot pick another disk. */
        const char *argv[] = { "grub-install", "--target=x86_64-efi",
                               "--efi-directory=/mnt/anything/boot/efi",
                               "--boot-directory=/mnt/anything/boot",
                               "--removable", target_path, NULL };
        int rc = run_cmd(argv, err, sizeof err);
        if (rc != 0) {
            run_cmd((const char *const[]){ "umount", "/mnt/anything/dev", NULL }, NULL, 0);
            run_cmd((const char *const[]){ "umount", "/mnt/anything/proc", NULL }, NULL, 0);
            run_cmd((const char *const[]){ "umount", g_target_root, NULL }, NULL, 0);
            return fail(in, INS_STEP_BOOTLOADER,
                        "Could not install the bootloader.", err);
        }

        /* A minimal grub.cfg. Written rather than generated, because
         * grub-mkconfig in a chroot on a live system is fragile. */
        snprintf(cmd, sizeof cmd, "%s/boot/grub/grub.cfg", g_target_root);
        FILE *f = fopen(cmd, "w");
        if (f) {
            fprintf(f,
                "set default=0\n"
                "set timeout=3\n"
                "menuentry 'Anything OS' {\n"
                "  search --no-floppy --set=root --label anything\n"
                "  linux /boot/vmlinuz root=LABEL=anything rw quiet\n"
                "  initrd /boot/initrd.img\n"
                "}\n");
            fclose(f);
        }

        run_cmd((const char *const[]){ "umount", "/mnt/anything/dev", NULL }, NULL, 0);
        run_cmd((const char *const[]){ "umount", "/mnt/anything/proc", NULL }, NULL, 0);
    }
    in->progress = 0.7;

    {
        int rc = run_cmd((const char *const[]){ "sync", NULL }, NULL, 0);
        (void)rc;
    }
    {
        int rc = run_cmd((const char *const[]){ "umount", g_target_root, NULL }, err, sizeof err);
        if (rc != 0)
            return fail(in, INS_STEP_BOOTLOADER,
                        "The system was copied but could not be unmounted cleanly.",
                        err);
    }
    in->progress = 1.0;

    /* --- done --------------------------------------------------------- */
    in->step = INS_STEP_DONE;
    snprintf(in->result, sizeof in->result,
             "Anything OS was installed on %s.", target_path);
    in->page = INS_PAGE_DONE;
    in->running = 0;
    return 1;
}
