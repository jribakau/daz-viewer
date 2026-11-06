#!/usr/bin/env python3
"""Noise against a reference: the same honest number for every sampling change.

Each view (headless.py) is drawn once at many samples, the reference, kept for the next run under
output/noise-reference/refs. Then each candidate, a set of renderer settings, is drawn with images
saved at 4, 16, 64 and 256 samples. For each count the script gives:
  - relMSE, Falcor's relative MSE against the reference, (x - ref)^2 / (ref^2 + 1e-3) over every
    pixel and channel, and the same with each term capped at 1 (a firefly counts as one pixel wrong
    by 100%, not as ten thousand), since a few fireflies rule the plain mean;
  - the milliseconds a sample took, from when its images were written;
  - relMSE x samples x ms a sample, the noise of a second's work: what an unbiased change must lower
    at equal time (it is constant over the counts when the error falls as 1/samples).
Two candidates are set side by side, as RMSE ratios. A CSV and a map of each view's error at the last
count go beside the run.

  python scripts/noise-vs-reference.py --a ptSampler=0 --b ptSampler=1
  python scripts/noise-vs-reference.py --a ptLightTree=0 --b ptLightTree=1 --only helmet

A reference at 4096 samples takes seconds a view at this size, more for a large scene: --refs-only makes
them and stops. The accumulation is 32-bit floats, so a reference past about 4096 samples gains little.
Timings need an idle GPU (it says when it isn't); the errors do not. The Python standard library only.
"""

import argparse
import csv
import hashlib
import json
import math
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import headless  # noqa: E402

OUT = headless.ROOT / "output" / "noise-reference"
COUNTS = [4, 16, 64, 256]


def parse_candidate(text):
    """'name=value,name=value' -> ['name=value', ...]"""
    return [s for s in text.split(",") if s] if text else []


def reference(exe, view, size, samples, settings):
    """The view's reference .pfm, made when missing: kept under a key of everything it was drawn with."""
    name, scene, _ = view
    key = hashlib.sha1(json.dumps([scene, list(size), samples, headless.COMMON, settings]).encode()).hexdigest()[:10]
    path = OUT / "refs" / f"{name}-{key}.pfm"
    if not path.exists():
        path.parent.mkdir(parents=True, exist_ok=True)
        staging = path.with_suffix(".staging.pfm")
        seconds = headless.render(exe, scene, staging, size, samples, headless.flags(settings))
        staging.rename(path)
        print(f"{name:8s} reference made at {samples} samples ({seconds:.0f} s): {path.name}")
    return path


