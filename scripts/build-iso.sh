#!/bin/bash
# Build the Anything OS live ISO from scratch, reproducibly.
#
#   sudo scripts/build-iso.sh              # full build
#   sudo scripts/build-iso.sh --skip-rootfs  # reuse an existing rootfs
#
# Stages:
#   1. debootstrap a Debian bookworm root filesystem
#   2. install the graphical stack (Xorg, Chromium, Mesa)
#   3. copy the Anything OS desktop and the boot session in
#   4. install kernel modules and firmware
#   5. pack the rootfs into squashfs
#   6. build the initramfs (busybox + boot-critical modules)
#   7. assemble the ISO tree and run grub-mkrescue (BIOS + UEFI)
#
# Needs: debootstrap, squashfs-tools, xorriso, mtools, grub-pc-bin,
#        grub-efi-amd64-bin, busybox-static, cpio, linux-image-amd64.
set -euo pipefail

cd "$(dirname "$0")/.."
ROOT="$(pwd)"
# All scratch lives under WORK, which defaults to build/ inside the tree but can
# be pointed outside it. CI sets it to a temp directory so the checkout never
# grows a multi-gigabyte rootfs - which is what previously made the workspace
# backup too large to save.
WORK="${WORK:-$ROOT/build}"
R="$WORK/iso/rootfs"
KVER="${KVER:-$(ls /lib/modules | sort -V | tail -1)}"
SKIP_ROOTFS=0
[ "${1:-}" = "--skip-rootfs" ] && SKIP_ROOTFS=1

# Two variants are built from this one script. They differ in the image itself,
# not just in a filename: the live image boots straight into a desktop session
# with no install entry, and the installer image advertises an install target and
# autostarts the installer instead of the plain desktop.
#
#   ANYTHING_VARIANT=live       (default) live desktop
#   ANYTHING_VARIANT=installer  boots into the installer
VARIANT="${ANYTHING_VARIANT:-live}"
case "$VARIANT" in
  live|installer) ;;
  *) echo "ANYTHING_VARIANT must be 'live' or 'installer', not '$VARIANT'" >&2; exit 1 ;;
esac
OUT="${ISO_OUT:-$WORK/AnythingOS-$VARIANT.iso}"

step() { printf '\n\033[1m==> %s\033[0m\n' "$*"; }

if [ "$(id -u)" -ne 0 ]; then
  echo "run this with sudo: it needs loop-free chroot and mksquashfs" >&2
  exit 1
fi

# ------------------------------------------------------------------ 1. base
if [ "$SKIP_ROOTFS" -eq 0 ]; then
  step "1/7 debootstrap bookworm into $R"
  rm -rf "$R"
  debootstrap --variant=minbase --arch=amd64 \
    --include=systemd,systemd-sysv,dbus,udev \
    bookworm "$R" http://deb.debian.org/debian

  step "2/7 install the graphical stack"
  mount -t proc proc "$R/proc" 2>/dev/null || true
  mount -t sysfs sys "$R/sys" 2>/dev/null || true
  mount --bind /dev "$R/dev" 2>/dev/null || true
  cp /etc/resolv.conf "$R/etc/resolv.conf"
  chroot "$R" apt-get update -qq
  DEBIAN_FRONTEND=noninteractive chroot "$R" apt-get install -y -qq \
    --no-install-recommends \
    xserver-xorg-core xserver-xorg-video-fbdev \
    xserver-xorg-video-modesetting xserver-xorg-input-libinput \
    xserver-xorg-input-evdev \
    xinit x11-xserver-utils x11-xkb-utils xauth \
    \
    libgl1 libgl1-mesa-dri libglx-mesa0 libegl1 mesa-utils \
    fonts-dejavu-core fonts-liberation \
    libxft2 libfontconfig1 libfreetype6 \
    ca-certificates \
    alsa-utils
else
  step "1-2/7 reusing existing rootfs"
  mount -t proc proc "$R/proc" 2>/dev/null || true
fi

