"""A pass/fail gate over two runs of scripts/pipeline-baseline.py.

    python -I scripts/baseline-gate.py <run> <baseline-run> [--noise 0.10] [--image 0.3] [--all]

Reads `results.json` of both runs (a folder under output/baseline, or its stamp) and fails (exit 1)
when a measure got worse than the baseline by more than the noise (10% by default; the run-to-run
noise measured in phases 5 and 6), or when a saved frame of the run differs from the baseline's by
more than `--image` per channel (0.3/255 by default) pooled over 96x54 cells, the same measure the
roadmap's still comparisons use. `--all` prints every measure, not only the regressions. Nothing is
changed; pipeline-baseline.py keeps measuring. Run it by hand before a commit that touches the
pipeline, against the phase-end run of the same view (`--view`) and settings.
"""
import argparse
import json
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BASELINE = os.path.join(ROOT, "output", "baseline")

# (key path, lower is better, label, the least change in the measure's unit that counts: integer
# percentages and frame rates jump by one between identical runs). A key missing on either side is
# skipped (a --quick run has fewer).
MEASURES = [
    # latency is a median of 12 trials of 27-73 ms each: five runs of one Real-time path gave 39.6-48.6
    ("raster.latency.medianMs", True, "Real-time input to frame, ms", 10),
    ("rtx.latencyMoving.medianMs", True, "RTX moving input to frame, ms", 10),
    ("rtx.latencyFromStill.medianMs", True, "RTX from a still, input to frame, ms", 10),
    ("raster.orbit.timers.GltfRenderer::onRender.median", True, "Real-time frame GPU, ms", 0.3),
    ("rtx.orbitMoving.timers.Frame.median", True, "RTX moving frame GPU, ms", 0.5),
    ("rtx.orbitMoving.timers.Path Trace (RTX).median|rtx.orbitMoving.timers.Path Trace (RQ).median", True, "RTX moving trace, ms", 0.5),
    ("rtx.orbitMoving.timers.DLSS.median", True, "RTX moving DLSS, ms", 0.5),
    ("rtx.still.lastFrameS", True, "RTX still to converged, s", 0.1),
    ("rtx.still.timers.Path Trace (RTX).median|rtx.still.timers.Path Trace (RQ).median", True, "RTX still trace, ms", 0.5),
    ("raster.orbit.stats.fps", False, "Real-time orbit, frames/s", 2),
    ("rtx.orbitMoving.stats.fps", False, "RTX orbit, frames/s", 2),
    ("raster.drags.dial.stats.fps", False, "Real-time dial drag, frames/s", 2),
    ("rtx.drags.dial.stats.fps", False, "RTX dial drag, frames/s", 2),
    ("raster.drags.bone.stats.fps", False, "Real-time bone drag, frames/s", 2),
    ("rtx.drags.bone.stats.fps", False, "RTX bone drag, frames/s", 2),
    ("raster.idle.cpuPercentOfOneCore", True, "Real-time idle CPU, % of a core", 4),
    ("rtx.idleConverged.cpuPercentOfOneCore", True, "RTX idle CPU, % of a core", 4),
    ("scene.loadWithAddOnsS", True, "Figure with add-ons load, s", 0.2),
    ("startToFirstFrameS", True, "Start to first frame, s", 0.3),
    ("gpuEnd.usedMB", True, "GPU memory at the end, MB", 200),
]
# Saved frames, gated when both runs have them (the moving frames are noisy and not saved for this).
# raster.jpg only between runs that recorded `rasterFrameStale` false: before 2026-10-25 15:30 the
# harness could save the RTX picture under that name (improvements.md, *The harness saved an RTX frame
# as raster.jpg*), so an older run's raster.jpg says nothing.
IMAGES = ["rtx-still.jpg", "raster.jpg"]


def run_dir(name: str) -> str:
    return name if os.path.isdir(name) else os.path.join(BASELINE, name)


def get(d, path):
    """A number at a dotted path; `a|b` takes the first alternative present (the trace timer is named
    for its technique, RTX or RQ)."""
    if "|" in path:
        return next((v for v in (get(d, p) for p in path.split("|")) if v is not None), None)
    for k in path.split("."):
        if not isinstance(d, dict) or k not in d:
            return None
        d = d[k]
    return d if isinstance(d, (int, float)) and not isinstance(d, bool) else None


