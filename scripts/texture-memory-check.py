"""Textures following GPU memory, on the real GPU: the check unit tests can't make, as they never reach the
renderer's frame loop. With a character open, its budget falls (sceneBudgetMB stands in for another program, on
the same path through the headroom) and comes back. Exits 1 if textures don't come down, if the driver's usage
doesn't fall with them, or if the still isn't the same one afterwards.

    python -I scripts/texture-memory-check.py
    python -I scripts/texture-memory-check.py --rel "People/Genesis 9/Characters/Mia 9.duf"

About a minute. Reads the texture cache through hard links of its own, so a cook or an eviction here doesn't touch
the app's files (fv.py's texture server caps the cache lower than the app does). Needs what fv.py needs, and numpy.
"""

import argparse
import json
import os
import shutil
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import fv  # noqa: E402

MB = 1 << 20
LINKS = fv.REPO / "output" / "fv" / "memory-check-links"


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--rel", default="People/Genesis 9/Characters/RKS Dejla 9.duf", help="a character in the library")
    ap.add_argument("--short", type=int, default=200, help="how far short of memory the budget leaves it, in MB")
    args = ap.parse_args()

    LINKS.mkdir(parents=True, exist_ok=True)
    for f in (fv.ASSETS / ".cache" / "textures").iterdir():
        if f.is_file() and not (LINKS / f.name).exists():
            os.link(f, LINKS / f.name)
    work = fv.REPO / "output" / "fv" / "memory-check"
    failed = []

    def check(name, ok, detail=""):
        print(("PASS " if ok else "FAIL ") + name, detail, flush=True)
        if not ok:
            failed.append(name)

    def wait_for(cond, timeout):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            if cond():
                return True
            time.sleep(0.1)
        return False

    app = json.loads(fv.SETTINGS.read_text(encoding="utf-8"))
    try:
        with fv.Session(logs=work, tex_cache=LINKS, stream=True, copy_name="vk_gltf_renderer_memcheck.exe",
                        settings={"maxTextureSize": app.get("maxTextureSize", 4096), "subdivision": 0}) as r:
            r.load(args.rel)
            r.cmd("render.mode", {"mode": "rtx", "skin": app.get("rtxSkinMode", "measured")})
            r.params({"dlssEnable": False, "ptMaxSamples": 64})
            lowered = lambda: (r.topic("memory") or {}).get("lowered", 0)  # noqa: E731

            def still(name):
                # the view away and back starts it again: a still taken as RTX comes on may be of another
                # shader variant than the ones after it
                view = r.cmd("camera.get")
                r.cmd("camera.goto", {"position": [view["position"][0] + 0.01, *view["position"][1:]], "target": view["target"], "up": view["up"]})
                time.sleep(0.3)
                r.cmd("camera.goto", {"position": view["position"], "target": view["target"], "up": view["up"]})
                time.sleep(0.3)
                return fv.read_hdr(_capture(r, work / f"{name}.hdr"))

            def differ(a, b):
                return float(((a - b) ** 2).mean() ** 0.5 / max(abs(a).mean(), 1e-6))

            still("settling")
            before = still("before")
            control = differ(before, still("control"))
            start = r.cmd("render.budget")

            # the headroom moves by nine tenths of the budget: a tenth of it is kept back
            limit = (start["budgetBytes"] - (start["headroomBytes"] + args.short * MB) / 0.9) / MB
            r.params({"sceneBudgetMB": int(limit)})
            check("textures come down when the budget falls", wait_for(lambda: lowered() > 0, 15), str(r.topic("memory")))
            time.sleep(3)
            down = r.cmd("render.budget")
            given = (start["usageBytes"] - down["usageBytes"]) / MB
            check("the driver's usage falls with them", given > args.short / 2, f"{given:.0f} MB")

            r.params({"sceneBudgetMB": 0})
            check("they come back when it returns", wait_for(lambda: lowered() == 0, 90), str(r.topic("memory")))
            difference = differ(before, still("after"))
            check("the still is the same one", difference <= max(control * 3, 1e-4), f"relative difference {difference:.5f}, between two stills before {control:.5f}")
    finally:
        shutil.rmtree(LINKS, ignore_errors=True)  # the links only
    print("failed: " + "; ".join(failed) if failed else "all passed")
    return 1 if failed else 0


def _capture(r, path):
    path.parent.mkdir(parents=True, exist_ok=True)
    r.capture(path, timeout=240)
    return path


if __name__ == "__main__":
    sys.exit(main())
