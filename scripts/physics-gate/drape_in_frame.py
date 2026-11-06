"""Physics-plan step 13b: a drape on the GPU while the app draws. A headless renderer (fv.Session, its stream
read so frames come at the app's own pace), Mirel in the Kai Dress standing, the camera orbiting all the while.
First the orbit alone (or, with --still, the camera still while a still refines), then dForce turned on, until the drape lands: how long it took, and the gaps between
frames meanwhile (the longest, the 99th centile, the median) against the orbit alone.
FV_PHYSICS_GPU_DEBUG=12 in the environment runs the solver as before step 13 (a dispatch a colour, on the
renderer's thread), for an A/B on one build.
With --again, once the drape lands a pose edit (the hip turned, --turn degrees) drapes it again: the solver
kept from the first drape starts over on its model and buffers (physics-plan step 13b), so the second drape
is timed from the edit as the first is from dForce turned on.

  python -I drape_in_frame.py [--label x] [--out dir] [--wear rel]

Run it on an idle GPU (see the memory note on GPU timing): a game or another renderer skews every number.
"""
import argparse
import json
import os
import sys
import threading
import time
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / "scripts"))
from fv import Session  # noqa: E402

ap = argparse.ArgumentParser()
ap.add_argument("--label", default="run")
ap.add_argument("--out", default=str(REPO / "output" / "physics-gate" / "drape-in-frame"))
ap.add_argument("--figure", default="People/Genesis 9/Characters/Mirel.duf")
ap.add_argument("--wear", default="People/Genesis 9/Clothing/ZKuro/ZK Kai Dress/ZK Kai Dress.duf")
ap.add_argument("--still", action="store_true", help="the camera still: the drape beside a still that refines")
ap.add_argument("--again", action="store_true", help="a pose edit after the drape, and its drape timed")
ap.add_argument("--turn", type=float, default=10.0, help="--again's hip turn, degrees")
ap.add_argument("--exe", help="another renderer build (a side copy, when the app holds the usual one)")
ap.add_argument("--no-contact", action="store_true", help="body contact off: a pose edit then leaves the rest cages as they were")
ap.add_argument("--pose", default="People/Genesis 9/Poses/3D Sugar/Lifestyle Walk/LW G9 Feminine 05 Standing.duf")
args = ap.parse_args()
out = Path(args.out) / args.label
out.mkdir(parents=True, exist_ok=True)
size = (1280, 720)


def gaps(frames):
    t = [f[0] for f in frames]
    d = sorted((b - a) * 1000 for a, b in zip(t, t[1:]))
    if not d:
        return {"frames": len(t)}
    return {"frames": len(t), "medianMs": round(d[len(d) // 2], 1), "p99Ms": round(d[int(0.99 * (len(d) - 1))], 1), "longestMs": round(d[-1], 1)}


class Orbit:
    """A drag across the view at 60 events a second, back and forth, so every frame moves."""

    def __init__(self, r):
        self.r, self.on = r, True
        self.x, self.y = size[0] / 2, size[1] / 2
        r.input([{"t": "down", "b": 0, "x": self.x, "y": self.y}])
        self.thread = threading.Thread(target=self.run, daemon=True)
        self.thread.start()

    def run(self):
        i = 0
        while self.on:
            self.x += 4.0 * (1 if (i // 90) % 2 == 0 else -1)
            self.r.input([{"t": "move", "x": self.x, "y": self.y}])
            i += 1
            time.sleep(1 / 60)

    def stop(self):
        self.on = False
        self.thread.join()
        self.r.input([{"t": "up", "b": 0, "x": self.x, "y": self.y}])


result = {"label": args.label, "debug": os.environ.get("FV_PHYSICS_GPU_DEBUG", ""), "still": args.still, "contact": not args.no_contact}
with Session(size=size, stream=True, logs=out, settings={"maxTextureSize": 256}, **({"exe": args.exe} if args.exe else {})) as r:
    t = time.perf_counter()
    prop = r.wait_job(r.cmd("load", {"rel": args.figure})["job"]).get("prop")
    r.wait_jobs()
    r.wait_job(r.cmd("wear", {"prop": prop, "rel": args.wear})["job"])
    r.wait_jobs()
    r.wait_job(r.cmd("load", {"rel": args.pose, "prop": prop})["job"])
    r.wait_jobs()
    if args.no_contact:
        r.cmd("figure.contact", {"prop": prop, "on": False})
    r.cmd("dforce.enable", {"prop": prop, "on": False})
    result["setupS"] = round(time.perf_counter() - t, 1)
    # what the load left running in the background (textures landing, the wear's own settle) done first
    time.sleep(6.0)

    orbit = None if args.still else Orbit(r)
    time.sleep(1.0)
    t0 = time.perf_counter()
    time.sleep(4.0)
    result["orbitAlone"] = gaps(r.frames_since(t0))

    t_on = time.perf_counter()
    r.cmd("dforce.enable", {"prop": prop, "on": True})
    end = t_on + 60
    landed = None
    seen_busy = False
    while time.perf_counter() < end:
        d = r.topic(f"dforce/{prop}") or {}
        seen_busy = seen_busy or bool(d.get("busy"))
        if seen_busy and d.get("draped", 0) > 0 and not d.get("busy"):
            landed = time.perf_counter()
            break
        time.sleep(0.01)
    if orbit:
        orbit.stop()
    result["drapeS"] = round(landed - t_on, 2) if landed else None
    result["whileDraping"] = gaps([f for f in r.frames_since(t_on) if landed is None or f[0] <= landed])
    result["topic"] = r.topic(f"dforce/{prop}")

    if args.again and landed:
        time.sleep(1.5)
        orbit = None if args.still else Orbit(r)
        t_edit = time.perf_counter()
        r.cmd("pose.set", {"prop": prop, "values": {"hip/rotation/y": args.turn}})
        again, seen_busy = None, False
        while time.perf_counter() < t_edit + 60:
            d = r.topic(f"dforce/{prop}") or {}
            seen_busy = seen_busy or bool(d.get("busy"))
            if seen_busy and not d.get("busy"):
                again = time.perf_counter()
                break
            time.sleep(0.01)
        if orbit:
            orbit.stop()
        result["againS"] = round(again - t_edit, 2) if again else None
        result["whileAgain"] = gaps([f for f in r.frames_since(t_edit) if again is None or f[0] <= again])

log = (out / "native.log").read_text(encoding="utf-8", errors="replace").splitlines()
result["log"] = [l for l in log if "dForce GPU" in l or "dforceGpuSettle" in l or "dforce:" in l.lower() and "fv-time" in l]
json.dump(result, open(out / "result.json", "w"), indent=1)
print(json.dumps({k: v for k, v in result.items() if k != "log"}, indent=1))
for l in result["log"][-12:]:
    print("  ", l)
