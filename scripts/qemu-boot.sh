#!/usr/bin/env bash
# Anything OS — QEMU boot harness.
#
# Boots build/bzImage + build/anything-os.img and captures the console to
# build/boot.log. Exits non-zero if the boot never reaches the init banner,
# so this doubles as an automated smoke test.

set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD="$ROOT/build"
LOG="${LOG:-$BUILD/boot.log}"
TIMEOUT="${TIMEOUT:-90}"

die() { printf '✗ %s\n' "$*" >&2; exit 1; }
[ -f "$BUILD/bzImage" ] || die "missing $BUILD/bzImage; run scripts/build-image.sh"
[ -f "$BUILD/anything-os.img" ] || die "missing $BUILD/anything-os.img; run scripts/build-image.sh"
command -v qemu-system-x86_64 >/dev/null || die "qemu-system-x86_64 not installed"

mkdir -p "$BUILD"
# Keep the log clean between runs so assertions below are meaningful.
: > "$LOG"

echo "booting Anything OS in QEMU (timeout ${TIMEOUT}s)"
echo "console log: $LOG"

set +e
timeout "$TIMEOUT" qemu-system-x86_64 \
  -m 512M \
  -smp 2 \
  -kernel "$BUILD/bzImage" \
  -drive "file=$BUILD/anything-os.img,format=raw,if=virtio" \
  -append "root=/dev/vda rw console=ttyS0 init=/sbin/anything-init loglevel=4 panic=-1" \
  -nographic \
  -no-reboot \
  -serial mon:stdio \
  < /dev/null > "$LOG" 2>&1
rc=$?
set -e

# timeout(1) returns 124 when the guest is still running, which is expected:
# init hands off to a shell (or spins) instead of powering off.
if [ "$rc" -ne 0 ] && [ "$rc" -ne 124 ]; then
  echo "qemu exited with $rc"
fi

echo
echo "--- boot log (tail) ---"
tail -40 "$LOG"

echo
failed=0
check() {
  if grep -qi -- "$2" "$LOG"; then
    printf '  ok   %s\n' "$1"
  else
    printf '  FAIL %s\n' "$1"
    failed=$((failed + 1))
  fi
}

echo "--- assertions ---"
check "kernel started" "Linux version"
check "mounted ext4 root" "EXT4-fs"
check "Anything Init reached" "Anything OS"
check "boot report printed" "Hardware detected"
check "no kernel panic" "Kernel panic"
# The last check asserts a negative, so invert it.
if grep -qi "Kernel panic" "$LOG"; then
  printf '  FAIL kernel panic present\n'
  failed=$((failed + 1))
fi

if [ "$failed" -eq 0 ]; then
  echo
  echo "boot test passed"
  exit 0
fi
echo
echo "$failed assertion(s) failed"
exit 1
