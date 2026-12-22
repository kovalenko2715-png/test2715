#!/usr/bin/env python3
"""Generate the Visual Effects built-in images: the surface patterns and the particle sprites.

Patterns (docs/specs/VFX-visual-effects.md R14, R55, D7): editor/resources/vfx/patterns/<name>.png,
256 x 256, 8-bit grey, tileable in both axes, one tile per unit of the surface's pattern
coordinate (uv x Tiling - Scroll: library/vfx_surface.glsl samples them with repeat wrap and
applies Contrast, Cutoff and Fill to the value). Row 0 is v = 0 (a disc's or ring's inner edge).
The Pattern tokens of engine/core/vfx/VfxLayerFields.cpp: clouds, flames, cells, sigil, streaks,
waves, dots (none has no image; texture is the layer's own). engine/core/vfx/VfxPatterns.h names
their resource paths (vfx/patterns/<name>.png).

Sprites: editor/resources/vfx/sprites/<name>.png, 64 x 64 RGBA (smoke 128 x 128), white with the
shape in alpha (straight, not premultiplied), top row first: the particle shader's v runs down
the quad and a stretched particle's head is its top edge. Particle Renderers name them as
vfx/sprites/<name>.png.

Ported from VFX.LAB js/engine.js (MIT, (c) 2026 Spellbound Labs): the hash h21, the value noise
vnP and fbmP (G_NOISE), the clouds, flames, streaks, waves and dots formulas of pattern(), and the
sprite distance functions of P_FS (glow, ring, star, streak, diamond, shard, cross, heart, drop,
vein; smoke's noisy blob). Changes: every lattice wraps in both axes (the reference wrapped x
only, for rings), so a tile repeats seamlessly; a tile holds two base noise cells per side (a
tile of one cell would be a single repeated blob), and the noise values are scaled to the
reference's own mean and spread so its Cutoff and Contrast values keep their meaning; the
streak sprite points up (the head); cells and the sigil are written here (the sigil is an
original ring-and-rune band, not the reference's).

Deterministic, pure Python (standard library only), a few seconds a pattern.

    python3 -I tools/vfx/gen_patterns.py            # writes the images
    python3 -I tools/vfx/gen_patterns.py --check    # fails if a committed image differs
"""

import argparse
import math
import struct
import sys
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent.parent
OUT = ROOT / "editor" / "resources" / "vfx"
PATTERN_SIZE = 256
SPRITE_SIZE = 64
SMOKE_SIZE = 128
# base noise cells per tile side (see the docstring)
CELLS = 2


# ------------------------------------------------------------------ PNG

def png(width, height, rows, colour_type):
    """rows: one bytes object per row (grey: 1 byte a pixel, RGBA: 4)"""
    raw = b"".join(b"\x00" + bytes(r) for r in rows)

    def chunk(kind, payload):
        return struct.pack(">I", len(payload)) + kind + payload + struct.pack(">I", zlib.crc32(kind + payload) & 0xFFFFFFFF)

    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, colour_type, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def to_byte(v):
    return max(0, min(255, int(math.floor(v * 255.0 + 0.5))))


# ------------------------------------------------------------------ the reference's noise (G_NOISE)

def fract(x):
    return x - math.floor(x)


def h21(x, y):
    """h21(p): p = fract(p * (123.34, 456.21)); p += dot(p, p + 45.32); fract(p.x * p.y)"""
    px = fract(x * 123.34)
    py = fract(y * 456.21)
    d = px * (px + 45.32) + py * (py + 45.32)
    return fract((px + d) * (py + d))


def fade(f):
    return f * f * (3.0 - 2.0 * f)


def value_noise(x, y, per_x, per_y):
    """vnP with the lattice wrapped in both axes (per_y None: y not wrapped, as the reference)"""
    ix, iy = math.floor(x), math.floor(y)
    fx, fy = fade(x - ix), fade(y - iy)
    x0, x1 = ix % per_x, (ix + 1) % per_x
    y0, y1 = (iy, iy + 1) if per_y is None else (iy % per_y, (iy + 1) % per_y)
    a = h21(x0, y0) + (h21(x1, y0) - h21(x0, y0)) * fx
    b = h21(x0, y1) + (h21(x1, y1) - h21(x0, y1)) * fx
    return a + (b - a) * fy


