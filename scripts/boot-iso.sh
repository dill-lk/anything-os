#!/bin/bash
# Boot the Anything OS ISO in QEMU, then report on what actually happened.
#
#   scripts/boot-iso.sh [--keep]
#
# Boots headless with a serial console and a VNC display, waits for the session
# to come up, captures screenshots at intervals, and writes a report under
# artifacts/iso-boot/.
#
# What the report answers, with evidence rather than assertions:
#   * did the kernel boot, and did the initramfs switch_root
#   * did the squashfs mount and the writable overlay come up
#   * did systemd start the graphical session
#   * did Xorg find a screen, and did Chromium open the desktop
#   * what the screen actually looked like (PNG frames)
#
# Access while it runs:
#   * VNC on 127.0.0.1:1        (ssh -L 5901:127.0.0.1:5901 <host>)
#   * serial log at artifacts/iso-boot/serial.log
#   * QEMU monitor socket at /tmp/anything-qemu-mon
set -uo pipefail

cd "$(dirname "$0")/.."
OUT=artifacts/iso-boot
ISO=build/AnythingOS.iso
LOG="$OUT/serial.log"
MON=/tmp/anything-qemu-mon
KEEP=0
[ "${1:-}" = "--keep" ] && KEEP=1

[ -f "$ISO" ] || { echo "no ISO at $ISO — run sudo scripts/build-iso.sh first" >&2; exit 1; }

mkdir -p "$OUT"
rm -f "$LOG" "$MON"

echo "booting $ISO"
qemu-system-x86_64 \
  -m 3072 -smp 2 \
  -cdrom "$ISO" -boot d \
  -vga std \
  -display none \
  -vnc 127.0.0.1:1 \
  -serial "file:$LOG" \
  -monitor "unix:$MON,server,nowait" \
  > "$OUT/qemu.out" 2>&1 &
QEMU=$!
echo "qemu pid $QEMU; VNC on 127.0.0.1:1"

cleanup() {
  if [ "$KEEP" -eq 0 ]; then
    kill "$QEMU" 2>/dev/null
    wait "$QEMU" 2>/dev/null
  fi
}
trap cleanup EXIT

# Take a screenshot through the QEMU monitor. This is a real framebuffer
# capture, not a mockup, so it proves what the guest is displaying.
shot() {
  local name="$1"
  python3 - "$MON" "$OUT/$name.ppm" <<'PY'
import socket, sys, time
mon, path = sys.argv[1], sys.argv[2]
s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
try:
    s.connect(mon)
except OSError as e:
    print("monitor unavailable:", e)
    sys.exit(1)
s.settimeout(2)
try: s.recv(65536)
except Exception: pass
s.sendall(("screendump %s\n" % path).encode())
time.sleep(0.8)
s.close()
PY
  if [ -f "$OUT/$name.ppm" ]; then
    python3 - "$OUT/$name.ppm" "$OUT/$name.png" <<'PY'
import sys, zlib, struct, re
src, dst = sys.argv[1], sys.argv[2]
d = open(src, 'rb').read()
i = d.index(b'\n') + 1
if d[i:i+1] == b'#':
    i = d.index(b'\n', i) + 1
m = re.match(rb'(\d+)\s+(\d+)\s+(\d+)\s', d[i:])
w, h = int(m.group(1)), int(m.group(2))
rgb = d[i + m.end():]
raw = b''.join(b'\x00' + rgb[y*w*3:(y+1)*w*3] for y in range(h))
def chunk(t, data):
    c = t + data
    return struct.pack('>I', len(data)) + c + struct.pack('>I', zlib.crc32(c) & 0xffffffff)
png = (b'\x89PNG\r\n\x1a\n'
       + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0))
       + chunk(b'IDAT', zlib.compress(raw, 6))
       + chunk(b'IEND', b''))
open(dst, 'wb').write(png)
PY
    echo "  screenshot: $OUT/$name.png"
  fi
}

# Wait for a pattern in the serial log, or time out.
wait_for() {
  local pattern="$1" limit="$2" n=0
  while [ "$n" -lt "$limit" ]; do
    if grep -q "$pattern" "$LOG" 2>/dev/null; then
      return 0
    fi
    if ! kill -0 "$QEMU" 2>/dev/null; then
      echo "qemu exited early"
      return 1
    fi
    sleep 2
    n=$((n + 1))
  done
  return 1
}

echo "waiting for the live init…"
wait_for "Anything OS live init" 60 || echo "  (init banner not seen)"

echo "waiting for switch_root…"
wait_for "switching to the real root" 60 || echo "  (no switch_root yet)"
shot 01-initramfs

echo "waiting for systemd / the graphical session…"
wait_for "Reached target Graphical Interface" 90 || \
  wait_for "anything-session" 40 || echo "  (graphical target not confirmed)"

# Give Xorg + Chromium time to paint.
sleep 25
shot 02-graphical

sleep 20
shot 03-desktop

# ---------------------------------------------------------------- report
{
  echo "# Anything OS — ISO boot report"
  echo
  echo "Generated: $(date -u +%FT%TZ)"
  echo "ISO: \`$ISO\` ($(du -h "$ISO" | cut -f1))"
  echo
  echo "## Boot stages"
  echo
  echo '| Stage | Evidence |'
  echo '| --- | --- |'
  ev() { if grep -qi "$2" "$LOG" 2>/dev/null; then echo "| $1 | yes — \`$(grep -i -m1 "$2" "$LOG" | cut -c1-90)\` |"; else echo "| $1 | **no** |"; fi; }
  ev "Kernel started" "Linux version"
  ev "Live init ran" "Anything OS live init"
  ev "Modules loaded" "loaded module"
  ev "Squashfs mounted" "squashfs mounted"
  ev "Writable overlay" "overlay mounted"
  ev "switch_root" "switching to the real root"
  ev "systemd reached graphical target" "Reached target Graphical Interface"
  ev "Session service started" "anything-session"
  ev "Xorg started" "X.Org X Server"
  echo
  echo "## Errors in the boot log"
  echo
  errs=$(grep -Ei "(EE)|error|failed|FATAL" "$LOG" 2>/dev/null | grep -v "^$" | head -25)
  if [ -n "$errs" ]; then
    echo '```'
    echo "$errs"
    echo '```'
  else
    echo "None found."
  fi
  echo
  echo "## Screenshots"
  echo
  for f in "$OUT"/*.png; do
    [ -f "$f" ] && echo "- \`$f\`"
  done
  echo
  echo "## Session log (if the guest got that far)"
  echo
  if grep -q "anything-session start" "$LOG"; then
    sed -n '/anything-session start/,/starting chromium/p' "$LOG" | head -20
  else
    echo "The session launcher did not run."
  fi
} > "$OUT/report.md"

echo
echo "report: $OUT/report.md"
sed -n '1,40p' "$OUT/report.md"
