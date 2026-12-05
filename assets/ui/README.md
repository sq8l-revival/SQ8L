# Editor layers

Three layers that split the SQ8L editor artwork the way the UI draws it. All are **626 × 430**,
the original form at **100% scale** (the plugin can zoom to 200–300% by scaling the same
coordinates).

| Order | File | Contains |
|---|---|---|
| bottom | `panel-background.svg` | Outer window, panel surfaces, red band, labels and menu text, display bezels, screws, a subtle grain pattern |
| middle | `signal-lines.svg` + `logo.svg` | **The light grey signal-flow lines / SYNC arrow and the hand-drawn SQ8L logo** — these are the layers to edit |
| top | `controls.png` | Transparent pixel artwork: 10 knobs, all buttons (including the page scroll arrows) and the three LEDs |

`signal-lines.svg` is the hand-drawn lines file, recoloured to the existing line grey; it is
the single source the tool reads. `logo.svg` is the hand-drawn logo, likewise recoloured.
Both middle-layer SVGs feed the **same** generated polygon header and are drawn in one
`HdPanel` pass — there is no separate logo render step.

## One-character segment assets

`vfd-character.svg` and `led-digit.svg` are single-glyph segment sources, not panel layers.
They use the renderer's sprite-pixel coordinates: 1 SVG unit = 1 form pixel at 100%. The
shapes are the same **round-capped capsules** as `Hd::capsule` — no bevelled or pointed ends —
with the 1.9x-radius, 28%-opacity glow copy that `drawGlyph` puts under each lit segment. The
viewBox is cropped to that segment artwork (including the glow, but no bezel or background).
Every segment is its own `<g id="seg-…">` with a `data-bit` matching
`HdRenderer::vfdSegments` / `HdRenderer::ledSegments`. Segments start with `class="segment
on"`; add `off` to that group for the dim unlit colour. The VFD file has 18 segments (`a1 a2
b c d1 d2 e f g1 g2 h i j k l m underline dp`); the bank digit has 7 (`a b c d e f g`). They
are meant to be duplicated per display cell, with the segment groups toggled — not scaled as
one flat picture.

`reference-original.png` is a copy of `docs/images/original_editor_start.png` — the original
plugin's editor at 626 × 430, for comparison. `preview.png` and `test-100.png`, `test-150.png`,
`test-200.png` are generated composites of the layers for review; they are not layers.

`hd_check/` holds output from the plugin's headless HD diagnostic (`sq8l_hd_check`). Each run
gets its own timestamped subfolder, e.g. `20261130-112510-current/` and
`20261130-112510-baseline/` (the latter built from unmodified `HEAD` with the same diagnostic
state). Inside each folder, `classic.png` is the old baked-in background and `hd_100.png` …
`hd_300.png` are the renderer at uniform zoom. The `w100_h200.png`, `w100_h160.png`,
`w200_h100.png` and `w160_h100.png` images are nearest-neighbour stretches of `hd_100.png`
that reproduce the plugin's non-uniform window scaling, where diagonal lines show stair-stepping.

**These are diagnostic renders from a fabricated editor state, not screenshots of your DAW.**
For a pixel-exact frame, launch your DAW with the plugin's built-in frame dump enabled:

```sh
SQ8L_UI_FRAME=/tmp/sq8l-frame.ppm <your-daw>
# open the SQ8L editor, then:
python3 tools/import_plugin_frame.py --ppm /tmp/sq8l-frame.ppm --label live
```

The plugin writes the framebuffer it actually displayed (including drawn menus/dialogs), and
the import script converts it to PNG and adds the same stretch previews.

For fully automated real-window screenshots, run `python3 tools/capture_live_ui.py`. It opens
the installed VST2 in a minimal X11 host on its own virtual display, resizes the actual editor
window to each zoom (100/125/150/175/200/300% plus the four non-uniform sizes), and captures
the window pixels into a timestamped `<stamp>-live/` folder. It needs `Xvfb`, `xwininfo`, `xwd`
and `ffmpeg`; the screenshots are the authoritative renders. Use
`python3 tools/render_hd_check.py --bin <sq8l_hd_check> --label <name>` for a new diagnostic
folder; pass the same `--stamp` to two runs to compare a current build against a baseline.
Both diagnostic folders above passed with 0 failures.

## The greys

The lines and arrow use **`#888799`** (`rgb(136, 135, 153)`), which is the `kLine` colour in
`src/gui/hd/HdPanel.cpp`. The logo uses **`#9391A8`** (`rgb(147, 145, 168)`), the `kLogo` colour.
The nearby greys in the same file are:

- `#8D8EA0` — panel labels (`kLabelColour`), the "same as much of the text" grey
- `#777688` — menu labels (`kMenuColour`)
- `#8C8DA0` — the wide panel frame (`kFrame`)

Both new assets were drawn in Inkscape as filled `<path>` elements. They came in black
(`#1a1a1a` for the lines, `#000000` for the logo) and have been recoloured with `stroke:none`.
Edit the path's `style="fill:…;stroke:none"` in `signal-lines.svg` / `logo.svg` to change them.

## Viewing / editing

Open `panel-background.svg` in Inkscape (or any SVG editor), import `signal-lines.svg`,
`logo.svg` and `controls.png` as layers at `(0, 0)` with the document set to 626 × 430 px. SVG
text needs **Liberation Sans** (shipped in `third_party/fonts/`); Arial is the original face.

To regenerate the composite previews:

```sh
python3 tools/ui_layers.py --preview assets/ui/preview.png --test-scales 1 1.5 2
```

Requires `Pillow` and `numpy` (both in `requirements.txt`) plus `cairosvg`
(`pip install cairosvg`) for the previews.

## How the live UI uses the new artwork

`tools/ui_layers.py` converts the filled SVG subpaths of **both** files (`M/m`, `L/l`, `H/h`,
`V/v`, `Z/z`) into polygon tables in `src/gui/hd/SvgLinesData.h`: `kSvgLines` and `kSvgLogo`.
`HdPanel.cpp` draws each whole path with `Hd::polygons()` in the same pass, instead of the old
procedural `kLines`/`kArrow` segments and `kLogoRects`. All subpaths of a path are filled together
with SVG's default non-zero winding rule, so the logo's reversed subpaths punch the holes in the
"8"; the artwork stays vector and sharp at every zoom. After editing either SVG:

```sh
python3 tools/ui_layers.py --force --preview assets/ui/preview.png --test-scales 1 1.5 2
cmake --build build     # rebuild so the generated header is compiled in
```

`--force` is needed to overwrite existing layer files; the script otherwise leaves hand edits
alone. Rebuilding is what picks up the new header — the plugin does not read the SVGs at runtime.

Notes:

- `controls.png` uses the default control states: knobs at value 1 (frame 64), each button at
  its `AniIdx` from `EditorView.cpp`, LEDs unlit. The sprite rectangles are keyed against the
  original background bitmap so their panel-coloured backing is transparent.
- The VFD/program-number displays and status-bar text are state-driven, so they are not in the
  static PNG; they stay in the live renderer.
- Grain in the background is an SVG noise pattern approximating the procedural grain in
  `HdPanel.cpp`; it is not the exact lattice.
- The classic fallback bitmap (`GuiBackground.cpp`) still contains the original baked-in
  lines and logo; the new SVGs are used by the HD renderer, which is the normal path.
