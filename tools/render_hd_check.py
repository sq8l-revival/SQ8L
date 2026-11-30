#!/usr/bin/env python3
"""Render sq8l_hd_check snapshots into a timestamped folder under assets/ui/hd_check/.

The folder contains the normal uniform-scale PPM/PNG snapshots plus nearest-neighbour
stretched previews that mimic the plugin's GL_NEAREST drawTexture(W, H) step. This makes
non-uniform window scaling (e.g. 100% wide by 200% tall) easy to compare between builds.

    python3 tools/render_hd_check.py --bin build-plugin/sq8l_hd_check --label current
    python3 tools/render_hd_check.py --bin /path/to/baseline/sq8l_hd_check --label baseline \
        --stamp <same-stamp>
"""
from __future__ import annotations

import argparse
import datetime
import subprocess
from pathlib import Path

from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "assets" / "ui" / "hd_check"

# Width x height in form percentages. The first pair is what the UI normally does; the
# remaining pairs show the staircase that appears when the host stretches the texture.
STRETCHES = [
    (100, 200, "w100_h200"),
    (100, 160, "w100_h160"),
    (200, 100, "w200_h100"),
    (160, 100, "w160_h100"),
]


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--bin", type=Path, required=True, help="sq8l_hd_check executable to run")
    ap.add_argument("--label", default="render", help="suffix for the folder name")
    ap.add_argument("--stamp", help="folder timestamp (reuse it for a matched comparison)")
    args = ap.parse_args()

    stamp = args.stamp or datetime.datetime.now().strftime("%Y%m%d-%H%M%S")
    dest = OUT / f"{stamp}-{args.label}"
    dest.mkdir(parents=True, exist_ok=False)
    print(f"rendering into {dest.relative_to(ROOT)}")

    subprocess.run([str(args.bin), str(dest)], check=True)

    for ppm in sorted(dest.glob("*.ppm")):
        with Image.open(ppm) as im:
            png = ppm.with_suffix(".png")
            im.save(png, optimize=True)
            print(f"  {png.name} {im.size[0]}x{im.size[1]}")
        ppm.unlink()

    source = dest / "hd_100.png"
    if not source.exists():
        raise RuntimeError(f"{source} missing: the check did not render uniform snapshots")
    with Image.open(source) as im:
        base = im.convert("RGB")
    for wp, hp, name in STRETCHES:
        size = (int(round(626 * wp / 100)), int(round(430 * hp / 100)))
        out = dest / f"{name}.png"
        base.resize(size, Image.Resampling.NEAREST).save(out, optimize=True)
        print(f"  {out.name} {size[0]}x{size[1]} (nearest-neighbour stretch)")


if __name__ == "__main__":
    main()
