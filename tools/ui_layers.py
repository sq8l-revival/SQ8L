#!/usr/bin/env python3
"""Generate the three editor layers from the SQ8L GUI sources.

    assets/ui/panel-background.svg   background colour, panel, text, logo, bezels, screws
    assets/ui/signal-lines.svg       the grey lines and SYNC arrow (the layer to edit)
    assets/ui/controls.png           transparent pixel artwork: knobs, buttons, LEDs

Geometry and colours are read from src/gui/hd/HdPanel.cpp; the control artwork is read
from the generated sprite tables in src/gui/data/.  The SVG files are 626x430, i.e. the
original form at 100% scale.  signal-lines.svg and logo.svg are the source artwork and are
never overwritten; the generated layers and header are only replaced with --force.

Usage:  python3 tools/ui_layers.py [--force] [--preview path/to/preview.png]
"""

from __future__ import annotations

import argparse
import base64
import html
import io
import re
from pathlib import Path

import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
DATA = ROOT / "src" / "gui" / "data"
PANEL = ROOT / "src" / "gui" / "hd" / "HdPanel.cpp"
OUT = ROOT / "assets" / "ui"
LINE_SOURCE = OUT / "signal-lines.svg"
LOGO_SOURCE = OUT / "logo.svg"

W, H = 626, 430


# ---------------------------------------------------------------- source parsing
def ci(pattern: str, text: str) -> str:
    m = re.search(pattern, text, re.S)
    if not m:
        raise RuntimeError(f"no match for {pattern!r}")
    return m.group(1)


def c_array(text: str, name: str, count: int | None = None) -> list[int]:
    body = ci(r"(?:alignas\(\d+\)\s+)?(?:extern\s+)?const\s+\w+\s+" + re.escape(name)
              + r"(?:\[\d+\])?\s*=\s*\{(.*?)\};", text)
    values = [int(v, 0) for v in re.findall(r"0[xX][0-9a-fA-F]+|\b\d+\b", body)]
    if count is not None and len(values) != count:
        raise RuntimeError(f"{name}: expected {count} values, got {len(values)}")
    return values


def nums(body: str, n: int) -> list[float]:
    found = re.findall(r"-?[\d.]+f?", body)
    if len(found) < n:
        raise RuntimeError(f"expected {n} numbers in {body[:80]!r}")
    return [float(v.rstrip("f")) for v in found[:n]]


panel_src = PANEL.read_text()
label_block = ci(r"kLabels\[\]\s*=\s*\{(.*?)\n\};", panel_src)
LABELS = [(m.group(1), float(m.group(2)), float(m.group(3)), m.group(4))
          for m in re.finditer(r'\{"([^"]*)",\s*(-?[\d.]+)f,\s*(-?[\d.]+)f,\s*k(\w+)\}', label_block)]

# Colours from HdPanel.cpp:93-96.  The line grey is the one the layer to edit uses.
C = {
    "outer": "#1b1b25", "outline": "#171720", "redShadow": "#15040c",
    "frame": "#8c8da0", "red": "#790124", "panel": "#363545",
    "line": "#888799", "label": "#8d8ea0", "menu": "#777688",
    "logo": "#9391a8", "bezelRing": "#2c2b39",
}
BEZELS = [(23.2, 41.2, 271.4, 69.4), (25.2, 242.2, 596.4, 297.4)]
SCREWS = [(12.86, 11.88), (612.88, 11.88), (30.40, 206.04),
          (595.40, 206.07), (12.80, 418.96), (612.80, 418.97)]


def f(v: float) -> str:
    return f"{v:g}"


def grain_reference() -> str:
    """A tiny deterministic noise tile: the +/-1.65 levels of grain on the panel."""
    rng = np.random.default_rng(0x2545F491)
    size = 64
    level = rng.normal(0, 1.65, (size, size))
    colour = np.where(level[..., None] >= 0, 255, 0).astype(np.uint8)
    alpha = np.clip(np.abs(level) * 4.5, 0, 16).astype(np.uint8)
    rgba = np.dstack((colour, colour, colour, alpha))
    buf = io.BytesIO()
    Image.fromarray(rgba, "RGBA").save(buf, format="PNG", optimize=True)
    return base64.b64encode(buf.getvalue()).decode("ascii")


