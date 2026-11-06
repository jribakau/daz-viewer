#!/usr/bin/env python3
"""Golden gate: did a change leave the path tracer's image bit-identical?

For a change that must not move a pixel (a refactor, payload packing, a hoisted computation), the
renderer draws a few fixed views headless (headless.py: DLSS and the denoisers off, every pixel taking
every sample, a photographed dome), to .pfm, every bit of the accumulation's 32-bit floats, and the
gate compares them with references made the same way before the change: identical, or where and by
how much they differ, with a map of it beside the run. A one-ulp change in the dome's intensity moves
nearly every pixel of the helmet, and is caught.

  python scripts/golden-gate.py --update    # make the references, from the build before the change
  python scripts/golden-gate.py             # after it: identical, or not (four views, about 20 s)
  python scripts/golden-gate.py --twice     # each view twice: is this build deterministic?

References are kept in output/golden-gate/refs (not in git), each run in output/golden-gate/runs/<when>.
A driver update can change bits too: make the references again after one. Needs a GPU; the Python
standard library only.
"""

import argparse
import json
import math
import shutil
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import headless  # noqa: E402

OUT = headless.ROOT / "output" / "golden-gate"


def compare(ref_path, new_path, map_path):
    """None when the two are the same bits; else a dict of how they differ, and a map written to map_path:
    the reference's brightness, dimmed, with each pixel that differs in red, brighter the more it does."""
    w0, h0, a = headless.read_pfm(ref_path)
    w1, h1, b = headless.read_pfm(new_path)
    if (w0, h0) != (w1, h1):
        return {"size": f"{w0}x{h0} against {w1}x{h1}"}
    if a == b:
        return None
    fa, fb = headless.floats(a), headless.floats(b)
    pixels = w0 * h0
    differing, largest, rel = 0, 0.0, 0.0
    worst = [0.0] * pixels
    for p in range(pixels):
        d = 0.0
        for c in range(3):
            x, y = fa[3 * p + c], fb[3 * p + c]
            if x != y:
                e = abs(x - y)
                d = max(d, e / (abs(x) + 1e-3))
                largest = max(largest, e)
                rel += (x - y) ** 2 / (x * x + 1e-3)  # Falcor's relative MSE (ImageCompare's RMSE)
        if d > 0:
            differing += 1
        worst[p] = d
    rgb = bytearray(pixels * 3)
    for y in range(h0):
        src = h0 - 1 - y  # the file's rows bottom first
        for x in range(w0):
            p = src * w0 + x
            grey = int(headless.display(0.2126 * fa[3 * p] + 0.7152 * fa[3 * p + 1] + 0.0722 * fa[3 * p + 2]) * 0.35)
            o = 3 * (y * w0 + x)
            if worst[p] > 0:
                # a relative change of 1e-7 (an ulp) shows faintly, 1e-2 and more in full red
                level = min(1.0, max(0.25, (7 + math.log10(worst[p])) / 5))
                rgb[o:o + 3] = bytes((int(255 * level), grey // 2, grey // 2))
            else:
                rgb[o:o + 3] = bytes((grey, grey, grey))
    headless.write_png(map_path, w0, h0, bytes(rgb))
    return {"pixels": differing, "of": pixels, "largest": largest, "relMSE": rel / (3 * pixels), "map": str(map_path)}


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--exe", type=Path, default=headless.EXE, help="vk_gltf_renderer executable")
    parser.add_argument("--update", action="store_true", help="make the references from this build (staged, then swapped in)")
    parser.add_argument("--twice", action="store_true", help="render each view twice and compare the two: is the build deterministic?")
    parser.add_argument("--only", help="these views only, comma-separated: " + ", ".join(v[0] for v in headless.VIEWS))
    parser.add_argument("--samples", type=int, default=32, help="samples per pixel (default 32)")
    parser.add_argument("--size", type=int, nargs=2, default=(384, 384), metavar=("W", "H"))
    parser.add_argument("--set", action="append", default=[], metavar="NAME=VALUE",
                        help="another renderer parameter for every view, e.g. --set ptSampler=0 (repeatable)")
    args = parser.parse_args()

    views = headless.views(args.only)
    extra = headless.flags(args.set)
    settings = {"samples": args.samples, "size": list(args.size), "common": headless.COMMON, "set": args.set}
    refs = OUT / "refs"
    run = OUT / "runs" / time.strftime("%Y%m%d-%H%M%S")
    run.mkdir(parents=True, exist_ok=True)

    if args.update:
        staging = OUT / "refs.staging"
        shutil.rmtree(staging, ignore_errors=True)
        staging.mkdir(parents=True)
        for name, scene, _ in views:
            seconds = headless.render(args.exe, scene, staging / f"{name}.pfm", args.size, args.samples, extra)
            print(f"{name:8s} reference made ({seconds:.0f} s)")
        if (refs / "settings.json").exists() and args.only:
            # a partial update keeps the other views' references
            for f in refs.glob("*.pfm"):
                if not (staging / f.name).exists():
                    shutil.copy2(f, staging / f.name)
        (staging / "settings.json").write_text(json.dumps({**settings, "exe": str(args.exe), "made": time.strftime("%Y-%m-%d %H:%M")}, indent=1))
        shutil.rmtree(refs, ignore_errors=True)
        staging.rename(refs)
        print(f"references in {refs}")
        return 0

    if not args.twice:
        if not (refs / "settings.json").exists():
            print(f"no references in {refs}: make them first with --update, from the build before the change")
            return 2
        made = json.loads((refs / "settings.json").read_text())
        for key in ("samples", "size", "common", "set"):
            if made.get(key) != settings[key]:
                print(f"the references were made with {key} {made.get(key)}, this run uses {settings[key]}: make them again")
                return 2

    failures = 0
    for name, scene, what in views:
        new = run / f"{name}.pfm"
        seconds = headless.render(args.exe, scene, new, args.size, args.samples, extra)
        if args.twice:
            ref = run / f"{name}.first.pfm"
            new.rename(ref)
            headless.render(args.exe, scene, new, args.size, args.samples, extra)
        else:
            ref = refs / f"{name}.pfm"
            if not ref.exists():
                print(f"{name:8s} no reference: make it with --update --only {name}")
                failures += 1
                continue
        diff = compare(ref, new, run / f"{name}.diff.png")
        if diff is None:
            print(f"{name:8s} identical ({what}; {seconds:.0f} s)")
        else:
            failures += 1
            if "size" in diff:
                print(f"{name:8s} DIFFERS: size {diff['size']}")
            else:
                print(f"{name:8s} DIFFERS: {diff['pixels']} of {diff['of']} pixels, largest {diff['largest']:.3g}, "
                      f"relMSE {diff['relMSE']:.3g}; map {diff['map']}")
    print("IDENTICAL" if failures == 0 else f"{failures} view(s) differ")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
