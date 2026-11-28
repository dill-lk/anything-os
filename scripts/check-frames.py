#!/usr/bin/env python3
"""
Check the rendered frames in artifacts/glass/v3.

Every image in the README is a claim. This script turns those claims into
numbers so they can fail: the dock tiles must be a real size and readable
against the slab, each app window must have a content sheet with text on it,
and every frame must be layered rather than a flat fill.

It exists because the dock shipped broken twice - first because the shape
primitive drew every rounded rect too small, then because a tile disappeared
into the dock once the glass material actually loaded. Both were visible to
this kind of measurement and invisible to "the build succeeded".

Writes a JUnit report so a pass is a file, not a memory.
"""
import sys
import os

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from importlib import import_module

probe = import_module('probe-frame')

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
V = os.path.join(ROOT, 'artifacts', 'glass', 'v3')

# Dock geometry, mirrored from native/theme.h and native/desktop.c.
DOCK_X, DOCK_Y, DOCK_H = 551, 904, 84
DOCK_ICON, DOCK_GAP, DOCK_PAD = 54, 14, 18

# Window rects as reported by --clean --ui <app> on a 1600x1000 canvas.
WINDOWS = {
    'calculator':     (601, 60, 318, 468),
    'system-monitor': (517, 60, 486, 430),
    'about':          (480, 60, 560, 470),
    'terminal':       (430, 60, 660, 420),
}

results = []


def check(name, cond, detail=''):
    results.append((name, bool(cond), detail))


def lum(px):
    return (px[0] + px[1] + px[2]) / 3.0


def load(name):
    return probe.Img(os.path.join(V, name))


def main():
    # --- the frames exist at all --------------------------------------
    expected = ['desktop-cpu.png', 'calculator-cpu.png', 'system-monitor-cpu.png',
                'about-cpu.png', 'terminal-cpu.png', 'control-centre-cpu.png',
                'spotlight-cpu.png', 'glass-settings-cpu.png', 'install-welcome.png']
    missing = [n for n in expected if not os.path.exists(os.path.join(V, n))]
    check('all nine frames are present', not missing, ', '.join(missing))

    if missing:
        return report()

    # --- dock ---------------------------------------------------------
    d = load('desktop-cpu.png')
    slab = sum(lum(d.at(DOCK_X + 79, y)) for y in (930, 950, 960)) / 3.0

    for i in range(7):
        ix = DOCK_X + DOCK_PAD + i * (DOCK_ICON + DOCK_GAP)
        iy = DOCK_Y + (DOCK_H - DOCK_ICON) // 2
        vals = sorted(lum(d.at(x, y))
                      for y in range(iy + 3, iy + DOCK_ICON - 3)
                      for x in range(ix + 3, ix + DOCK_ICON - 3))
        med = vals[len(vals) // 2]
        ink = max(abs(v - med) for v in vals)
        sep = abs(med - slab)
        # The glyph must be visible on the tile, and the tile must be a
        # distinct object rather than a patch of the dock's own colour.
        check('dock tile %d glyph is legible' % i, ink > 55,
              'ink deviation %.0f' % ink)
        check('dock tile %d separates from the slab' % i, sep > 24,
              'body %.0f vs slab %.0f = %.0f steps' % (med, slab, sep))

    # Tile bodies must not all be the same colour, or they read as one bar.
    bodies = []
    for i in range(7):
        ix = DOCK_X + DOCK_PAD + i * (DOCK_ICON + DOCK_GAP)
        iy = DOCK_Y + (DOCK_H - DOCK_ICON) // 2
        vals = sorted(lum(d.at(x, y))
                      for y in range(iy + 15, iy + 40)
                      for x in range(ix + 15, ix + 40))
        bodies.append(vals[len(vals) // 2])
    check('the dock tiles are distinguishable from each other',
          max(bodies) - min(bodies) > 90,
          'body luminance spread %.0f' % (max(bodies) - min(bodies)))

    # --- app windows ---------------------------------------------------
    for name, (X, Y, W, H) in WINDOWS.items():
        im = load(name + '-cpu.png')
        # Terminal and Calculator are dark apps, the other two draw a light
        # sheet. Either way the panel must be near-uniform across the middle,
        # which is what a sheet is for.
        a = im.at(X + W // 2 - 40, Y + H - 90)
        b = im.at(X + W // 2 + 40, Y + H - 90)
        check('%s window has a uniform content surface' % name,
              max(abs(a[0] - b[0]), abs(a[1] - b[1]), abs(a[2] - b[2])) < 12,
              '%s vs %s' % (a, b))

        dark = sum(1 for y in range(Y + 40, Y + H - 30, 2)
                   for x in range(X + 16, X + W - 16, 2)
                   if max(im.at(x, y)) < 95)
        check('%s window actually draws content' % name, dark > 300,
              '%d content pixels' % dark)

    # --- shell surfaces are layered, not flat --------------------------
    for name in ['desktop-cpu', 'control-centre-cpu', 'spotlight-cpu',
                 'glass-settings-cpu', 'install-welcome']:
        im = load(name + '.png')
        uniq = len({im.at(x, y) for y in range(0, 1000, 29)
                    for x in range(0, 1600, 29)})
        check('%s is a composed frame, not a fill' % name, uniq > 400,
              '%d distinct sampled colours' % uniq)

    return report()


def report():
    failures = [r for r in results if not r[1]]
    for name, ok, detail in results:
        print('  %s %s%s' % ('ok  ' if ok else 'FAIL', name,
                             ('  (%s)' % detail) if detail else ''))
    print('\n%d checks, %d failed' % (len(results), len(failures)))

    out = os.path.join(ROOT, 'test-results')
    os.makedirs(out, exist_ok=True)
    with open(os.path.join(out, 'frames.xml'), 'w') as f:
        f.write('<?xml version="1.0" encoding="UTF-8"?>\n')
        f.write('<testsuite name="frames" tests="%d" failures="%d">\n'
                % (len(results), len(failures)))
        for name, ok, detail in results:
            esc = (name.replace('&', '&amp;').replace('<', '&lt;')
                       .replace('>', '&gt;').replace('"', '&quot;'))
            f.write('  <testcase name="%s">' % esc)
            if ok:
                f.write('</testcase>\n')
            else:
                d = (detail.replace('&', '&amp;').replace('<', '&lt;')
                           .replace('>', '&gt;').replace('"', '&quot;'))
                f.write('<failure message="%s"/></testcase>\n' % d)
        f.write('</testsuite>\n')
    print('junit report: test-results/frames.xml')
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