def fbm(x, y, per_x, per_y):
    """fbmP: four octaves, each twice the frequency and period, y offset 7.3 (decorrelation)"""
    amplitude, total = 0.5, 0.0
    for _ in range(4):
        total += amplitude * value_noise(x, y, per_x, per_y)
        x, y = x * 2.0, y * 2.0 + 7.3
        per_x *= 2
        if per_y is not None:
            per_y *= 2
        amplitude *= 0.5
    return total / 0.9375


def tile_fbm(u, v, cells_u, cells_v, octaves=5):
    """fbmP over one tile, every lattice wrapped at the tile's edge. Odd octaves turn the lattice 45
    degrees ((x + y, y - x) maps whole cells to whole cells, so the turned lattice wraps too): value
    noise on one grid at every scale shows its squares."""
    amplitude, total, norm = 0.5, 0.0, 0.0
    fu, fv = cells_u, cells_v
    for k in range(octaves):
        x, y = u * fu, v * fv + 7.3 * k
        if k % 2:
            g = math.gcd(fu, fv)
            total += amplitude * value_noise(x + y, y - x, g, g)
        else:
            total += amplitude * value_noise(x, y, fu, fv)
        norm += amplitude
        fu, fv = fu * 2, fv * 2
        amplitude *= 0.5
    return total / norm


def smoothstep(e0, e1, x):
    t = max(0.0, min(1.0, (x - e0) / (e1 - e0)))
    return t * t * (3.0 - 2.0 * t)


# ------------------------------------------------------------------ patterns: their raw values (before Contrast)

def clouds_ref(x, y):
    return fbm(x, y, 64, None)


def clouds(u, v):
    return tile_fbm(u, v, CELLS, CELLS)


def ridge(n):
    n = 1.0 - abs(2.0 * n - 1.0)
    return n * n


def flames_ref(x, y):
    return ridge(fbm(x, y, 64, None))


def flames(u, v):
    # stretched along v (twice as many cells across as along): flames and cracks run with v
    return ridge(tile_fbm(u, v, CELLS * 2, CELLS))


def streaks_ref(x, y):
    n = value_noise(x * 4.0, y * 0.22, 256, None) * 0.65 + value_noise(x * 9.0, y * 0.5 + 3.1, 576, None) * 0.35
    return n * n * 1.7


def streaks(u, v):
    # the reference's 4 and 9 lines a unit; along v its 0.22 and 0.5 cells a unit round to 1 and 2
    n = value_noise(u * 4.0, v, 4, 1) * 0.65 + value_noise(u * 9.0, v * 2.0 + 3.1, 9, 2) * 0.35
    return n * n * 1.7


def waves_ref(x, y):
    return 0.5 + 0.5 * math.sin(6.28318 * (y + 0.25 * math.sin(6.28318 * x) + 0.45 * fbm(x, y, 64, None)))


def waves(u, v):
    return 0.5 + 0.5 * math.sin(6.28318 * (v + 0.25 * math.sin(6.28318 * u) + 0.45 * clouds(u, v)))


def cells(u, v):
    """F1 Worley (the reference's voroP: a feature point per cell at (h21(c), h21(c + 19.7))), as 1 - F1"""
    x, y = u * CELLS, v * CELLS
    ix, iy = math.floor(x), math.floor(y)
    fx, fy = x - ix, y - iy
    best = 1.0e9
    for gy in (-1, 0, 1):
        for gx in (-1, 0, 1):
            cx, cy = (ix + gx) % CELLS, (iy + gy) % CELLS
            ox, oy = h21(cx, cy), h21(cx + 19.7, cy + 19.7)
            best = min(best, math.hypot(gx + ox - fx, gy + oy - fy))
    return max(0.0, 1.0 - best)


def dots(u, v):
    """the reference's dot grid (a disc a cell, radius .14 + .34 h21(id)), as a cone that is 0.5 at the
    disc's edge so Contrast and Cutoff set the dot size; neighbours count, so big dots stay round"""
    x, y = u * CELLS, v * CELLS
    ix, iy = math.floor(x), math.floor(y)
    best = 0.0
    for gy in (-1, 0, 1):
        for gx in (-1, 0, 1):
            cx, cy = ix + gx, iy + gy
            r = 0.14 + 0.34 * h21(cx % CELLS + 3.7, cy % CELLS + 3.7)
            d = math.hypot(x - (cx + 0.5), y - (cy + 0.5))
            best = max(best, 0.5 + 0.5 * (r - d) / r)
    return max(0.0, min(1.0, best))


# the sigil (original): one sector of a magic circle a tile, u around and v outward

