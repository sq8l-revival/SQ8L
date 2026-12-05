#!/usr/bin/env python3
"""Open the installed VST2 plugin in a real X11 host and screenshot its actual window.

Unlike the headless `sq8l_hd_check` images, these are captures of the running editor window,
so button states, menus, overlays and host-driven scaling are exactly what the plugin draws.
The host runs inside its own Xvfb display, so zoom sizes are not limited by your screen.

    python3 tools/capture_live_ui.py

Requires Xvfb (system-installed, or the locally extracted one used on this machine),
xwininfo, xwd and ffmpeg. Output goes into assets/ui/hd_check/<stamp>-live/.
"""
from __future__ import annotations

import argparse
import datetime
import hashlib
import json
import os
import re
import shutil
import subprocess
import tempfile
import time
from pathlib import Path

from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "assets" / "ui" / "hd_check"

# (filename, client width, client height). Sizes are in form pixels at 100% = 626x430.
SIZES = [
    ("hd_100", 626, 430),
    ("hd_125", 783, 538),
    ("hd_150", 939, 645),
    ("hd_175", 1096, 753),
    ("hd_200", 1252, 860),
    ("hd_300", 1878, 1290),
    ("w100_h200", 626, 860),
    ("w100_h160", 626, 688),
    ("w200_h100", 1252, 430),
    ("w160_h100", 1002, 430),
]

XRESIZE_C = r"""
#include <X11/Xlib.h>
#include <stdio.h>
#include <stdlib.h>
int main(int argc, char** argv) {
    if (argc != 4) { fprintf(stderr, "usage: xresize 0xWIN W H\n"); return 2; }
    Display* d = XOpenDisplay(NULL);
    if (!d) { fprintf(stderr, "no X display\n"); return 1; }
    Window w = strtoul(argv[1], NULL, 0);
    XResizeWindow(d, w, (unsigned int)atoi(argv[2]), (unsigned int)atoi(argv[3]));
    XSync(d, False);
    XCloseDisplay(d);
    return 0;
}
"""


def run(cmd, *, env=None, stdout=None, stderr=None, check=True):
    return subprocess.run(cmd, check=check, env=env, stdout=stdout, stderr=stderr)


def find_free_display() -> str:
    for n in range(99, 89, -1):
        if not Path(f"/tmp/.X{n}-lock").exists():
            return f":{n}"
    raise RuntimeError("no free display in :90..:99")


def wait_for_display(display: str, seconds: float = 15) -> None:
    env = {**os.environ, "DISPLAY": display}
    end = time.time() + seconds
    while time.time() < end:
        if subprocess.run(["xdpyinfo"], env=env, stdout=subprocess.DEVNULL,
                          stderr=subprocess.DEVNULL).returncode == 0:
            return
        time.sleep(0.1)
    raise RuntimeError(f"X display {display} did not start")


def find_window_ids(display: str, seconds: float = 20) -> tuple[str, str]:
    env = {**os.environ, "DISPLAY": display}
    end = time.time() + seconds
    while time.time() < end:
        tree = subprocess.run(["xwininfo", "-root", "-tree"], env=env, text=True,
                              stdout=subprocess.PIPE, stderr=subprocess.DEVNULL).stdout
        parent = re.search(r'^\s*(0x[0-9a-f]+) "SQ8L test host"', tree, re.M)
        child = re.search(r'^\s*(0x[0-9a-f]+) \(has no name\): \("Siegfried Kullmann-SQ8L"',
                          tree, re.M)
        if parent and child:
            return parent.group(1), child.group(1)
        time.sleep(0.2)
    raise RuntimeError("SQ8L editor window did not appear")


def window_size(display: str, win: str) -> tuple[int, int]:
    env = {**os.environ, "DISPLAY": display}
    text = subprocess.check_output(["xwininfo", "-id", win], env=env, text=True)
    w = int(re.search(r"Width:\s+(\d+)", text).group(1))
    h = int(re.search(r"Height:\s+(\d+)", text).group(1))
    return w, h