# ---------------------------------------------------------------- background SVG
def background_svg() -> str:
    def surface(x0, y0, x1, y1, colour, grain=True):
        rect = (f'<rect x="{f(x0)}" y="{f(y0)}" width="{f(x1-x0)}" height="{f(y1-y0)}" '
                f'fill="{colour}"/>')
        if grain:
            rect += (f'\n  <rect x="{f(x0)}" y="{f(y0)}" width="{f(x1-x0)}" height="{f(y1-y0)}" '
                     f'fill="url(#grain)"/>')
        return rect

    def bezel(x0, y0, x1, y1):
        hx0, hy0, hx1, hy1 = x0 - 1.2, y0 - 1.2, x1 + 2.6, y1 + 1.6
        return "\n".join([
            f'<g class="bezel" data-opening="{f(x0)},{f(y0)} {f(x1)},{f(y1)}">',
            f'  <rect x="{f(hx0)}" y="{f(hy0)}" width="{f(hx1-hx0)}" height="{f(hy1-hy0)}" '
            f'rx="6.5" fill="url(#bezel-light)"/>',
            f'  <rect x="{f(hx0)}" y="{f(hy0)}" width="{f(x1+1.6-hx0)}" height="{f(y1+0.6-hy0)}" '
            f'rx="6" fill="{C["bezelRing"]}"/>',
            f'  <rect x="{f(x0)}" y="{f(y0)}" width="{f(x1-x0)}" height="{f(y1-y0)}" rx="5" fill="#000000"/>',
            '</g>',
        ])

    def screw(cx, cy):
        return "\n".join([
            f'<g class="screw" transform="translate({f(cx)} {f(cy)})">',
            '  <circle r="8.6" fill="url(#screw-shadow)"/>',
            '  <circle r="6" fill="#0d0d0f"/>',
            '  <circle r="3.25" fill="none" stroke="url(#screw-ring)" stroke-width="1.5"/>',
            '  <circle r="2.4" fill="#101012"/>',
            '</g>',
        ])

    parts = [
        '<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink"',
        f'     width="{W}" height="{H}" viewBox="0 0 {W} {H}">',
        '  <title>SQ8L editor - background layer</title>',
        '  <desc>Panel, red band, text, logo, display bezels and screws. '
        'Overlay signal-lines.svg, then controls.png. Form coordinates, 100% = 626x430.</desc>',
        '  <defs>',
        '    <linearGradient id="bezel-light" x1="0" y1="0" x2="1" y2="1">',
        '      <stop offset="0" stop-color="#35363e"/>',
        '      <stop offset="0.45" stop-color="#5e5f6a"/>',
        '      <stop offset="1" stop-color="#808192"/>',
        '    </linearGradient>',
        '    <linearGradient id="screw-ring" x1="0" y1="0" x2="1" y2="1">',
        '      <stop offset="0" stop-color="#4a4a4f"/>',
        '      <stop offset="0.5" stop-color="#26262a"/>',
        '      <stop offset="1" stop-color="#3e3e42"/>',
        '    </linearGradient>',
        '    <radialGradient id="screw-shadow">',
        '      <stop offset="0.7" stop-color="#000000" stop-opacity="0"/>',
        '      <stop offset="1" stop-color="#000000" stop-opacity="0.58"/>',
        '    </radialGradient>',
        f'    <pattern id="grain" width="64" height="64" patternUnits="userSpaceOnUse">',
        f'      <image width="64" height="64" xlink:href="data:image/png;base64,{grain_reference()}"/>',
        '    </pattern>',
        '  </defs>',
        '  <g id="panel">',
        '  ' + surface(0, 0, 300, 22, C["outer"], False),
        '  ' + surface(7, 22, 618, 409, C["outline"], False),
        '  ' + surface(9, 23, 616, 24, C["redShadow"], False),
        '  ' + surface(9, 24, 616, 407, C["frame"]),
        '  ' + surface(9, 24, 616, 33, C["red"]),
        '  ' + surface(16, 33, 609, 81, C["panel"]),
        '  ' + surface(16, 88, 609, 398, C["panel"]),
        '  </g>',
        '  <g id="displays">',
    ]
    parts += ['  ' + bezel(*b) for b in BEZELS]
    # The logo is no longer baked into the background: it is hand-drawn artwork,
    # converted into the same generated polygon header as the signal lines.
    parts += [
        '  </g>',
        '  <g id="labels" font-family="Liberation Sans, Arial, sans-serif" font-style="italic">',
    ]
    for text, x, y, style in LABELS:
        size = 14 if style == "Menu" else 11 if style == "Label" else 10
        colour = C["menu"] if style == "Menu" else C["label"]
        weight = "normal" if style == "Small" else "bold"
        parts.append(f'    <text x="{f(x)}" y="{f(y)}" font-size="{size}" font-weight="{weight}" '
                     f'fill="{colour}" stroke="{colour}" stroke-width="0.35" '
                     f'xml:space="preserve">{html.escape(text)}</text>')
    parts += ['  </g>', '  <g id="screws">']
    parts += ['  ' + screw(*s) for s in SCREWS]
    parts += ['  </g>', '</svg>']
    return "\n".join(parts) + "\n"