def line(d, width, aa):
    return 1.0 - smoothstep(width * 0.5, width * 0.5 + aa, abs(d))


def segment_distance(px, py, ax, ay, bx, by):
    dx, dy = bx - ax, by - ay
    t = max(0.0, min(1.0, ((px - ax) * dx + (py - ay) * dy) / (dx * dx + dy * dy)))
    return math.hypot(px - ax - dx * t, py - ay - dy * t)


# a 3 x 3 grid of points; a glyph is a few strokes between neighbours
GLYPH_STROKES = [((0, 0), (1, 0)), ((1, 0), (2, 0)), ((0, 1), (1, 1)), ((1, 1), (2, 1)), ((0, 2), (1, 2)), ((1, 2), (2, 2)),
                 ((0, 0), (0, 1)), ((0, 1), (0, 2)), ((1, 0), (1, 1)), ((1, 1), (1, 2)), ((2, 0), (2, 1)), ((2, 1), (2, 2)),
                 ((0, 0), (1, 1)), ((2, 0), (1, 1)), ((0, 2), (1, 1)), ((2, 2), (1, 1))]
GLYPHS = 4                  # glyphs a tile
GLYPH_BAND = (0.665, 0.825)  # v range of the rune band
AA = 1.6 / PATTERN_SIZE


def glyph_strokes(index):
    chosen = [s for k, s in enumerate(GLYPH_STROKES) if h21(index * 3.1 + 11.0, k * 1.7 + 5.0) > 0.62]
    if len(chosen) < 3:
        chosen = GLYPH_STROKES[index % 4::4][:3]
    # a vertical stem keeps each mark reading as a character
    stem = ((1, 0), (1, 1)) if index % 2 == 0 else ((1, 1), (1, 2))
    return chosen + [stem]


GLYPH_TABLE = [glyph_strokes(i) for i in range(GLYPHS)]


def sigil(u, v):
    s = 0.0
    # concentric arcs: a double outer rim, the rune band's edges, an inner ring and a hub ring
    for r, w in ((0.955, 0.022), (0.905, 0.008), (0.845, 0.009), (0.645, 0.009), (0.315, 0.014), (0.18, 0.01)):
        s = max(s, line(v - r, w, AA))
    # ticks between the rims: 24 a tile, every sixth long
    tick = fract(u * 24.0 + 0.5) - 0.5
    long_tick = abs(fract(u * 4.0 + 0.5) - 0.5) < 1.0 / 48.0
    top = 0.9 if not long_tick else 0.94
    if 0.85 <= v <= top:
        s = max(s, line(tick / 24.0, 0.005 if not long_tick else 0.008, AA))
    # the rune band: a glyph a cell, separated by small diamonds
    lo, hi = GLYPH_BAND
    if lo - 0.02 <= v <= hi + 0.02:
        cell = math.floor(u * GLYPHS) % GLYPHS
        cu = fract(u * GLYPHS)
        gx = (cu - 0.5) * (1.0 / GLYPHS) / (hi - lo) * 1.6 + 0.5    # the glyph box, square in u and v units
        gy = (v - lo) / (hi - lo)
        px, py = gx * 2.0, gy * 2.0                                  # grid units 0..2
        width = 0.016 / (hi - lo) * 2.0
        aa = AA / (hi - lo) * 2.0
        for (a, b) in GLYPH_TABLE[cell]:
            d = segment_distance(px, py, a[0], a[1], b[0], b[1])
            s = max(s, line(d, width, aa))
        # the divider between glyphs: a small diamond at the cell edge
        du = abs(fract(u * GLYPHS + 0.5) - 0.5) / GLYPHS
        dv = abs(v - (lo + hi) * 0.5)
        s = max(s, 1.0 - smoothstep(0.0, AA * 1.5, du * 2.2 + dv - 0.018))
    # a zigzag star between the inner rings, two points a tile
    if 0.3 <= v <= 0.66:
        tri = abs(fract(u * 2.0) - 0.5) * 2.0
        zig = 0.33 + tri * 0.3
        s = max(s, line((v - zig) * 0.75, 0.012, AA))
    # spokes from the hub to the inner ring, at the tile edges and centre
    spoke = abs(fract(u * 2.0 + 0.5) - 0.5) / 2.0
    if 0.18 <= v <= 0.315:
        s = max(s, line(spoke * v * 6.28318, 0.01, AA))
    return s