# --------------------------------------------------------------- 3. desktop
step "3/7 build and install the native desktop"
install -d "$R/opt/anything/bin"
# The desktop is a self-contained C program linked against Xlib, Xft and zlib,
# which are all present in the image. The build host and the image are both
# Debian bookworm/amd64, so building with the host toolchain is exact - there is
# no compiler in the image and none is needed.
"$ROOT/scripts/build-native.sh"
install -m 0755 "$ROOT/build/native/anything-desktop" \
    "$R/opt/anything/bin/anything-desktop"
install -m 0755 "$ROOT/iso/session.sh" "$R/opt/anything/bin/session.sh"
install -m 0755 "$ROOT/iso/xsession.sh" "$R/opt/anything/bin/xsession.sh"
install -m 0644 "$ROOT/iso/xorg-modesetting.conf" "$R/etc/X11/xorg-modesetting.conf"
install -m 0644 "$ROOT/iso/xorg-fbdev.conf" "$R/etc/X11/xorg-fbdev.conf"

# An unprivileged user for the browser. Running Chromium as root would force
# --no-sandbox, which is not an acceptable trade for a desktop OS.
if ! chroot "$R" id anything >/dev/null 2>&1; then
  chroot "$R" useradd -m -s /bin/sh -G video,input,render,audio anything
fi
install -d "$R/var/lib/anything"
chown -R anything:anything "$R/var/lib/anything" "$R/home/anything" 2>/dev/null || true

# Showcase image: with ANYTHING_DEMO=1 the session runs the desktop's scripted
# tour, which drives the real shell code (open window, move pointer, toggle the
# system menu). It exists so a recording can be captured from a real boot
# without a second machine driving the mouse. Off by default.
install -d "$R/etc/anything"

# The variant is recorded in the image, so the running system can tell what it
# is. The session script and the installer read this; it is not decorative.
printf '%s\n' "$VARIANT" > "$R/etc/anything/variant"
echo "image variant: $VARIANT"

if [ "${ANYTHING_DEMO:-0}" = "1" ]; then
  echo "demo tour enabled in the image" > "$R/etc/anything/demo"
fi

# The installer variant starts the installer window instead of the desktop.
# It is the same binary and the same session; only the initial surface differs.
if [ "$VARIANT" = "installer" ]; then
  : > "$R/etc/anything/install-at-startup"
fi

# Session autostart under systemd, on the graphical target.
install -d "$R/etc/systemd/system" "$R/etc/X11/xorg.conf.d"
cat > "$R/etc/systemd/system/anything-session.service" <<'UNIT'
[Unit]
Description=Anything OS graphical session
After=systemd-user-sessions.service
Conflicts=getty@tty1.service
IgnoreOnIsolate=true

[Service]
Type=simple
User=root
WorkingDirectory=/opt/anything/bin
# xsession.sh owns the X server start-up so it can try several drivers and
# report which one worked. Handing this to xinit directly meant one driver
# config had to be right on every machine.
ExecStart=/opt/anything/bin/xsession.sh
# No LIBGL_ALWAYS_SOFTWARE here on purpose: xsession.sh decides, so a real
# laptop gets its GPU and a VM falls back to llvmpipe.
Restart=on-failure
RestartSec=3
StandardInput=tty
StandardOutput=journal+console
TTYPath=/dev/tty1
TTYReset=yes
TTYVHangup=yes

[Install]
WantedBy=graphical.target
UNIT

# A root shell on the serial port only, so the running system can be inspected
# without a display (dmesg, journalctl, what Xorg thought, what is listening).
# It is not reachable over the network and the desktop itself runs unprivileged.
install -d "$R/etc/systemd/system/serial-getty@ttyS0.service.d"
cat > "$R/etc/systemd/system/serial-getty@ttyS0.service.d/anything-autologin.conf" <<'SERCONF'
[Service]
ExecStart=
ExecStart=-/sbin/agetty --autologin root --noclear %I 115200 linux
SERCONF
install -d "$R/etc/systemd/system/getty.target.wants"
ln -sf /lib/systemd/system/serial-getty@.service \
  "$R/etc/systemd/system/getty.target.wants/serial-getty@ttyS0.service"

