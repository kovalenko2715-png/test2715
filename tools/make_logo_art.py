#!/usr/bin/env python3
"""Generate every JasperEngine icon and logo raster from the logo SVG.

The master is editor/resources/icons/jasperengine-logo.svg (a 1250x1250 viewBox, black and white
only, with a white sticker outline so it reads on dark and light backgrounds). This script only
scales, pads and rasterises it; edit the SVG, not the outputs, and re-run:

    uv run --no-project --with cairosvg --with pillow python tools/make_logo_art.py

The README header (docs/images/readme/jasperengine-header.svg: the logo beside the "JasperEngine"
wordmark, outlined so GitHub needs no web font) takes its outlines from Titan One (SIL Open Font
License 1.1, Rodrigo Fuenzalida, https://github.com/google/fonts/tree/main/ofl/titanone). The font
is not committed, so the header is only rebuilt when it is given:

    uv run --no-project --with cairosvg --with pillow --with fonttools --with uharfbuzz \\
        python tools/make_logo_art.py --font <dir>/TitanOne-Regular.ttf
"""

import argparse
import io
import re
from pathlib import Path

import cairosvg
from PIL import Image, ImageChops

ROOT = Path(__file__).resolve().parent.parent
ICONS = ROOT / "editor/resources/icons"
LOGO_SVG = ICONS / "jasperengine-logo.svg"
HEADER_SVG = ROOT / "docs/images/readme/jasperengine-header.svg"
ANDROID_RES = ROOT / "engine/workspaces/androidstudio/app/src/main/res"
XCODE = ROOT / "engine/workspaces/xcode"

# The one flat colour behind the logo wherever an icon needs a background or must be opaque: the iOS
# App Store icon, the macOS icon's body, Android's adaptive and round icons, an exported web game's
# loading page (engine/platform/emscripten/web) and a project icon's transparency on iOS
# (Exporter::flattenAppIcon). Change it in all of those together.
BACKGROUND = "#1a1a1a"

WORDMARK = "JasperEngine"
# The logo's white sticker border is about 25 of its 1250 units: the wordmark gets the same one.
STICKER = 25.0

# Margin around the artwork, as a fraction of the icon's side, per platform convention.
DESKTOP_MARGIN = 0.03  # Windows .ico, Linux hicolor, the window icon: fill the cell
ANDROID_MARGIN = 2.0 / 48.0  # legacy launcher icon: 44 dp of live area in the 48 dp asset
MACOS_MARGIN = 100.0 / 1024.0  # macOS app icon grid: an 824 px body on the 1024 px canvas
MACOS_RADIUS = 185.4 / 1024.0  # the body's corner radius on that grid
IOS_MARGIN = 0.16  # the logo clear of the corners iOS masks off the full-bleed square
BODY_MARGIN = 0.10  # the logo inside the macOS body, as a fraction of the body
# Android adaptive icon: a 108 dp layer, of which a 66 dp circle is never masked off
ADAPTIVE_DP = 108.0
SAFE_DP = 66.0


def svg_root(svg):
    return re.search(r"<svg\b[^>]*>", svg)


def view_box(svg):
    return [float(v) for v in re.search(r'viewBox="([^"]+)"', svg_root(svg).group(0)).group(1).split()]


def with_view(svg, box, width, height):
    """The SVG with its root's viewBox and pixel size replaced (the artwork itself untouched)."""
    root = svg_root(svg)
    tag = re.sub(r'\s(width|height|viewBox)="[^"]*"', "", root.group(0))
    tag = tag.replace("<svg", f'<svg width="{width}" height="{height}" viewBox="{" ".join(f"{v:g}" for v in box)}"', 1)
    return svg[:root.start()] + tag + svg[root.end():]


def rasterise(svg, box, width, height):
    png = cairosvg.svg2png(bytestring=with_view(svg, box, width, height).encode(), output_width=width, output_height=height)
    return Image.open(io.BytesIO(png)).convert("RGBA")