# patterns whose raw values keep the reference's statistics: (ours, the reference's)
NOISE_PATTERNS = {"clouds": (clouds, clouds_ref), "flames": (flames, flames_ref), "streaks": (streaks, streaks_ref),
                  "waves": (waves, waves_ref)}
SHAPE_PATTERNS = {"cells": cells, "sigil": sigil, "dots": dots}
PATTERNS = ["clouds", "flames", "cells", "sigil", "streaks", "waves", "dots"]


def mean_std(values):
    n = float(len(values))
    m = sum(values) / n
    return m, math.sqrt(max(1e-12, sum((x - m) * (x - m) for x in values) / n))


def reference_stats(fn):
    """the reference pattern's mean and spread over 64 x 64 units, on a fixed grid"""
    return mean_std([fn(i * 0.517 + 0.13, j * 0.533 + 0.29) for j in range(96) for i in range(96)])


def pattern_values(name):
    n = PATTERN_SIZE
    if name in NOISE_PATTERNS:
        ours, ref = NOISE_PATTERNS[name]
        values = [ours((i + 0.5) / n, (j + 0.5) / n) for j in range(n) for i in range(n)]
        m, s = mean_std(values)
        rm, rs = reference_stats(ref)
        values = [rm + (x - m) * rs / s for x in values]
    else:
        fn = SHAPE_PATTERNS[name]
        values = [fn((i + 0.5) / n, (j + 0.5) / n) for j in range(n) for i in range(n)]
    return [max(0.0, min(1.0, x)) for x in values]


def pattern_png(name):
    n = PATTERN_SIZE
    values = pattern_values(name)
    rows = [[to_byte(values[j * n + i]) for i in range(n)] for j in range(n)]
    return png(n, n, rows, 0)


# ------------------------------------------------------------------ sprites (P_FS), in the quad's [-1, 1] space, y up

def sd_streak(x, y):
    # the reference's teardrop along +x, turned to point up: the head at the top
    along, across = y, x
    w = 0.26 * max(0.0, min(1.0, (along + 1.0) / 1.75)) ** 1.4
    return max(abs(across) - w, (along - 0.75) * 0.8 + abs(across) * 0.6 - 0.1)


def sd_star(x, y):
    return (math.sqrt(abs(x)) + math.sqrt(abs(y)) - 0.92) * 0.6


def sd_ring(x, y):
    return abs(math.hypot(x, y) - 0.72) - 0.1


def sd_diamond(x, y):
    return (abs(x) * 1.7 + abs(y) - 0.86) * 0.55


def sd_shard(x, y):
    return max(max(x * 0.9 + y * 0.44 - 0.34, -x * 0.75 + y * 0.66 - 0.3), -y * 0.9 - x * 0.25 - 0.5)


def sd_cross(x, y):
    return min(max(abs(x) - 0.17, abs(y) - 0.85), max(abs(y) - 0.17, abs(x) - 0.85))


def sd_heart(x, y):
    # the reference's heart, shrunk a little so its lobes clear the quad's sides
    return sd_heart_ref(x * 1.12, y * 1.12 + 0.06) / 1.12


def sd_heart_ref(x, y):
    qx, qy = abs(x) / 1.6, (y + 0.8) / 1.6
    if qy + qx > 1.0:
        d = math.hypot(qx - 0.25, qy - 0.75) - 0.35355
    else:
        ax, ay = qx, qy - 1.0
        k = 0.5 * max(qx + qy, 0.0)
        bx, by = qx - k, qy - k
        d = math.sqrt(min(ax * ax + ay * ay, bx * bx + by * by)) * (1.0 if qx - qy > 0 else -1.0)
    return d * 1.6


def sd_drop(x, y):
    if y < -0.3:
        return math.hypot(x, y + 0.3) - 0.45
    return max(abs(x) - 0.45 * (1.0 - (y + 0.3) / 1.15), y - 0.85)


def sd_vein(x, y):
    qx, qy = abs(x), abs(y)
    return max(abs(math.hypot(qx - 0.8, qy - 0.8) - 0.55) - 0.11, max(qx - 0.8, qy - 0.8))


def coverage(d, soft):
    return 1.0 - smoothstep(-soft * 0.5 - 0.012, soft * 0.5 + 0.012, d)


def halo(a, d, x, y, amount):
    # faded out before the quad's edge (round: the reference's square fade showed as a box)
    box = 1.0 - smoothstep(0.72, 1.0, math.hypot(x, y))
    return max(0.0, min(1.0, a + amount * math.exp(-max(d, 0.0) * 5.0) * box * (1.0 - a) * 0.75))


