#!/usr/bin/env python3
"""
Probe rendered frames.

PIL is not installed in this workspace, so PNGs are decoded by hand: parse the
IHDR, concatenate the IDAT stream, inflate, and undo the per-scanline filters.
That is enough for the RGBA/RGB truecolour images this desktop writes.

The point of this script is to answer questions like "is the Control Centre
actually on screen and is it laid out as a grid of tiles", which a file-size
check cannot answer and a screenshot cannot prove on its own.
"""
import struct
import sys
import zlib


def decode(path):
    data = open(path, 'rb').read()
    assert data[:8] == b'\x89PNG\r\n\x1a\n', 'not a PNG'
    pos = 8
    w = h = bitdepth = ctype = None
    idat = []
    while pos < len(data):
        ln, = struct.unpack('>I', data[pos:pos + 4])
        typ = data[pos + 4:pos + 8]
        chunk = data[pos + 8:pos + 8 + ln]
        pos += 12 + ln
        if typ == b'IHDR':
            w, h, bitdepth, ctype = struct.unpack('>IIBB', chunk[:10])
        elif typ == b'IDAT':
            idat.append(chunk)
        elif typ == b'IEND':
            break
    raw = zlib.decompress(b''.join(idat))
    assert bitdepth == 8, f'bit depth {bitdepth} unsupported'
    nch = {0: 1, 2: 3, 4: 2, 6: 4}[ctype]
    stride = w * nch
    out = bytearray(h * stride)
    prev = bytearray(stride)
    p = 0
    for y in range(h):
        f = raw[p]
        p += 1
        line = bytearray(raw[p:p + stride])
        p += stride
        if f == 1:
            for i in range(nch, stride):
                line[i] = (line[i] + line[i - nch]) & 0xFF
        elif f == 2:
            for i in range(stride):
                line[i] = (line[i] + prev[i]) & 0xFF
        elif f == 3:
            for i in range(stride):
                a = line[i - nch] if i >= nch else 0
                line[i] = (line[i] + ((a + prev[i]) >> 1)) & 0xFF
        elif f == 4:
            for i in range(stride):
                a = line[i - nch] if i >= nch else 0
                b = prev[i]
                c = prev[i - nch] if i >= nch else 0
                pa, pb, pc = abs(b - c), abs(a - c), abs(a + b - 2 * c)
                pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                line[i] = (line[i] + pr) & 0xFF
        out[y * stride:(y + 1) * stride] = line
        prev = line
    return w, h, nch, out


class Img:
    def __init__(self, path):
        self.w, self.h, self.nch, self.px = decode(path)

    def at(self, x, y):
        i = (y * self.w + x) * self.nch
        p = self.px
        return (p[i], p[i + 1], p[i + 2])

    def region_stats(self, x0, y0, x1, y1):
        """Mean colour and spread inside a rectangle."""
        n = 0
        sr = sg = sb = 0
        mn, mx = 999, -1
        for y in range(y0, y1, 2):
            for x in range(x0, x1, 2):
                r, g, b = self.at(x, y)
                sr += r; sg += g; sb += b
                lum = (r * 299 + g * 587 + b * 114) // 1000
                mn = min(mn, lum); mx = max(mx, lum)
                n += 1
        return (sr / n, sg / n, sb / n, mx - mn)

    def diff_count(self, other, x0, y0, x1, y1, thresh=8):
        """Pixels differing by more than `thresh` in any channel."""
        n = 0
        for y in range(y0, y1, 2):
            for x in range(x0, x1, 2):
                a = self.at(x, y)
                b = other.at(x, y)
                if (abs(a[0] - b[0]) > thresh or abs(a[1] - b[1]) > thresh
                        or abs(a[2] - b[2]) > thresh):
                    n += 1
        return n


def main():
    if len(sys.argv) < 2:
        print('usage: probe-frame.py FILE [FILE ...]')
        return 1
    for path in sys.argv[1:]:
        im = Img(path)
        print(f'{path}: {im.w}x{im.h} ch={im.nch}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
