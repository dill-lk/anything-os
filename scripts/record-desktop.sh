#!/bin/bash
# Anything OS — record the running desktop.
#
# Captures the QEMU framebuffer as a real video: the guest's actual display,
# not a screen recording of a browser. Output is MP4 (H.264) plus a PNG poster
# frame, so the result can be watched anywhere.
#
#   scripts/record-desktop.sh [seconds] [output.mp4]
#
# Defaults: 25 seconds, artifacts/iso-boot/desktop.mp4
#
# The frames come from QEMU's own screendump, so what the video shows is what
# the emulated machine is putting on its display — evidence, not a mockup.
set -uo pipefail

cd "$(dirname "$0")/.."
SECS="${1:-25}"
OUT="${2:-artifacts/iso-boot/desktop.mp4}"
MON="${QEMU_MON:-/tmp/qmon}"
FRAMES="$(mktemp -d)"
FPS=5

mkdir -p "$(dirname "$OUT")"

if [ ! -S "$MON" ]; then
  echo "no QEMU monitor at $MON — is the VM running?" >&2
  exit 1
fi

# Turn QEMU's binary PPM into a PNG. PPM P6 is easy enough to convert without
# ImageMagick, which is not always installed in this workspace.
ppm_to_png() {
  python3 - "$1" "$2" <<'PY'
import re, struct, sys, zlib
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
open(dst, 'wb').write(
    b'\x89PNG\r\n\x1a\n'
    + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0))
    + chunk(b'IDAT', zlib.compress(raw, 6))
    + chunk(b'IEND', b''))
PY
}

grab() {
  python3 - "$MON" "$1" <<'PY'
import socket, sys, time
mon, path = sys.argv[1], sys.argv[2]
s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
s.connect(mon)
s.settimeout(3)
try: s.recv(65536)
except Exception: pass
s.sendall(("screendump %s\n" % path).encode())
time.sleep(0.25)
s.close()
PY
}

echo "recording ${SECS}s at ${FPS}fps from $MON"
TOTAL=$((SECS * FPS))
N=0
while [ "$N" -lt "$TOTAL" ]; do
  PPM="$FRAMES/$(printf '%05d' "$N").ppm"
  grab "$PPM"
  if [ -f "$PPM" ]; then
    ppm_to_png "$PPM" "$FRAMES/$(printf '%05d' "$N").png"
    rm -f "$PPM"
  fi
  N=$((N + 1))
  sleep "$(python3 -c "print(1/$FPS)")"
  if [ $((N % 25)) -eq 0 ]; then
    echo "  captured $N/$TOTAL frames"
  fi
done

COUNT=$(ls "$FRAMES"/*.png 2>/dev/null | wc -l)
echo "captured $COUNT frames"

if [ "$COUNT" -lt 2 ]; then
  echo "not enough frames to encode" >&2
  exit 1
fi

# Poster frame: the last one, i.e. the settled desktop.
cp "$(ls "$FRAMES"/*.png | tail -1)" "${OUT%.mp4}.png"

ffmpeg -hide_banner -loglevel error -y \
  -framerate "$FPS" -pattern_type glob -i "$FRAMES/*.png" \
  -c:v libx264 -pix_fmt yuv420p -crf 20 -preset medium \
  -movflags +faststart "$OUT"

rm -rf "$FRAMES"
echo "video: $OUT"
echo "poster: ${OUT%.mp4}.png"
du -h "$OUT" | cut -f1 | xargs echo "size:"