chroot "$R" systemctl set-default graphical.target >/dev/null 2>&1 || true
chroot "$R" systemctl enable anything-session.service >/dev/null 2>&1 || true

# --------------------------------------------------------------- 4. modules
step "4/7 install kernel modules and firmware ($KVER)"
install -d "$R/lib/modules"
# Everything except sound: audio drivers are ~29 MB of the tree and nothing in
# this desktop uses them yet.
cp -a "/lib/modules/$KVER" "$R/lib/modules/"
rm -rf "$R/lib/modules/$KVER/kernel/sound"
depmod -b "$R" "$KVER" 2>/dev/null || true
install -d "$R/lib/firmware"
cp -a /lib/firmware/. "$R/lib/firmware/" 2>/dev/null || true

# ---------------------------------------------------------------- 5. squash
step "5/7 unmount and pack the squashfs"
for m in proc sys dev; do umount "$R/$m" 2>/dev/null || true; done
rm -f "$WORK/iso/filesystem.squashfs"
mksquashfs "$R" "$WORK/iso/filesystem.squashfs" \
  -comp xz -b 512K -noappend -no-progress

# -------------------------------------------------------------- 6. initramfs
step "6/7 build the initramfs"
"$ROOT/scripts/make-initramfs.sh" "$WORK/iso/initrd.img"

# -------------------------------------------------------------------- 7. iso
step "7/7 assemble the ISO"
ISO="$WORK/iso/isodir"
rm -rf "$ISO"
install -d "$ISO/boot/grub" "$ISO/anything"
cp "/boot/vmlinuz-$KVER" "$ISO/boot/vmlinuz"
cp "$WORK/iso/initrd.img" "$ISO/boot/initrd.img"
cp "$WORK/iso/filesystem.squashfs" "$ISO/anything/filesystem.squashfs"
cp "$ROOT/iso/grub.cfg" "$ISO/boot/grub/grub.cfg"

# The GRUB menu is part of what makes the variant real. The live image offers a
# desktop and a recovery shell; the installer image names the install entry
# first and says plainly that it writes to a disk. Generating this from a
# template rather than branching inside GRUB keeps the menu honest: an entry
# that does not exist on this image is never drawn.
if [ "$VARIANT" = "installer" ]; then
  TITLE="Anything OS — installer"
  EXTRA_ENTRY='menuentry "Anything OS — install to disk" --class anything --class os {
    linux /boot/vmlinuz root=/dev/ram0 rw console=tty0 console=ttyS0,115200 \
          loglevel=5 anything.installer=1
    initrd /boot/initrd.img
}'
else
  TITLE="Anything OS — live desktop"
  EXTRA_ENTRY=""
fi

python3 - "$ISO/boot/grub/grub.cfg" "$VARIANT" "$TITLE" "$EXTRA_ENTRY" <<'PYEOF'
import sys
path, variant, title, extra = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4]
src = open(path).read()

# The checked-in menu is the live desktop one; retitle the first entry for the
# variant and insert the install entry ahead of it when asked to.
if variant == "installer":
    src = src.replace('menuentry "Anything OS (live desktop)"',
                      'menuentry "Anything OS — live desktop"', 1)
    marker = 'menuentry "Anything OS — live desktop"'
    if extra:
        src = src.replace(marker, extra.strip() + "\n\n" + marker, 1)
open(path, "w").write(src)
PYEOF

printf '%s\n' "$TITLE" > "$ISO/boot/grub/variant-title"

rm -f "$OUT"
grub-mkrescue -o "$OUT" "$ISO" -- -volid ANYTHING_OS

# The image is several hundred megabytes, so it must never be copied into the
# tracked tree: a copy there makes the workspace backup too large to save, which
# is exactly what broke this build once. Everything stays under build/, which is
# disposable scratch.
step "checksum"
( cd "$(dirname "$OUT")" && sha256sum "$(basename "$OUT")" > "$(basename "$OUT").sha256" )

step "done"
ls -lh "$OUT"
cat "$OUT.sha256"