def content_box(svg):
    """The artwork's bounds in viewBox units, measured at one pixel per unit."""
    x, y, w, h = view_box(svg)
    alpha = rasterise(svg, (x, y, w, h), round(w), round(h)).getchannel("A")
    left, top, right, bottom = alpha.point(lambda a: 255 if a > 8 else 0).getbbox()
    return x + left, y + top, right - left, bottom - top


def square_icon(svg, size, margin):
    """The artwork centred in a size x size transparent square, `margin` of the side on each edge."""
    x, y, w, h = content_box(svg)
    side = max(w, h) / (1.0 - 2.0 * margin)
    box = (x + w / 2 - side / 2, y + h / 2 - side / 2, side, side)
    return rasterise(svg, box, size, size)


def logo_body(svg):
    """The artwork's elements: everything inside the root <svg>."""
    root = svg_root(svg)
    return svg[root.end():svg.rindex("</svg>")]


def placed(svg, size, back, logo_box):
    """A size x size image: `back` (SVG elements in a 1 x 1 space, "" for none) under the logo fitted
    to logo_box (x, y, w, h, also of the 1 x 1 space)."""
    x, y, w, h = content_box(svg)
    lx, ly, lw, lh = logo_box
    composed = (
        f'<svg xmlns="http://www.w3.org/2000/svg" width="{size}" height="{size}" viewBox="0 0 1 1">{back}'
        f'<svg x="{lx}" y="{ly}" width="{lw}" height="{lh}" viewBox="{x:g} {y:g} {w:g} {h:g}">{logo_body(svg)}</svg></svg>'
    )
    png = cairosvg.svg2png(bytestring=composed.encode(), output_width=size, output_height=size)
    return Image.open(io.BytesIO(png)).convert("RGBA")


def inset(margin):
    return (margin, margin, 1.0 - 2.0 * margin, 1.0 - 2.0 * margin)


def ios_icon(svg):
    """The App Store icon: full bleed and opaque (iOS rejects alpha and draws its own mask)."""
    return placed(svg, 1024, f'<rect width="1" height="1" fill="{BACKGROUND}"/>', inset(IOS_MARGIN)).convert("RGB")


def macos_icon(svg, size):
    """The macOS grid: a rounded body of 824 / 1024, the logo inside it, transparent around it."""
    body = 1.0 - 2.0 * MACOS_MARGIN
    back = (f'<rect x="{MACOS_MARGIN}" y="{MACOS_MARGIN}" width="{body}" height="{body}" rx="{MACOS_RADIUS}" '
            f'fill="{BACKGROUND}"/>')
    return placed(svg, size, back, inset(MACOS_MARGIN + BODY_MARGIN * body))


def logo_radius(svg):
    """The artwork's farthest pixel from its centre, in viewBox units (what must fit a circle)."""
    x, y, w, h = view_box(svg)
    cx, cy, cw, ch = content_box(svg)
    alpha = rasterise(svg, (x, y, w, h), round(w), round(h)).getchannel("A")
    centre = (cx - x + cw / 2, cy - y + ch / 2)
    pixels = alpha.load()
    far = 0.0
    for py in range(alpha.height):
        for px in range(alpha.width):
            if pixels[px, py] > 8:
                far = max(far, (px + 0.5 - centre[0]) ** 2 + (py + 0.5 - centre[1]) ** 2)
    return far ** 0.5


def adaptive_box(svg):
    """The logo's box in a 1 x 1 adaptive layer: its farthest pixel 1 dp inside the 66 dp safe
    circle (its antialiased edge stays inside)."""
    _, _, w, h = content_box(svg)
    scale = ((SAFE_DP / 2.0 - 1.0) / ADAPTIVE_DP) / logo_radius(svg)
    lw, lh = w * scale, h * scale
    return (0.5 - lw / 2, 0.5 - lh / 2, lw, lh)


def monochrome(image):
    """The themed-icon layer: the logo's black ink as alpha (Android tints it; colour is ignored)."""
    r, g, b, a = image.split()
    ink = ImageChops.invert(Image.merge("RGB", (r, g, b)).convert("L"))
    layer = Image.new("RGBA", image.size, (255, 255, 255, 0))
    layer.putalpha(ImageChops.multiply(ink, a))
    return layer