def errors(ref, img):
    """(relMSE, capped relMSE, per-pixel error) of img against ref, both float arrays of RGB pixels."""
    total, capped = 0.0, 0.0
    per_pixel = [0.0] * (len(ref) // 3)
    for i in range(len(ref)):
        r = ref[i]
        e = (img[i] - r) ** 2 / (r * r + 1e-3)
        total += e
        capped += min(e, 1.0)
        per_pixel[i // 3] += e / 3
    return total / len(ref), capped / len(ref), per_pixel


def heat_map(path, width, height, ref, per_pixel):
    """The reference dimmed, with each pixel's relative error over it: blue at 1e-4, red at 1e-1 and above."""
    rgb = bytearray(width * height * 3)
    for y in range(height):
        src = height - 1 - y  # the file's rows bottom first
        for x in range(width):
            p = src * width + x
            grey = headless.display(0.2126 * ref[3 * p] + 0.7152 * ref[3 * p + 1] + 0.0722 * ref[3 * p + 2]) * 0.3
            e = per_pixel[p]
            t = 0.0 if e <= 0 else min(1.0, max(0.0, (math.log10(e) + 4) / 3))
            o = 3 * (y * width + x)
            if e <= 0:
                rgb[o:o + 3] = bytes((int(grey),) * 3)
            else:
                rgb[o:o + 3] = bytes((int(grey + (255 - grey) * t), int(grey * (1 - t)), int(grey + (255 - grey) * (1 - t))))
    headless.write_png(path, width, height, bytes(rgb))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--exe", type=Path, default=headless.EXE, help="vk_gltf_renderer executable")
    parser.add_argument("--a", default=None, help="the first candidate's settings, name=value,... (default: the renderer's)")
    parser.add_argument("--b", default=None, help="a second candidate to set beside the first")
    parser.add_argument("--only", help="these views only, comma-separated: " + ", ".join(v[0] for v in headless.VIEWS))
    parser.add_argument("--size", type=int, nargs=2, default=(384, 384), metavar=("W", "H"))
    parser.add_argument("--reference-samples", type=int, default=4096)
    # its own seed: drawn with the candidates' own, a reference shares their first samples, and their error
    # against it comes out too small (by about 6% of the MSE at 256 of 4096 samples)
    parser.add_argument("--reference-set", default="ptSeed=1",
                        help="settings the reference is drawn with, name=value,... (default ptSeed=1: noise of its own)")
    parser.add_argument("--refs-only", action="store_true", help="make the missing references and stop")
    args = parser.parse_args()

    views = headless.views(args.only)
    ref_settings = parse_candidate(args.reference_set)
    candidates = [("a", parse_candidate(args.a))] + ([("b", parse_candidate(args.b))] if args.b is not None else [])
    refs = {v[0]: reference(args.exe, v, args.size, args.reference_samples, ref_settings) for v in views}
    if args.refs_only:
        return 0
    busy = headless.gpu_busy()
    if busy is not None and busy > 10:
        print(f"the GPU is {busy}% busy with something else: the ms a sample are not to be trusted, the errors are")

    run = OUT / "runs" / time.strftime("%Y%m%d-%H%M%S")
    run.mkdir(parents=True, exist_ok=True)
    rows = []
    results = {}  # (view, candidate) -> {count: relMSE}
    for name, scene, what in views:
        width, height, raw = headless.read_pfm(refs[name])
        ref = headless.floats(raw)
        for label, settings in candidates:
            out = run / f"{name}-{label}.pfm"
            headless.render(args.exe, scene, out, args.size, COUNTS[-1], headless.flags(settings), output_samples=COUNTS)
            stamps = {}
            for n in COUNTS:
                img_path = run / f"{name}-{label}_{n}spp.pfm"
                stamps[n] = img_path.stat().st_mtime
                _, _, img_raw = headless.read_pfm(img_path)
                rel, capped, per_pixel = errors(ref, headless.floats(img_raw))
                results.setdefault((name, label), {})[n] = (rel, capped)
                if n == COUNTS[-1]:
                    heat_map(run / f"{name}-{label}.error.png", width, height, ref, per_pixel)
            ms = (stamps[COUNTS[-1]] - stamps[COUNTS[-2]]) * 1000 / (COUNTS[-1] - COUNTS[-2])
            for n in COUNTS:
                rel, capped = results[(name, label)][n]
                rows.append({"view": name, "candidate": label, "settings": " ".join(settings), "samples": n, "relMSE": f"{rel:.6g}",
                             "relMSE_capped": f"{capped:.6g}", "ms_per_sample": f"{ms:.3f}", "relMSE_x_ms": f"{rel * n * ms:.6g}"})
            line = "  ".join(f"{n}: {results[(name, label)][n][0]:.3g} ({results[(name, label)][n][1]:.3g})" for n in COUNTS)
            print(f"{name:8s} {label} [{' '.join(settings) or 'defaults'}] relMSE (capped) {line};  {ms:.2f} ms a sample")
        if len(candidates) == 2:
            a, b = results[(name, "a")], results[(name, "b")]
            ratios = "  ".join(f"{n}: {math.sqrt(a[n][0] / b[n][0]):.2f}x ({math.sqrt(a[n][1] / b[n][1]):.2f}x)" for n in COUNTS)
            print(f"{name:8s} RMSE of a over b (capped) {ratios}")
    with open(run / "noise.csv", "w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=list(rows[0]))
        writer.writeheader()
        writer.writerows(rows)
    print(f"CSV and error maps in {run}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