def pooled_difference(a_path: str, b_path: str):
    """Mean absolute difference per channel, pooled over 96x54 cells, and the largest cell."""
    from PIL import Image
    import numpy as np

    a = Image.open(a_path).convert("RGB")
    b = Image.open(b_path).convert("RGB")
    if a.size != b.size:
        return None
    a = np.asarray(a.resize((96, 54), Image.BOX)).astype(float)
    b = np.asarray(b.resize((96, 54), Image.BOX)).astype(float)
    d = np.abs(a - b).mean(axis=2)
    return float(d.mean()), float(d.max())


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("run")
    ap.add_argument("baseline")
    ap.add_argument("--noise", type=float, default=0.10, help="a regression beyond this share of the baseline fails (0.10)")
    ap.add_argument("--image", type=float, default=0.3, help="a still whose pooled difference exceeds this per channel fails (0.3)")
    ap.add_argument("--all", action="store_true", help="print every measure, not only the regressions")
    args = ap.parse_args()

    run, base = run_dir(args.run), run_dir(args.baseline)
    try:
        r = json.load(open(os.path.join(run, "results.json"), encoding="utf-8"))
        b = json.load(open(os.path.join(base, "results.json"), encoding="utf-8"))
    except OSError as e:
        print(f"no results.json: {e}", file=sys.stderr)
        return 2

    failures = []
    rows = []
    notes = []
    # the harness reads the app's saved Render settings: runs made under other settings measure another thing
    rs, bs = r.get("renderSettings") or {}, b.get("renderSettings") or {}
    differ = sorted(k for k in set(rs) | set(bs) if rs.get(k) != bs.get(k))
    if differ:
        notes.append("Render settings differ, so the measures they drive are not comparable: "
                     + ", ".join(f"{k} {bs.get(k)} -> {rs.get(k)}" for k in differ))
    if r.get("size") != b.get("size") or (r.get("cameraTopic") or {}).get("focalLength") != (b.get("cameraTopic") or {}).get("focalLength"):
        notes.append("the frame size or the camera differs (another --view?): compare runs of the same view")
    for key, lower, label, least in MEASURES:
        x, y = get(r, key), get(b, key)
        if x is None or y is None or y == 0:
            continue
        change = (x - y) / abs(y)
        worse = (change > args.noise if lower else change < -args.noise) and abs(x - y) >= least
        rows.append((label, y, x, change, worse))
        if worse:
            failures.append(f"{label}: {y:.3g} -> {x:.3g} ({change:+.0%})")
    for name in IMAGES:
        a_path, b_path = os.path.join(run, name), os.path.join(base, name)
        if not (os.path.isfile(a_path) and os.path.isfile(b_path)):
            continue
        if name == "raster.jpg" and not (r.get("rasterFrameStale") is False and b.get("rasterFrameStale") is False):
            notes.append("raster.jpg not compared: a run from before the harness checked its Real-time frame (2026-10-25), or one that saved a stale frame")
            continue
        try:
            d = pooled_difference(a_path, b_path)
        except ImportError:
            print("Pillow and numpy are needed for the image gate; skipped", file=sys.stderr)
            break
        if d is None:
            rows.append((f"{name} (sizes differ)", 0, 0, 0, False))
            continue
        mean, worst = d
        worse = mean > args.image
        rows.append((f"{name} pooled difference /255 (worst cell {worst:.1f})", 0, mean, 0, worse))
        if worse:
            failures.append(f"{name}: pooled difference {mean:.2f}/255 over {args.image}")

    width = max(len(row[0]) for row in rows) if rows else 10
    print(f"{os.path.basename(run)} against {os.path.basename(base)}; noise {args.noise:.0%}, image {args.image}/255\n")
    for label, y, x, change, worse in rows:
        if worse or args.all:
            mark = "FAIL" if worse else "ok  "
            if y:
                print(f"{mark} {label.ljust(width)}  {y:9.3g} -> {x:9.3g}  {change:+6.1%}")
            else:
                print(f"{mark} {label.ljust(width)}  {x:9.3g}")
    for note in notes:
        print(note)
    if failures:
        print(f"\n{len(failures)} regression(s) beyond the noise")
        return 1
    print(f"\nno regression beyond the noise in {len(rows)} measures")
    return 0


if __name__ == "__main__":
    sys.exit(main())
