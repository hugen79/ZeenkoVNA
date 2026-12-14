#!/usr/bin/env python3
"""Generate the ZeenkoVNA icon (PNG set + Windows .ico + SVG source).

Same visual family as the sibling projects: a near-black rounded square, a grey Smith-chart grid,
one bold trace loop and a marker. WebVNA uses a pink loop with a round marker, DroidVNA a cyan
aliasing hook; ZeenkoVNA uses the app's own accent blue for the trace and the triangular marker the
charts actually draw.

Run from anywhere (paths are relative to this file):

    python tools/make_icon.py           # rewrite res/zeenkovna*.png, res/zeenkovna.ico, res/zeenkovna.svg
"""
from __future__ import annotations

import math
import os

from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
RES = os.path.normpath(os.path.join(HERE, "..", "res"))

BG = "#0b1116"          # shared near-black of the family
GRID = "#333c48"        # Smith chart grid (dimmed so the trace stays dominant)
GRID_W = 2.2            # in the 64-unit design space
TRACE = "#3d8bff"       # the app's accent blue, brightened for a dark tile
TRACE_W = 3.8
MARKER = "#ffb74d"      # marker triangle (the app draws triangles, not dots)
SS = 8                  # supersampling factor

# The trace loop, as three cubic Béziers in the 64-unit space (same shape as WebVNA's favicon, so
# the two icons read as one family).
BEZIERS = [
    ((41.0, 17.0), (27.0, 15.0), (17.0, 24.0), (17.0, 33.0)),
    ((17.0, 33.0), (17.0, 42.0), (26.0, 48.0), (34.0, 45.0)),
    ((34.0, 45.0), (41.0, 42.0), (42.0, 35.0), (38.0, 32.0)),
]


def bezier(p0, p1, p2, p3, steps=64):
    pts = []
    for i in range(steps + 1):
        t = i / steps
        u = 1.0 - t
        x = u**3 * p0[0] + 3 * u**2 * t * p1[0] + 3 * u * t**2 * p2[0] + t**3 * p3[0]
        y = u**3 * p0[1] + 3 * u**2 * t * p1[1] + 3 * u * t**2 * p2[1] + t**3 * p3[1]
        pts.append((x, y))
    return pts


def draw_icon(size: int) -> Image.Image:
    """Render one size, antialiased through supersampling."""
    px = size * SS
    k = px / 64.0
    img = Image.new("RGBA", (px, px), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)

    def s(v: float) -> float:
        return v * k

    def box(x0, y0, x1, y1):
        return [s(x0), s(y0), s(x1), s(y1)]

    # tile
    d.rounded_rectangle(box(0, 0, 64, 64), radius=s(14), fill=BG)

    # Smith chart grid
    w = max(1, round(s(GRID_W)))
    d.ellipse(box(32 - 23.5, 32 - 23.5, 32 + 23.5, 32 + 23.5), outline=GRID, width=w)
    d.ellipse(box(40 - 15.7, 32 - 15.7, 40 + 15.7, 32 + 15.7), outline=GRID, width=w)
    d.ellipse(box(48 - 7.8, 32 - 7.8, 48 + 7.8, 32 + 7.8), outline=GRID, width=w)
    d.line([(s(8.5), s(32)), (s(55.5), s(32))], fill=GRID, width=w)
    outer = box(8.5, 8.5, 55.5, 55.5)
    d.arc(outer, 270, 360, fill=GRID, width=w)   # upper right quarter
    d.arc(outer, 0, 90, fill=GRID, width=w)      # lower right quarter

    # Trace loop. Stamping a round brush along the path gives a smooth stroke at every size;
    # PIL's polyline joints leave a serrated edge on wide curves.
    pts = []
    for seg in BEZIERS:
        pts.extend(bezier(*seg, steps=400))
    r = s(TRACE_W) / 2.0
    for x, y in pts:
        cx, cy = s(x), s(y)
        d.ellipse([cx - r, cy - r, cx + r, cy + r], fill=TRACE)

    # Marker at the end of the loop: the same equilateral, point-down triangle the charts draw
    # (two corners on top, apex at the bottom), just in the icon's accent orange.
    side = 8.6
    height = side * math.sqrt(3.0) / 2.0
    cx = 38.4
    top = 27.6
    tri = [(cx - side / 2.0, top), (cx + side / 2.0, top), (cx, top + height)]
    d.polygon([(s(x), s(y)) for x, y in tri], fill=MARKER)

    return img.resize((size, size), Image.LANCZOS)


SVG = """<?xml version="1.0" encoding="UTF-8"?>
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 64 64" width="64" height="64">
  <!-- ZeenkoVNA: Smith chart, one trace loop and the point-down marker triangle the charts draw -->
  <rect width="64" height="64" rx="14" fill="{bg}"/>
  <g fill="none" stroke="{grid}" stroke-width="{gw}">
    <circle cx="32" cy="32" r="23.5"/>
    <circle cx="40" cy="32" r="15.7"/>
    <circle cx="48" cy="32" r="7.8"/>
    <path d="M8.5 32h47"/>
    <path d="M55.5 32a23.5 23.5 0 0 0-23.5-23.5M55.5 32a23.5 23.5 0 0 1-23.5 23.5"/>
  </g>
  <path d="M41 17c-14-2-24 7-24 16 0 9 9 15 17 12 7-3 8-10 4-13" fill="none"
        stroke="{trace}" stroke-width="{tw}" stroke-linecap="round"/>
  <path d="M34.1 27.6h8.6L38.4 35.05z" fill="{marker}"/>
</svg>
"""


def main() -> None:
    os.makedirs(RES, exist_ok=True)
    sizes = (16, 24, 32, 48, 64, 128, 256)
    rendered = {}
    for size in sizes:
        img = draw_icon(size)
        rendered[size] = img
        img.save(os.path.join(RES, f"zeenkovna-{size}.png"))
    # .ico: Pillow picks each size from the 256 render; every entry is LANCZOS-downscaled
    rendered[256].save(os.path.join(RES, "zeenkovna.ico"),
                       sizes=[(s, s) for s in sizes])
    with open(os.path.join(RES, "zeenkovna.svg"), "w", encoding="utf-8", newline="\n") as f:
        f.write(SVG.format(bg=BG, grid=GRID, gw=GRID_W, trace=TRACE, tw=TRACE_W, marker=MARKER))
    print("wrote", RES, sorted(os.listdir(RES)))


if __name__ == "__main__":
    main()
