#!/usr/bin/env python3
"""Regenerate src/gui/hd/PanelArt.h from the SVGs in src/gui/hd/art.

    python3 tools/embed_panel_art.py

The panel art (signal-lines.svg, logo.svg) is one filled path in form coordinates (626x430).
Its subpaths become polygons, filled together with the non-zero rule, so a subpath drawn the
other way round cuts a hole (the logo's 8).

The segment art (vfd-character.svg, led-digit.svg) is one path per display segment in the
character cell's pixels, picked by its id. A segment's subpaths are joined into one outline,
each closed back to its start, so the joins cancel out under the even-odd rule it is drawn by.

Paths may use M, L, H, V, C and Z, absolute or relative; curves are flattened.
"""
import os
import re
import xml.etree.ElementTree as ET

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ART_DIR = os.path.join(ROOT, "src", "gui", "hd", "art")
ART = [("kSignalLineArt", "signal-lines.svg"), ("kLogoArt", "logo.svg")]
# path ids in the order HdRenderer's segment fonts index them
SEGMENTS = [
    ("kVfdSegmentArt", "vfd-character.svg",  # a b c d e f g1 g2 h i j k l m underline dp
     ["path18", "path16", "path14", "path8", "path10", "path12", "path4", "path6", "path28", "path22", "path24",
      "path26", "path20", "path30", "path32", "path2"]),
    ("kLedSegmentArt", "led-digit.svg",  # a b c d e f g
     ["path56", "path59", "path61", "path60", "path62", "path57", "path58"]),
]
CURVE_STEPS = 24


def polygons(d):
    tokens = re.findall(r"[A-Za-z]|-?\d*\.?\d+(?:[eE][-+]?\d+)?", d)
    polys, current = [], []
    x = y = sx = sy = 0.0
    cmd, i = None, 0

    def close():
        if len(current) > 1 and current[0] == current[-1]:
            current.pop()
        if len(current) >= 3:
            polys.append(list(current))
        current.clear()

    while i < len(tokens):
        if tokens[i].isalpha():
            cmd, i = tokens[i], i + 1
            if cmd in "Zz":
                close()
                x, y = sx, sy
                continue
        if cmd is None or cmd not in "MmLlHhVvCc":
            raise RuntimeError(f"unsupported path command {cmd!r}")
        rel = cmd.islower()
        if cmd in "Cc":
            p = [float(t) for t in tokens[i:i + 6]]
            i += 6
            if rel:
                p = [v + (x if k % 2 == 0 else y) for k, v in enumerate(p)]
            for s in range(1, CURVE_STEPS + 1):
                t = s / CURVE_STEPS
                a, b, c, e = (1 - t) ** 3, 3 * (1 - t) ** 2 * t, 3 * (1 - t) * t * t, t ** 3
                current.append((a * x + b * p[0] + c * p[2] + e * p[4], a * y + b * p[1] + c * p[3] + e * p[5]))
            x, y = p[4], p[5]
            continue
        if cmd in "MmLl":
            nx, ny = float(tokens[i]), float(tokens[i + 1])
            i += 2
            if rel:
                nx, ny = nx + x, ny + y
            if cmd in "Mm":
                close()
                sx, sy = nx, ny
                cmd = "l" if rel else "L"  # further pairs are line-tos
            x, y = nx, ny
        elif cmd in "Hh":
            x = float(tokens[i]) + (x if rel else 0)
            i += 1
        else:
            y = float(tokens[i]) + (y if rel else 0)
            i += 1
        current.append((x, y))
    close()
    return polys


def segment_outlines(file, ids):
    """The outline of each path in `ids`, moved by its groups' translate()s."""
    found = {}

    def walk(node, tx, ty):
        m = re.search(r"translate\(\s*([-\d.eE]+)(?:[\s,]+([-\d.eE]+))?", node.attrib.get("transform", ""))
        if m:
            tx, ty = tx + float(m.group(1)), ty + float(m.group(2) or 0)
        if node.tag.endswith("}path") and node.attrib.get("id") in ids:
            outline = []
            near = lambda a, b: abs(a[0] - b[0]) <= 1e-5 and abs(a[1] - b[1]) <= 1e-5
            for p in polygons(node.attrib["d"]):
                for q in [(px + tx, py + ty) for px, py in p] + [(p[0][0] + tx, p[0][1] + ty)]:
                    if not outline or not near(outline[-1], q):
                        outline.append(q)
            if near(outline[0], outline[-1]):
                outline.pop()
            found[node.attrib["id"]] = outline
        for child in node:
            walk(child, tx, ty)

    walk(ET.parse(os.path.join(ART_DIR, file)).getroot(), 0.0, 0.0)
    missing = [i for i in ids if i not in found]
    if missing:
        raise RuntimeError(f"{file}: no path {', '.join(missing)}")
    return [found[i] for i in ids]


def num(v):
    s = f"{v:g}"
    return s + ("f" if "." in s or "e" in s else ".f")


def emit(out, name, polys):
    for k, p in enumerate(polys):
        out.append(f"inline constexpr std::pair<float, float> {name}{k}[] = {{"
                   + ", ".join(f"{{{num(px)}, {num(py)}}}" for px, py in p) + "};")
    out.append(f"inline constexpr ArtPolygon {name}[] = {{"
               + ", ".join(f"{{{name}{k}, {len(p)}}}" for k, p in enumerate(polys)) + "};")
    out.append("")


out = ["// Generated from src/gui/hd/art by tools/embed_panel_art.py. Do not edit.", "#pragma once", "",
       "#include <utility>", "", "namespace sq8l::gui::hd {", "",
       "struct ArtPolygon {", "    const std::pair<float, float>* pts;", "    int n;", "};", ""]
for name, file in ART:
    with open(os.path.join(ART_DIR, file), encoding="utf-8") as f:
        emit(out, name, polygons(re.search(r'\sd="([^"]+)"', f.read()).group(1)))
for name, file, ids in SEGMENTS:
    emit(out, name, segment_outlines(file, ids))
out += ["}  // namespace sq8l::gui::hd", ""]
with open(os.path.join(ROOT, "src", "gui", "hd", "PanelArt.h"), "w", newline="\n") as f:
    f.write("\n".join(out))
