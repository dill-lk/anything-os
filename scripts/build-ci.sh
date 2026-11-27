#!/bin/bash
# Build the Anything OS image on a CI runner.
#
# This exists so the workflow file does not have to contain the build. The
# workflow's job is to check out, call this, and upload; the knowledge of what an
# image needs belongs with the rest of the build scripts, where it can be run
# locally and kept correct.
#
#   scripts/build-ci.sh <variant> <output.iso>
#
# Requires root (debootstrap, chroot, mksquashfs). The GitHub runner has it.
set -euo pipefail

VARIANT="${1:?usage: build-ci.sh <live|installer> <output.iso>}"
OUT="${2:?usage: build-ci.sh <live|installer> <output.iso>}"

cd "$(dirname "$0")/.."
ROOT="$(pwd)"

step() { printf '\n\033[1m==> %s\033[0m\n' "$*"; }

case "$VARIANT" in
  live|installer) ;;
  *) echo "unknown variant: $VARIANT" >&2; exit 1 ;;
esac

# ---------------------------------------------------------------- dependencies
# Installed explicitly rather than assumed: a runner image that lacks debootstrap
# would otherwise fail deep inside the build with a confusing error.
step "installing build dependencies"
export DEBIAN_FRONTEND=noninteractive
apt-get update -qq
apt-get install -y -qq --no-install-recommends \
  debootstrap squashfs-tools xorriso mtools \
  grub-pc-bin grub-efi-amd64-bin grub-common \
  busybox-static cpio rsync zstd \
  python3 gcc make pkg-config \
  libx11-dev libxft-dev libfontconfig1-dev libfreetype-dev \
  libgl1-mesa-dev libglu1-mesa-dev libegl1-mesa-dev libglvnd-dev \
  fonts-dejavu-core

# The image carries a kernel and its modules, so the build host needs a matching
# kernel tree. The package name differs by distribution: Ubuntu ships
# linux-image-generic, Debian ships linux-image-amd64. Try the running
# distribution's name first, then the other, and fail with a clear message
# rather than a package error if neither exists.
step "installing a kernel to copy into the image"
. /etc/os-release
case "${ID:-}" in
  ubuntu) KPKG=linux-image-generic ;;
  debian) KPKG=linux-image-amd64 ;;
  *)      KPKG=linux-image-generic ;;
esac
echo "distribution: ${ID:-unknown}, kernel package: $KPKG"

if ! apt-get install -y -qq --no-install-recommends "$KPKG" kmod; then
  echo "$KPKG was not available; trying linux-image-amd64" >&2
  apt-get install -y -qq --no-install-recommends linux-image-amd64 kmod || {
    echo "could not install any kernel package on this host" >&2
    exit 1
  }
fi

KVER="$(ls /lib/modules | sort -V | tail -1)"
echo "kernel: $KVER"
if [ ! -f "/boot/vmlinuz-$KVER" ]; then
  echo "no /boot/vmlinuz-$KVER after installing the kernel" >&2
  ls -l /boot | head >&2
  exit 1
fi

# ------------------------------------------------------------------- assemble
step "building the $VARIANT image"
echo "output: $OUT"
mkdir -p "$(dirname "$OUT")"

# Scratch is deliberately outside the checkout. A multi-gigabyte rootfs inside
# the working tree is unnecessary in CI and was the cause of a local workspace
# being unable to save; keeping it in RUNNER_TEMP makes that impossible here too.
SCRATCH="${RUNNER_TEMP:-/tmp}/anything-build"
mkdir -p "$SCRATCH"

KVER="$KVER" \
ANYTHING_VARIANT="$VARIANT" \
ISO_OUT="$OUT" \
WORK="$SCRATCH" \
  ./scripts/build-iso.sh

# --------------------------------------------------------------------- verify
# An image that was produced but cannot boot is worse than no image, because it
# looks finished. These checks confirm the structure that makes it bootable.
step "verifying $OUT"
[ -s "$OUT" ] || { echo "image is missing or empty" >&2; exit 1; }

SIZE="$(stat -c%s "$OUT")"
echo "size: $SIZE bytes"
if [ "$SIZE" -lt 100000000 ]; then
  echo "image is implausibly small for a full root filesystem" >&2
  exit 1
fi

# Both firmware paths must be present, or the image boots on some machines and
# silently does not on others.
if command -v xorriso >/dev/null 2>&1; then
  TORITO="$(xorriso -indev "$OUT" -report_el_torito plain 2>/dev/null || true)"
  echo "$TORITO" | grep -q "BIOS" || { echo "no BIOS boot entry" >&2; exit 1; }
  echo "$TORITO" | grep -q "UEFI" || { echo "no UEFI boot entry" >&2; exit 1; }
  echo "boot entries: BIOS and UEFI present"
fi

# The kernel, initrd and the filesystem payload are what actually get booted,
# so check that they are inside the image rather than trusting that the build
# step ran. Mounting read-only is the honest check: it lists what a machine
# would really see on the medium.
step "checking the image contents"
MNT="$(mktemp -d)"
trap 'mountpoint -q "$MNT" && umount "$MNT" 2>/dev/null; rmdir "$MNT" 2>/dev/null' EXIT
if mount -o loop,ro "$OUT" "$MNT" 2>/dev/null; then
  for f in boot/vmlinuz boot/initrd.img anything/filesystem.squashfs \
           boot/grub/grub.cfg; do
    if [ -s "$MNT/$f" ]; then
      printf '  present: %-32s %s\n' "$f" "$(stat -c%s "$MNT/$f") bytes"
    else
      echo "missing from the image: $f" >&2
      exit 1
    fi
  done
  umount "$MNT"
else
  echo "warning: could not mount the image to inspect it (no loop device?)" >&2
fi

step "checksums"
( cd "$(dirname "$OUT")" && sha256sum "$(basename "$OUT")" | tee "$(basename "$OUT").sha256" )

step "done"
ls -lh "$OUT"