def write_icns(path, pngs):
    """A PNG-in-ICNS file (the format Exporter writes for a prebuilt macOS game): {type: PNG bytes}."""
    body = b"".join(kind.encode() + (len(data) + 8).to_bytes(4, "big") + data for kind, data in pngs.items())
    path.write_bytes(b"icns" + (len(body) + 8).to_bytes(4, "big") + body)


# the AppIcon set's slots, as Exporter::writeAppleProjectSettings writes them: file, idiom, platform,
# size, scale, pixels
APPLE_SLOTS = [("AppIcon-iOS-1024.png", "universal", "ios", "1024x1024", None, 1024)] + [
    (f"AppIcon-mac-{pt}{'' if scale == 1 else '@2x'}.png", "mac", None, f"{pt}x{pt}", f"{scale}x", pt * scale)
    for pt in (16, 32, 128, 256, 512) for scale in (1, 2)
]


def apple_contents():
    entries = []
    for name, idiom, platform, size, scale, _ in APPLE_SLOTS:
        lines = [f'      "filename" : "{name}"', f'      "idiom" : "{idiom}"']
        if platform:
            lines.append(f'      "platform" : "{platform}"')
        if scale:
            lines.append(f'      "scale" : "{scale}"')
        lines.append(f'      "size" : "{size}"')
        entries.append("    {\n" + ",\n".join(lines) + "\n    }")
    return ('{\n  "images" : [\n' + ",\n".join(entries) + '\n  ],\n  "info" : {\n    "author" : "xcode",\n'
            '    "version" : 1\n  }\n}\n')


def write_c_header(png, header_path, symbol):
    data = png
    rows = [", ".join(f"0x{b:02x}" for b in data[i:i + 12]) for i in range(0, len(data), 12)]
    header_path.write_text(
        "// (c) Eduardo Doria and contributors\n"
        "// SPDX-License-Identifier: MIT\n\n"
        "// Generated by tools/make_logo_art.py from jasperengine-logo.svg. Do not edit.\n\n"
        "#pragma once\n\n"
        f"inline unsigned char {symbol}[] = {{\n  " + ",\n  ".join(rows) + "\n};\n"
        f"inline unsigned int {symbol}_len = {len(data)};\n"
    )


def png_bytes(image):
    out = io.BytesIO()
    image.save(out, "PNG", optimize=True)
    return out.getvalue()


def save_png(image, path):
    path.write_bytes(png_bytes(image))


def glyph_contours(font_path, text, tracking):
    """`text` shaped with HarfBuzz (kerning on), as SVG path data in font units with y down: the
    whole outline, and the outer contours alone (the sticker base, counters filled)."""
    import uharfbuzz as hb
    from fontTools.pens.recordingPen import RecordingPen
    from fontTools.pens.svgPathPen import SVGPathPen
    from fontTools.pens.transformPen import TransformPen
    from fontTools.ttLib import TTFont

    font = hb.Font(hb.Face(hb.Blob.from_file_path(str(font_path))))
    buf = hb.Buffer()
    buf.add_str(text)
    buf.guess_segment_properties()
    hb.shape(font, buf, {"kern": True})
    tt = TTFont(str(font_path))
    glyphs = tt.getGlyphSet()
    order = tt.getGlyphOrder()

    contours = []
    x = 0
    for info, pos in zip(buf.glyph_infos, buf.glyph_positions):
        rec = RecordingPen()
        glyphs[order[info.codepoint]].draw(TransformPen(rec, (1, 0, 0, -1, x + pos.x_offset, -pos.y_offset)))
        current = []
        for op, args in rec.value:
            current.append((op, args))
            if op in ("closePath", "endPath"):
                contours.append(current)
                current = []
        x += pos.x_advance + tracking

    def area(contour):
        pts = [p for _, args in contour for p in args if p is not None]
        return sum(a[0] * b[1] - b[0] * a[1] for a, b in zip(pts, pts[1:] + pts[:1])) / 2

    def path(selected):
        pen = SVGPathPen(None, ntos=lambda v: f"{v:.1f}".rstrip("0").rstrip("."))
        for contour in selected:
            for op, args in contour:
                getattr(pen, op)(*args)
        return pen.getCommands()

    # TrueType outer contours run clockwise: with y flipped their signed area is positive
    outer = [c for c in contours if area(c) > 0]
    xs = [p[0] for c in contours for _, args in c for p in args if p is not None]
    ys = [p[1] for c in contours for _, args in c for p in args if p is not None]
    caps = -tt["OS/2"].sCapHeight
    return path(contours), path(outer), (min(xs), min(ys), max(xs), max(ys)), caps