def sha256(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__)
    default_plugin = Path.home() / ".vst" / "SQ8L.so"
    if not default_plugin.exists():
        default_plugin = ROOT / "build-plugin" / "bin" / "SQ8L.so"
    ap.add_argument("--plugin", type=Path, default=default_plugin)
    ap.add_argument("--home", type=Path, default=Path(os.environ.get("HOME", str(Path.home()))),
                    help="HOME used by the plugin (its config lives here)")
    ap.add_argument("--xvfb", help="path to Xvfb (default: system Xvfb, then local extracted copy)")
    ap.add_argument("--display", help="use an existing X display instead of starting Xvfb")
    ap.add_argument("--label", default="live")
    ap.add_argument("--stamp")
    ap.add_argument("--settle", type=float, default=3.0, help="seconds to wait after each resize")
    args = ap.parse_args()

    if not args.plugin.exists():
        raise RuntimeError(f"plugin not found: {args.plugin}")

    stamp = args.stamp or datetime.datetime.now().strftime("%Y%m%d-%H%M%S")
    dest = OUT / f"{stamp}-live"
    dest.mkdir(parents=True, exist_ok=False)
    print(f"capturing live plugin UI into {dest.relative_to(ROOT)}")

    with tempfile.TemporaryDirectory(prefix="sq8l-live-") as td:
        tmp = Path(td)
        host = tmp / "linux_host"
        xresize = tmp / "xresize"
        run(["g++", "-O1", "-o", str(host), str(ROOT / "tests/uihost/linux_host.cpp"),
             "-lX11", "-ldl"])
        (tmp / "xresize.c").write_text(XRESIZE_C)
        run(["gcc", "-O1", "-o", str(xresize), str(tmp / "xresize.c"), "-lX11"])

        xvfb = Path(args.xvfb) if args.xvfb else None
        if xvfb is None:
            found = shutil.which("Xvfb")
            xvfb = Path(found) if found else Path("/tmp/opencode/xvfb-root/usr/bin/Xvfb")
        if not xvfb.exists():
            raise RuntimeError(f"Xvfb not found at {xvfb}; pass --xvfb")

        display = args.display
        xvfb_proc = None
        if not display:
            display = find_free_display()
            print(f"starting Xvfb {display} at 2600x1600")
            log = (tmp / "xvfb.log").open("wb")
            xvfb_proc = subprocess.Popen(
                [str(xvfb), display, "-screen", "0", "2600x1600x24", "+extension", "GLX",
                 "-nolisten", "tcp", "-ac"], stdout=log, stderr=log)
            wait_for_display(display)

        env = {**os.environ, "DISPLAY": display, "HOME": str(args.home)}
        stopfile = tmp / "stop"
        hostlog = (tmp / "host.log").open("wb")
        host_proc = subprocess.Popen(
            [str(host), str(args.plugin), "600", str(stopfile)], env=env,
            stdout=hostlog, stderr=hostlog)

        try:
            parent, child = find_window_ids(display)
            print(f"host window {parent}, plugin window {child}")
            # DPF applies the zoom saved in HOME after the child is first mapped. Give it a
            # moment, otherwise our resize would be overwritten by that saved window size.
            time.sleep(2.0)
            manifest = {
                "plugin": str(args.plugin),
                "plugin_sha256": sha256(args.plugin),
                "home": str(args.home),
                "display": display,
                "captures": [],
            }
            for name, w, h in SIZES:
                # The plugin lives in a child window; resize both so X does not clip it.
                for attempt in range(3):
                    run([str(xresize), parent, str(w), str(h)], env=env)
                    run([str(xresize), child, str(w), str(h)], env=env)
                    time.sleep(args.settle)
                    if window_size(display, child) == (w, h):
                        break
                else:
                    raise RuntimeError(f"{name}: plugin window did not resize to {w}x{h}")
                xwd = tmp / f"{name}.xwd"
                png = dest / f"{name}.png"
                run(["xwd", "-id", child, "-out", str(xwd)], env=env)
                run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-y",
                     "-i", str(xwd), "-frames:v", "1", str(png)])
                with Image.open(png) as im:
                    if im.size != (w, h):
                        raise RuntimeError(f"{png.name}: expected {w}x{h}, got {im.size}")
                print(f"  {png.name} {w}x{h}")
                manifest["captures"].append({"file": png.name, "width": w, "height": h})
            (dest / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
        finally:
            stopfile.touch()
            try:
                host_proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                host_proc.kill()
                host_proc.wait()
            hostlog.close()
            if xvfb_proc is not None:
                xvfb_proc.terminate()
                try:
                    xvfb_proc.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    xvfb_proc.kill()
                    xvfb_proc.wait()

    print(f"done: {dest}")


if __name__ == "__main__":
    main()
