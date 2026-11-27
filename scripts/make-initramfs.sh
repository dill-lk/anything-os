#!/bin/bash
# Build the Anything OS initramfs.
#
# The initramfs has exactly one job: find the squashfs on the boot medium and
# switch to it. That means it needs a shell, a block-device stack (ATA/SCSI/CD),
# and the four filesystems involved (isofs, loop, squashfs, overlay), plus
# everything those depend on. Rather than hand-listing modules, this asks
# modprobe for the full dependency closure, so a kernel update cannot silently
# drop a needed driver.
#
#   sudo scripts/make-initramfs.sh [output]
#
# Default output: build/iso/initrd.img
set -euo pipefail

cd "$(dirname "$0")/.."
OUT="${1:-build/iso/initrd.img}"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

BUSYBOX="$(command -v busybox)" || { echo "busybox-static is required" >&2; exit 1; }
KVER="${KVER:-$(ls /lib/modules | sort -V | tail -1)}"

if [ ! -d "/lib/modules/$KVER" ]; then
  echo "no modules for kernel $KVER" >&2
  exit 1
fi

echo "building initramfs for $KVER"
mkdir -p "$WORK"/{bin,sbin,proc,sys,dev,run,etc,tmp,lib64,usr/bin,usr/sbin}

# ---------------------------------------------------------------- busybox
cp "$BUSYBOX" "$WORK/bin/busybox"
chmod 755 "$WORK/bin/busybox"
for applet in sh mount umount mkdir cat echo sleep switch_root ls modprobe \
              mountpoint dmesg ln rm mv cp grep sed awk find blkid \
              readlink touch uname printf test expr; do
  ln -sf busybox "$WORK/bin/$applet"
done
ln -sf busybox "$WORK/sbin/init"

# busybox-static is a static binary on Debian, but copy any libraries it
# reports anyway so the initramfs still works if that ever changes.
ldd "$BUSYBOX" 2>/dev/null | grep -o '/[^ ]*\.so[^ ]*' | while read -r lib; do
  mkdir -p "$WORK$(dirname "$lib")"
  cp "$lib" "$WORK$lib"
done || true
for ld in /lib64/ld-linux-x86-64.so.2 /lib/ld-linux-x86-64.so.2; do
  if [ -e "$ld" ]; then
    mkdir -p "$WORK$(dirname "$ld")"
    cp "$ld" "$WORK$ld" || true
  fi
done

# ---------------------------------------------------------------- modules
# The dependency closure of what init actually needs. `modprobe -D` prints
# every insmod line in load order, which is exactly the set to copy.
MODULES="scsi_mod libata ata_piix ahci sr_mod sd_mod cdrom loop isofs squashfs overlay"
COPIED=0
: > "$WORK/module-list"
for mod in $MODULES; do
  # Show the dependency closure; first field is insmod, second the path.
  modprobe --show-depends -S "$KVER" "$mod" 2>/dev/null | while read -r verb path _rest; do
    [ "$verb" = "insmod" ] || continue
    rel="${path#/lib/modules/$KVER/}"
    dest="$WORK/lib/modules/$KVER/$rel"
    mkdir -p "$(dirname "$dest")"
    cp "$path" "$dest"
    echo "$rel"
  done >> "$WORK/module-list" || true
  COPIED=$((COPIED + 1))
done

# Firmware/config indexes so modprobe inside the initramfs resolves deps.
mkdir -p "$WORK/lib/modules/$KVER"
for f in modules.dep modules.dep.bin modules.builtin modules.builtin.bin \
         modules.alias modules.alias.bin modules.softdep modules.devname; do
  [ -f "/lib/modules/$KVER/$f" ] && cp "/lib/modules/$KVER/$f" "$WORK/lib/modules/$KVER/$f" || true
done

NMOD=$(sort -u "$WORK/module-list" | wc -l)
echo "  copied $NMOD module files (closure of $COPIED requested modules)"

# ------------------------------------------------------------------- init
install -m 0755 iso/init "$WORK/init"
echo "$KVER" > "$WORK/etc/kernel-version"

# --------------------------------------------------------------- assemble
mkdir -p "$(dirname "$OUT")"
( cd "$WORK" && find . -print0 | cpio --null -o --format=newc --quiet 2>/dev/null ) \
  | gzip -9 > "$OUT"

echo "wrote $OUT ($(du -h "$OUT" | cut -f1))"
