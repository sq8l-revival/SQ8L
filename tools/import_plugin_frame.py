#!/usr/bin/env python3
"""Import an exact frame dumped by the running plugin into a timestamped hd_check folder.

The headless `sq8l_hd_check` images are diagnostic renders made from a fabricated editor
state. For a pixel-exact view of what your DAW shows, launch it with:

    SQ8L_UI_FRAME=/tmp/sq8l-frame.ppm <your-daw>
    # open the SQ8L editor, then:
    python3 tools/import_plugin_frame.py --ppm /tmp/sq8l-frame.ppm --label live

The plugin writes the framebuffer it actually displayed (including drawn menus/dialogs) to
that PPM on every redraw. This script converts it to PNG and adds the same nearest-neighbour
non-uniform stretch previews as tools/render_hd_check.py.
"""
from __future__ import annotations

import argparse
import datetime
from pathlib import Path

from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "assets" / "ui" / "hd_check"


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--ppm", type=Path, required=True, help="PPM written by SQ8L_UI_FRAME")
    ap.add_argument("--label", default="live", help="suffix for the folder name")
    ap.add_argument("--stamp", help="folder timestamp")
    args = ap.parse_args()

    if not args.ppm.exists():
        raise RuntimeError(f"no frame at {args.ppm}; set SQ8L_UI_FRAME and open the editor in your DAW")

    stamp = args.stamp or datetime.datetime.now().strftime("%Y%m%d-%H%M%S")
    dest = OUT / f"{stamp}-{args.label}"
    dest.mkdir(parents=True, exist_ok=False)
    print(f"importing into {dest.relative_to(ROOT)}")

    with Image.open(args.ppm) as im:
        base = im.convert("RGB")
        png = dest / "plugin_frame.png"
        base.save(png, optimize=True)
        print(f"  {png.name} {base.width}x{base.height}")
        w, h = base.size
        for wp, hp, name in [(100, 200, "w100_h200"), (100, 160, "w100_h160"),
                             (200, 100, "w200_h100"), (160, 100, "w160_h100")]:
            size = (int(round(w * wp / 100)), int(round(h * hp / 100)))
            out = dest / f"{name}.png"
            base.resize(size, Image.Resampling.NEAREST).save(out, optimize=True)
            print(f"  {out.name} {size[0]}x{size[1]}")


if __name__ == "__main__":
    main()