# ---------------------------------------------------------------- the editable layer
def lines_svg() -> str:
    """The signal-flow layer is the hand-drawn Inkscape SVG, kept verbatim (already grey)."""
    if not LINE_SOURCE.exists():
        raise RuntimeError(f"missing {LINE_SOURCE}")
    return LINE_SOURCE.read_text()


def logo_svg() -> str:
    """The hand-drawn SQ8L logo, recoloured to the UI logo grey."""
    if not LOGO_SOURCE.exists():
        raise RuntimeError(f"missing {LOGO_SOURCE}")
    return LOGO_SOURCE.read_text()


def svg_polygons(svg: str) -> list[list[tuple[float, float]]]:
    """Read the filled subpaths of an SVG into polygons (M/m, L/l, H/h, V/v, Z/z)."""
    d = ci(r'\bd="([^"]+)"', svg)
    tokens = re.findall(r"[MmLlHhVvZz]|-?\d*\.?\d+(?:[eE][-+]?\d+)?", d)
    polys: list[list[tuple[float, float]]] = []
    current: list[tuple[float, float]] = []
    cmd = None
    i = 0
    x = y = sx = sy = 0.0

    def close() -> None:
        nonlocal current
        if len(current) >= 3:
            if len(current) > 1 and current[0] == current[-1]:
                current = current[:-1]
            if len(current) >= 3:
                polys.append(current)
        current = []

    while i < len(tokens):
        t = tokens[i]
        if t.isalpha():
            cmd, i = t, i + 1
            if cmd in "Zz":
                close()
                x, y = sx, sy  # a closed subpath leaves the current point at its start
                continue
        if cmd is None:
            raise RuntimeError(f"bad SVG path near {t!r}")
        if cmd in "Mm":
            nx, ny = float(tokens[i]), float(tokens[i + 1])
            i += 2
            if cmd == "m":
                nx += x
                ny += y
            close()
            x, y = sx, sy = nx, ny
            current = [(x, y)]
            cmd = "l" if cmd == "m" else "L"  # extra pairs are implicit lineto
        elif cmd in "Ll":
            nx, ny = float(tokens[i]), float(tokens[i + 1])
            i += 2
            if cmd == "l":
                nx += x
                ny += y
            x, y = nx, ny
            current.append((x, y))
        elif cmd in "Hh":
            nx = float(tokens[i])
            i += 1
            if cmd == "h":
                nx += x
            x = nx
            current.append((x, y))
        elif cmd in "Vv":
            ny = float(tokens[i])
            i += 1
            if cmd == "v":
                ny += y
            y = ny
            current.append((x, y))
        else:
            raise RuntimeError(f"unsupported SVG path command {cmd!r}")
    close()
    return polys


def cpp_float(v: float) -> str:
    s = f(v)
    return s + ("f" if "." in s or "e" in s.lower() else ".f")