def build_header(font_path):
    """The logo, then the wordmark to its right, as one self-contained SVG (no text, no links)."""
    logo = LOGO_SVG.read_text()
    paths = "\n".join(re.findall(r"<path\b[^>]*/>", logo, re.S))
    lx, ly, lw, lh = content_box(logo)

    full, outer, (x0, y0, x1, y1), caps = glyph_contours(font_path, WORDMARK, tracking=10)
    # cap height 40% of the logo's, the capitals centred on the logo
    scale = 0.40 * lh / -caps
    gap = 0.10 * lh
    tx = lx + lw + gap + STICKER - x0 * scale
    ty = ly + lh / 2 - caps * scale / 2
    right = tx + x1 * scale + STICKER
    top = min(ly, ty + y0 * scale - STICKER)
    bottom = max(ly + lh, ty + y1 * scale + STICKER)
    pad = 4.0
    box = (lx - pad, top - pad, right - lx + 2 * pad, bottom - top + 2 * pad)
    height = 160
    width = round(height * box[2] / box[3])

    def n(v):
        return f"{v:.2f}".rstrip("0").rstrip(".")

    return (
        f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{height}" '
        f'viewBox="{" ".join(n(v) for v in box)}" role="img" aria-label="JasperEngine">\n'
        "<title>JasperEngine</title>\n"
        f"<!-- Generated by tools/make_logo_art.py: editor/resources/icons/jasperengine-logo.svg and the "
        f"wordmark in Titan One (SIL OFL 1.1), outlined. -->\n"
        f"<g>\n{paths}\n</g>\n"
        f'<g transform="translate({n(tx)} {n(ty)}) scale({scale:.6f})">\n'
        f'<path fill="#ffffff" stroke="#ffffff" stroke-width="{n(2 * STICKER / scale)}" stroke-linejoin="round" d="{outer}"/>\n'
        f'<path fill="#000000" d="{full}"/>\n'
        "</g>\n</svg>\n"
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--font", type=Path, help="TitanOne-Regular.ttf: rebuild the README header SVG")
    args = parser.parse_args()

    if args.font:
        HEADER_SVG.write_text(build_header(args.font))

    logo = LOGO_SVG.read_text()

    # macOS: CMakeLists.txt makes jasperengine.icns from this one with sips/iconutil
    save_png(square_icon(logo, 2048, MACOS_MARGIN), ICONS / "jasperengine-editor.png")

    # Linux: the hicolor theme icons and the window's _NET_WM_ICON
    for s in (16, 32, 48, 64, 128, 256, 512):
        save_png(square_icon(logo, s, DESKTOP_MARGIN), ICONS / f"linux/jasperengine-editor-{s}.png")

    # Windows: the editor executables, every size drawn from the SVG rather than downscaled
    ico = [square_icon(logo, s, DESKTOP_MARGIN) for s in (256, 128, 64, 48, 32, 24, 16)]
    for name in ("jasperengine-editor.ico", "jasperengine-editor-cmd.ico"):
        ico[0].save(ICONS / name, sizes=[im.size for im in ico], append_images=ico[1:])

    # The editor's loading overlay and About window, and an exported web game's default favicon
    write_c_header(png_bytes(square_icon(logo, 256, DESKTOP_MARGIN)), ICONS / "jasperengine-logo_png.h",
                   "jasperengine_logo_png")

    # Android: the export template's legacy launcher icons (a game without its own icon)
    for folder, s in (("mdpi", 48), ("hdpi", 72), ("xhdpi", 96), ("xxhdpi", 144), ("xxxhdpi", 192)):
        save_png(square_icon(logo, s, ANDROID_MARGIN), ANDROID_RES / f"mipmap-{folder}/ic_launcher.png")

    # Android 8+: the adaptive icon (and its round twin) over the flat background, the logo inside the
    # safe circle; a monochrome layer for Android 13 themed icons. The round legacy icon is that
    # circle for older launchers. A project's own icons replace them (Exporter, AndroidIcons.cpp).
    box = adaptive_box(logo)
    for folder, s in (("mdpi", 108), ("hdpi", 162), ("xhdpi", 216), ("xxhdpi", 324), ("xxxhdpi", 432)):
        foreground = placed(logo, s, "", box)
        save_png(foreground, ANDROID_RES / f"mipmap-{folder}/ic_launcher_foreground.png")
        save_png(monochrome(foreground), ANDROID_RES / f"mipmap-{folder}/ic_launcher_monochrome.png")
    for folder, s in (("mdpi", 48), ("hdpi", 72), ("xhdpi", 96), ("xxhdpi", 144), ("xxxhdpi", 192)):
        # the 72 dp a launcher shows of the 108 dp layers, cut to a circle
        k = ADAPTIVE_DP / 72.0
        round_box = tuple(v * k for v in box[2:])
        round_box = (0.5 - round_box[0] / 2, 0.5 - round_box[1] / 2) + round_box
        save_png(placed(logo, s, f'<circle cx="0.5" cy="0.5" r="0.5" fill="{BACKGROUND}"/>', round_box),
                 ANDROID_RES / f"mipmap-{folder}/ic_launcher_round.png")
    adaptive = ('<?xml version="1.0" encoding="utf-8"?>\n'
                "<!-- Generated by tools/make_logo_art.py. Do not edit. -->\n"
                '<adaptive-icon xmlns:android="http://schemas.android.com/apk/res/android">\n'
                '    <background android:drawable="@color/ic_launcher_background" />\n'
                '    <foreground android:drawable="@mipmap/ic_launcher_foreground" />\n'
                '    <monochrome android:drawable="@mipmap/ic_launcher_monochrome" />\n'
                "</adaptive-icon>\n")
    (ANDROID_RES / "mipmap-anydpi-v26").mkdir(exist_ok=True)
    for name in ("ic_launcher.xml", "ic_launcher_round.xml"):
        (ANDROID_RES / "mipmap-anydpi-v26" / name).write_text(adaptive)
    (ANDROID_RES / "values/ic_launcher_background.xml").write_text(
        '<?xml version="1.0" encoding="utf-8"?>\n<!-- Generated by tools/make_logo_art.py. Do not edit. -->\n'
        f'<resources>\n    <color name="ic_launcher_background">{BACKGROUND.upper()}</color>\n</resources>\n')

    # iOS and macOS: the Xcode template's AppIcon set, which a source export and the prebuilt iOS
    # player start from; a project's ios.icon / macos.icon replace their own slots
    icon_set = XCODE / "Assets.xcassets/AppIcon.appiconset"
    for name, _, platform, _, _, s in APPLE_SLOTS:
        save_png(ios_icon(logo) if platform == "ios" else macos_icon(logo, s), icon_set / name)
    (icon_set / "Contents.json").write_text(apple_contents())
    # the prebuilt macOS player's bundle icon (engine/CMakeLists.txt): Contents/Resources/AppIcon.icns
    write_icns(XCODE / "macos/AppIcon.icns", {kind: png_bytes(macos_icon(logo, s)) for kind, s in (
        ("icp4", 16), ("icp5", 32), ("ic11", 32), ("ic12", 64), ("ic07", 128), ("ic13", 256), ("ic08", 256),
        ("ic14", 512), ("ic09", 512), ("ic10", 1024))})

    # The image engine/project/main.cpp shows. The web gate (tools/web/gates/sample-project*.json)
    # samples the canvas centre: the image's centre, on the raccoon's white forehead.
    save_png(square_icon(logo, 320, DESKTOP_MARGIN), ROOT / "engine/project/assets/jasperengine.png")


if __name__ == "__main__":
    main()
