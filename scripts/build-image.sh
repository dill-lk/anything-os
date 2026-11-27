#!/usr/bin/env bash
# Anything OS — Phase 1 image builder.
#
# Produces:
#   build/anything-os.img   ext4 root filesystem with anything-init as PID 1
#   build/bzImage           kernel with the Anything OS baseline config
#   build/manifest.txt      toolchain versions + hashes for reproducibility
#
# Requirements: gcc, clang, bison, flex, bc, cpio, libelf-dev, libssl-dev,
# cargo, e2fsprogs, mtools. Run `scripts/check-toolchain.sh` first.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD="$ROOT/build"
KERNEL_SRC="${KERNEL_SRC:-$HOME/src/linux-6.6.60}"
KERNEL_VER="$(basename "$KERNEL_SRC")"
JOBS="${JOBS:-$(nproc)}"

log() { printf '\033[1;33m→\033[0m %s\n' "$*"; }
die() { printf '\033[1;31m✗\033[0m %s\n' "$*" >&2; exit 1; }

log "Anything OS image build"
printf '   kernel source  %s\n' "$KERNEL_SRC"
printf '   jobs           %s\n' "$JOBS"
printf '   output         %s\n\n' "$BUILD"

for tool in gcc clang bison flex bc cpio mke2fs cargo; do
  command -v "$tool" >/dev/null || die "missing tool: $tool (run scripts/check-toolchain.sh)"
done
[ -d "$KERNEL_SRC" ] || die "kernel source not found at $KERNEL_SRC (set KERNEL_SRC)"

mkdir -p "$BUILD"

# ----------------------------------------------------------------- kernel
if [ ! -f "$BUILD/bzImage" ]; then
  log "configuring kernel"
  cp "$KERNEL_SRC/arch/x86/configs/x86_64_defconfig" "$KERNEL_SRC/.config"
  # Apply our fragment on top of a resolved base config so every symbol in
  # kernel/anything.config has its dependencies satisfied.
  make -C "$KERNEL_SRC" ARCH=x86_64 olddefconfig >/dev/null
  "$KERNEL_SRC/scripts/kconfig/merge_config.sh" \
    -m -O "$KERNEL_SRC" "$KERNEL_SRC/.config" "$ROOT/kernel/anything.config" >/dev/null
  make -C "$KERNEL_SRC" ARCH=x86_64 olddefconfig >/dev/null

  # Fail loudly if a required symbol did not survive resolution: a silently
  # dropped option is how a "bootable" image ends up missing a namespace.
  log "verifying required options resolved"
  missing=0
  while IFS= read -r sym; do
    if ! grep -qE "^${sym}=y$" "$KERNEL_SRC/.config"; then
      printf '   missing %s\n' "$sym"
      missing=$((missing + 1))
    fi
  done < <(grep -oE '^CONFIG_[A-Z0-9_]+=y$' "$ROOT/kernel/anything.config" | sed 's/=y$//')
  if [ "$missing" -ne 0 ]; then
    die "$missing required option(s) did not resolve; inspect kernel/anything.config"
  fi

  log "building kernel (this takes a while)"
  make -C "$KERNEL_SRC" ARCH=x86_64 -j"$JOBS" bzImage > "$BUILD/kernel-build.log" 2>&1 \
    || { tail -30 "$BUILD/kernel-build.log"; die "kernel build failed"; }
  cp "$KERNEL_SRC/arch/x86/boot/bzImage" "$BUILD/bzImage"
  cp "$KERNEL_SRC/.config" "$BUILD/kernel.config.resolved"
else
  log "kernel already built, reusing $BUILD/bzImage"
fi

# ----------------------------------------------------------------- init
log "building anything-init (static)"
export PATH="$HOME/.cargo/bin:$PATH"
(cd "$ROOT" && cargo build --release --target x86_64-unknown-linux-gnu -p anything-init)
INIT_BIN="$ROOT/target/x86_64-unknown-linux-gnu/release/anything-init"
[ -f "$INIT_BIN" ] || die "anything-init binary missing"
file "$INIT_BIN" | sed 's/^/   /'

# ----------------------------------------------------------------- rootfs
ROOTFS="$BUILD/rootfs"
log "assembling root filesystem"
rm -rf "$ROOTFS"
mkdir -p "$ROOTFS"/{bin,sbin,proc,sys,dev,run,tmp,etc,usr/bin,usr/lib,var/log}
chmod 1777 "$ROOTFS/tmp"
install -m 0755 "$INIT_BIN" "$ROOTFS/sbin/anything-init"
ln -sf sbin/anything-init "$ROOTFS/init"

# The `anything` CLI needs glibc, so it is not placed in this minimal image
# yet. Phase 1 ships init only; the CLI runs on the build host.
cat > "$ROOTFS/etc/anything-release" <<EOF
NAME="Anything OS"
VERSION="0.1.0-phase1"
ID=anything
PRETTY_NAME="Anything OS 0.1.0 (Phase 1)"
HOME_URL="https://anything.os"
EOF

cat > "$ROOTFS/etc/fstab" <<'EOF'
proc     /proc  proc      defaults  0 0
sysfs    /sys   sysfs     defaults  0 0
devtmpfs /dev   devtmpfs  mode=0755 0 0
tmpfs    /run   tmpfs     mode=0755 0 0
EOF

# ----------------------------------------------------------------- image
IMG="$BUILD/anything-os.img"
log "creating ext4 image"
rm -f "$IMG"
# 160 MiB is comfortable for init plus room for the runtime manager later.
truncate -s 160M "$IMG"
mke2fs -q -t ext4 -d "$ROOTFS" -L ANYTHINGOS -U "$(uuidgen 2>/dev/null || cat /proc/sys/kernel/random/uuid)" "$IMG"

# ----------------------------------------------------------------- manifest
log "writing manifest"
{
  echo "Anything OS build manifest"
  echo "date        $(date -u +%Y-%m-%dT%H:%M:%SZ)"
  echo "kernel      $KERNEL_VER"
  echo "gcc         $(gcc -dumpfullversion)"
  echo "clang       $(clang --version | head -1 | awk '{print $3}')"
  echo "cargo       $(cargo --version | awk '{print $2}')"
  echo "rustc       $(rustc --version | awk '{print $2}')"
  echo "rootfs      $(du -sh "$ROOTFS" | cut -f1)"
  echo "image       $(du -h "$IMG" | cut -f1)"
  echo "init-sha256 $(sha256sum "$INIT_BIN" | cut -d' ' -f1)"
  echo "img-sha256  $(sha256sum "$IMG" | cut -d' ' -f1)"
  echo "bzimg-sha256 $(sha256sum "$BUILD/bzImage" | cut -d' ' -f1)"
} | tee "$BUILD/manifest.txt"

log "done"
printf '\nBoot it with:\n  %s/scripts/qemu-boot.sh\n\n' "$ROOT"