def svg_art_header() -> str:
    """Both SVGs become one C++ header the HD panel draws at any scale."""
    groups = [
        ("kSvgLine", "kSvgLines", svg_polygons(lines_svg())),
        ("kSvgLogo", "kSvgLogo", svg_polygons(logo_svg())),
    ]
    out = [
        "// Generated from assets/ui/signal-lines.svg and assets/ui/logo.svg by",
        "// tools/ui_layers.py. Do not edit. Both are drawn in the same HdPanel pass.",
        "#pragma once",
        "#include <array>",
        "#include <utility>",
        "namespace sq8l::gui::hd {",
        "struct SvgPoly { const std::pair<float, float>* pts; int n; };",
    ]
    for prefix, table, polys in groups:
        names: list[str] = []
        for i, poly in enumerate(polys):
            array = f"{prefix}{i}"
            names.append(array)
            points = ", ".join("{" + cpp_float(x) + ", " + cpp_float(y) + "}" for x, y in poly)
            out.append("inline constexpr std::array<std::pair<float, float>, " + str(len(poly))
                       + "> " + array + " = {{ " + points + " }};")
        entries = ", ".join("{ " + n + ".data(), int(" + n + ".size()) }" for n in names)
        out.append("inline constexpr std::array<SvgPoly, " + str(len(polys)) + "> " + table
                   + " = {{ " + entries + " }};")
    out.append("}  // namespace sq8l::gui::hd")
    return "\n".join(out) + "\n"


# ---------------------------------------------------------------- control artwork
def load_sprites() -> dict[str, np.ndarray]:
    src = (DATA / "GuiSprites.cpp").read_text()
    table = ci(r"const SpriteData kSprites\[kSpriteCount\]\s*=\s*\{(.*?)\};", src)
    out: dict[str, np.ndarray] = {}
    for name, w, h, count, pal, pal_n, idx in re.findall(
            r'\{"([^"]+)",\s*(\d+),\s*(\d+),\s*(\d+),\s*(\w+),\s*(\d+),\s*(\w+)\}', table):
        w, h, count = int(w), int(h), int(count)
        colours = np.array(c_array(src, pal, int(pal_n)), dtype=np.uint32)
        indices = np.array(c_array(src, idx, w * h * count), dtype=np.int64)
        rgb = np.stack(((colours >> 16) & 255, (colours >> 8) & 255, colours & 255), axis=-1)
        out[name] = rgb[indices].reshape(count, h, w, 3).astype(np.uint8)
    return out


# Positions/frames from src/gui/EditorView.cpp:30-65,107-125,198-210.  Z-order: knobs,
# LEDs, then buttons (the toggles are hidden until a two-value parameter is displayed).
BUTTONS = [
    ("upButton", 281, 39, "upDownGif", 0), ("downButton", 281, 58, "upDownGif", 2),
    ("writeButton", 384, 52, "ButtGIF", 2), ("initButton", 432, 52, "ButtGIF", 2),
    ("sysExSendButton", 497, 52, "ButtGIF", 0), ("sysExReqButton", 546, 52, "ButtGIF", 0),
    ("buttOsc1", 158, 110, "ButtGIF", 2), ("buttOsc2", 158, 138, "ButtGIF", 2),
    ("buttOsc3", 158, 166, "ButtGIF", 2), ("buttDca1", 277, 110, "ButtGIF", 0),
    ("buttDca2", 277, 138, "ButtGIF", 0), ("buttDca3", 277, 166, "ButtGIF", 0),
    ("buttFilt", 376, 138, "ButtGIF", 0), ("buttDca4", 445, 138, "ButtGIF", 0),
    ("buttModes", 552, 160, "ButtGIF", 4), ("buttSync", 110, 126, "smallButtGIF", 0),
    ("buttAm", 223, 126, "smallButtGIF", 0),
    ("buttLfo1", 49, 370, "ButtGIF", 0), ("buttLfo2", 95, 370, "ButtGIF", 0),
    ("buttLfo3", 141, 370, "ButtGIF", 0), ("buttLfo4", 187, 370, "ButtGIF", 0),
    ("buttEnv1", 243, 370, "ButtGIF", 0), ("buttEnv2", 289, 370, "ButtGIF", 0),
    ("buttEnv3", 335, 370, "ButtGIF", 0), ("buttEnv4", 381, 370, "ButtGIF", 0),
    ("buttMat1", 440, 370, "ButtGIF", 0), ("buttMat2", 486, 370, "ButtGIF", 0),
    ("buttMat3", 532, 370, "ButtGIF", 0), ("buttWav", 28, 138, "ButtGIF", 4),
    ("buttMono", 561, 110, "smallButtGIF", 0), ("BankButton", 318, 52, "ButtGIF", 4),
    ("pscrUpButton", 570, 252, "scrButtGif", 0), ("pscrDownButton", 570, 270, "scrButtGif", 3),
]