# name: (distance function, softness, halo); softness is the reference's `soft` at the presets' values
SPRITES = {
    "star": (sd_star, 0.04, 0.5),
    "streak": (sd_streak, 0.05, 0.0),
    "shard": (sd_shard, 0.02, 0.0),
    "ring": (sd_ring, 0.06, 0.0),
    "diamond": (sd_diamond, 0.04, 0.0),
    "cross": (sd_cross, 0.04, 0.0),
    "heart": (sd_heart, 0.03, 0.0),
    "drop": (sd_drop, 0.02, 0.0),
    "vein": (sd_vein, 0.02, 0.0),
}
SPRITE_NAMES = ["star", "streak", "smoke", "shard", "ring", "diamond", "cross", "heart", "drop", "glow", "vein"]
SUPERSAMPLE = 3


def sprite_pixels(name):
    """(size, [(r, g, b, a)] rows top first, floats 0..1)"""
    size = SMOKE_SIZE if name == "smoke" else SPRITE_SIZE
    pixels = []
    for j in range(size):
        for i in range(size):
            rgb, alpha = 1.0, 0.0
            for sj in range(SUPERSAMPLE):
                for si in range(SUPERSAMPLE):
                    x = ((i + (si + 0.5) / SUPERSAMPLE) / size) * 2.0 - 1.0
                    y = 1.0 - ((j + (sj + 0.5) / SUPERSAMPLE) / size) * 2.0
                    alpha += sprite_alpha(name, x, y)
            alpha /= SUPERSAMPLE * SUPERSAMPLE
            if name == "smoke":
                rgb = smoke_shade(((i + 0.5) / size) * 2.0 - 1.0, 1.0 - ((j + 0.5) / size) * 2.0)
            pixels.append((rgb, alpha))
    return size, pixels


def sprite_alpha(name, x, y):
    r = math.hypot(x, y)
    if name == "glow":
        # the reference's glow at soft .15: a Gaussian, gone before the quad's edge
        return math.exp(-r * r * (9.0 + (3.0 - 9.0) * 0.15)) * (1.0 - smoothstep(0.7, 1.0, r))
    if name == "smoke":
        # the reference's noisy blob (its seed fixed), soft edged, a little thinner where the noise is low
        n = fbm(x * 1.4 + 3.3, y * 1.4 + 5.1, 64, None)
        d = r - 0.62 + (n - 0.5) * 0.6
        a = coverage(d, 0.3)
        return a * (0.72 + 0.28 * smoothstep(0.25, 0.75, fbm(x * 2.6 + 9.0, y * 2.6 + 1.0, 64, None)))
    fn, soft, glow = SPRITES[name]
    d = fn(x, y)
    a = coverage(d, soft)
    return halo(a, d, x, y, glow) if glow > 0 else a


def smoke_shade(x, y):
    # the reference's two-tone shade (.45), lit from the top left, baked in: the colour multiplies it
    sh = smoothstep(-0.06, 0.06, x * -0.45 + y * 0.6 + (fbm(x * 1.8 + 2.0, y * 1.8 + 4.0, 64, None) - 0.5) * 0.7 + 0.12)
    return 1.0 - 0.45 + 0.45 * sh


def sprite_png(name):
    size, pixels = sprite_pixels(name)
    rows = []
    for j in range(size):
        row = []
        for i in range(size):
            rgb, a = pixels[j * size + i]
            c = to_byte(rgb)
            row += [c, c, c, to_byte(a)]
        rows.append(row)
    return png(size, size, rows, 6)


# ------------------------------------------------------------------ main

def outputs():
    files = {}
    for name in PATTERNS:
        files[OUT / "patterns" / (name + ".png")] = pattern_png(name)
    for name in SPRITE_NAMES:
        files[OUT / "sprites" / (name + ".png")] = sprite_png(name)
    return files


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--check", action="store_true", help="compare with the committed images instead of writing them")
    args = parser.parse_args()
    files = outputs()
    if args.check:
        stale = [p for p, data in files.items() if not p.exists() or p.read_bytes() != data]
        for p in stale:
            print(f"{p.relative_to(ROOT)} is out of date: run tools/vfx/gen_patterns.py", file=sys.stderr)
        if stale:
            return 1
        print(f"{len(files)} images are current")
        return 0
    for p, data in files.items():
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(data)
    print(f"wrote {len(files)} images under {OUT.relative_to(ROOT)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
