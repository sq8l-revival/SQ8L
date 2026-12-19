#!/usr/bin/env python3
"""Regenerate src/gui/hd/PanelArt.h from the SVGs in src/gui/hd/art.

    python3 tools/embed_panel_art.py

Each SVG holds one filled path in form coordinates (626x430), drawn with straight segments
only (M, L, H, V, Z, absolute or relative). Its subpaths become polygons, filled together
with the non-zero rule, so a subpath drawn the other way round cuts a hole (the logo's 8).
"""
import os
import re

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ART = [("kSignalLineArt", "signal-lines.svg"), ("kLogoArt", "logo.svg")]


def polygons(svg):
    d = re.search(r'\sd="([^"]+)"', svg).group(1)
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
        if cmd is None or cmd not in "MmLlHhVv":
            raise RuntimeError(f"unsupported path command {cmd!r}: straight segments only")
        rel = cmd.islower()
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


def num(v):
    s = f"{v:g}"
    return s + ("f" if "." in s or "e" in s else ".f")


out = ["// Generated from src/gui/hd/art by tools/embed_panel_art.py. Do not edit.", "#pragma once", "",
       "#include <utility>", "", "namespace sq8l::gui::hd {", "",
       "struct ArtPolygon {", "    const std::pair<float, float>* pts;", "    int n;", "};", ""]
for name, file in ART:
    with open(os.path.join(ROOT, "src", "gui", "hd", "art", file), encoding="utf-8") as f:
        polys = polygons(f.read())
    for k, p in enumerate(polys):
        out.append(f"inline constexpr std::pair<float, float> {name}{k}[] = {{"
                   + ", ".join(f"{{{num(px)}, {num(py)}}}" for px, py in p) + "};")
    out.append(f"inline constexpr ArtPolygon {name}[] = {{"
               + ", ".join(f"{{{name}{k}, {len(p)}}}" for k, p in enumerate(polys)) + "};")
    out.append("")
out += ["}  // namespace sq8l::gui::hd", ""]
with open(os.path.join(ROOT, "src", "gui", "hd", "PanelArt.h"), "w", newline="\n") as f:
    f.write("\n".join(out))