def background_bitmap() -> np.ndarray:
    src = (DATA / "GuiBackground.cpp").read_text()
    colours = np.array(c_array(src, "kBackgroundPalette"), dtype=np.uint32)
    indices = np.array(c_array(src, "kBackgroundIndex"), dtype=np.int64)
    rgb = np.stack(((colours >> 16) & 255, (colours >> 8) & 255, colours & 255), axis=-1)
    return rgb[indices].reshape(H, W, 3).astype(np.uint8)


def controls_png() -> Image.Image:
    sprites = load_sprites()
    bg = background_bitmap()
    canvas = Image.new("RGBA", (W, H), (0, 0, 0, 0))

    def place(name: str, frame: int, x: int, y: int) -> None:
        sprite = sprites[name][frame]
        h, w = sprite.shape[:2]
        # The sprite rectangles carry a copy of the panel behind the control.  Key it out
        # against the original background bitmap so only the control itself stays opaque.
        diff = np.max(np.abs(sprite.astype(np.int16) - bg[y:y+h, x:x+w].astype(np.int16)), axis=2)
        alpha = np.clip((diff - 2) * 51, 0, 255).astype(np.uint8)
        rgba = np.dstack((sprite, alpha))
        canvas.alpha_composite(Image.fromarray(rgba, "RGBA"), (x, y))

    # Knobs: value 1 of [-127,127] -> frame round((1+127)/254*128) = 64.
    for i in range(10):
        place("KnobGif", 64, 118 + 96 * (i % 5), 194 if i < 5 else 304)
    for x, y in [(94, 127), (207, 127), (545, 111)]:
        place("LedGIF", 0, x, y)  # unlit
    for _name, x, y, sprite, frame in BUTTONS:
        place(sprite, frame, x, y)
    return canvas


# ---------------------------------------------------------------- output / preview
def write(path: Path, data: str | Image.Image, force: bool) -> None:
    if path.exists() and not force:
        print(f"kept    {path.relative_to(ROOT)} (use --force to regenerate)")
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    if isinstance(data, Image.Image):
        data.save(path)
    else:
        path.write_text(data)
    print(f"wrote   {path.relative_to(ROOT)}")


def render_preview(scale: float, out: Path) -> None:
    """Composite the three layers at `scale` times the 626x430 form size."""
    import cairosvg
    w, h = int(round(W * scale)), int(round(H * scale))

    def svg_layer(name: str) -> Image.Image:
        png = cairosvg.svg2png(url=str(OUT / name), output_width=w, output_height=h)
        return Image.open(io.BytesIO(png)).convert("RGBA")

    canvas = svg_layer("panel-background.svg")
    canvas.alpha_composite(svg_layer("signal-lines.svg"))
    canvas.alpha_composite(svg_layer("logo.svg"))
    # The top layer is 1x pixel artwork; scale it for the preview (the live UI redraws
    # knobs and buttons as vectors, so it stays sharp at higher zoom).
    canvas.alpha_composite(Image.open(OUT / "controls.png").convert("RGBA")
                           .resize((w, h), Image.Resampling.LANCZOS))
    out.parent.mkdir(parents=True, exist_ok=True)
    canvas.convert("RGB").save(out)
    try:
        label = out.relative_to(ROOT)
    except ValueError:
        label = out
    print(f"wrote   {label} ({w}x{h})")


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--force", action="store_true", help="overwrite layers that already exist")
    ap.add_argument("--preview", type=Path, help="also render a composited preview PNG here (100%)")
    ap.add_argument("--test-scales", type=float, nargs="*", default=[], metavar="S",
                    help="render composites at these scales, e.g. 1 1.5 2")
    args = ap.parse_args()

    write(OUT / "panel-background.svg", background_svg(), args.force)
    write(OUT / "controls.png", controls_png(), args.force)
    write(ROOT / "src" / "gui" / "hd" / "SvgLinesData.h", svg_art_header(), args.force)

    if args.preview:
        render_preview(1.0, args.preview)
    for scale in args.test_scales:
        render_preview(scale, OUT / f"test-{int(round(scale * 100))}.png")


if __name__ == "__main__":
    main()
