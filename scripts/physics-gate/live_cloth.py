"""Physics-plan steps 13b-13c: live cloth on a playing clip, what it costs a frame. A headless renderer (fv.Session,
its stream read so frames come at the app's own pace), Mirel in the Kai Dress walking in place (Mocap Online's
relaxed loop, retargeted to Genesis 9), the camera still.

Three windows of --seconds each, the clip playing throughout:
- alone: dForce off, the conforming dress;
- live: dForce on in live mode on the GPU solver (dforce.mode "gpu"), after its first settle;
- with --cpu, live on the CPU island as well (dforce.mode "live").
For each: the gaps between streamed frames (median, 99th centile, longest), and the renderer's per-second
[fv-time] lines in that window summed: the host update's phases (drag frames), the live step's parts
(dforce: live, ...) and the GPU solver's (dforceGpu: ...).

  python -I live_cloth.py [--label x] [--out dir] [--seconds 8] [--cpu] [--exe path]

Run it on an idle GPU (see the memory note on GPU timing): a game or another renderer skews every number.
"""
import argparse
import json
import re
import sys
import time
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / "scripts"))
from fv import Session  # noqa: E402

ap = argparse.ArgumentParser()
ap.add_argument("--label", default="run")
ap.add_argument("--out", default=str(REPO / "output" / "physics-gate" / "live-cloth"))
ap.add_argument("--figure", default="People/Genesis 9/Characters/Mirel.duf")
ap.add_argument("--wear", default="People/Genesis 9/Clothing/ZKuro/ZK Kai Dress/ZK Kai Dress.duf")
ap.add_argument("--clip", default="People/Genesis 8 Female/Poses/Mocap Online/Walks Animation/Walk 01 Relaxed Loop IP Victoria 8.duf")
ap.add_argument("--seconds", type=float, default=8.0)
ap.add_argument("--cpu", action="store_true", help="also a window of live on the CPU island")
ap.add_argument("--exe", help="another renderer build (a side copy, when the app holds the usual one)")
args = ap.parse_args()
out = Path(args.out) / args.label
out.mkdir(parents=True, exist_ok=True)
size = (1280, 720)
log_path = out / "native.log"


def gaps(frames):
    t = [f[0] for f in frames]
    d = sorted((b - a) * 1000 for a, b in zip(t, t[1:]))
    if not d:
        return {"frames": len(t)}
    return {"frames": len(t), "fps": round((len(t) - 1) / (t[-1] - t[0]), 1), "medianMs": round(d[len(d) // 2], 1),
            "p99Ms": round(d[int(0.99 * (len(d) - 1))], 1), "longestMs": round(d[-1], 1)}


def log_lines():
    try:
        return log_path.read_text(encoding="utf-8", errors="replace").splitlines()
    except OSError:
        return []


ACCUM = re.compile(r"\[fv-time\] (.+?): (\d+) calls, ([\d.]+) ms mean, ([\d.]+) max")
DRAG = re.compile(r"\[fv-time\] drag frames: (\d+), loop ([\d.]+) ms mean, ([\d.]+) max; host update ([\d.]+) ms mean, ([\d.]+) max \((.*)\); recording ([\d.]+) ms mean")


def summed(lines):
    """The window's per-second lines summed: each accumulator's calls, mean and max; the drag frames' loop, host
    update and its phases, weighted by frames."""
    acc, frames, loop, host, rec, phases = {}, 0, 0.0, 0.0, 0.0, {}
    for l in lines:
        m = DRAG.search(l)
        if m:
            n = int(m.group(1))
            frames += n
            loop += n * float(m.group(2))
            host += n * float(m.group(4))
            rec += n * float(m.group(7))
            for part in m.group(6).split(", "):
                name, _, ms = part.rpartition(" ")
                try:
                    phases[name] = phases.get(name, 0.0) + n * float(ms)
                except ValueError:
                    pass
            continue
        m = ACCUM.search(l)
        if m:
            name, n, mean, mx = m.group(1), int(m.group(2)), float(m.group(3)), float(m.group(4))
            a = acc.setdefault(name, {"calls": 0, "sum": 0.0, "max": 0.0})
            a["calls"] += n
            a["sum"] += n * mean
            a["max"] = max(a["max"], mx)
    res = {name: {"calls": a["calls"], "mean": round(a["sum"] / max(1, a["calls"]), 2), "max": round(a["max"], 2)}
           for name, a in sorted(acc.items()) if name.startswith(("dforce", "dforceGpu"))}
    if frames:
        res["dragFrames"] = {"frames": frames, "loopMs": round(loop / frames, 1), "hostMs": round(host / frames, 1),
                             "recordMs": round(rec / frames, 1), "phases": {k: round(v / frames, 2) for k, v in phases.items()}}
    return res


def frametimes(r, since=0):
    try:
        return json.loads(r.get(f"/frametimes?since={since}"))
    except Exception:  # an older renderer without it
        return {"next": 0, "interval": [], "gpu": []}


def window(r, name, seconds):
    n0 = len(log_lines())
    f0 = frametimes(r).get("next", 0)
    t0 = time.perf_counter()
    time.sleep(seconds)
    frames = r.frames_since(t0)
    gpu = sorted(frametimes(r, f0).get("gpu", []))
    time.sleep(1.2)  # the last second's lines
    lines = log_lines()[n0:]
    out = {"name": name, "gaps": gaps(frames), "counted": summed(lines)}
    if gpu:
        out["rendererGpuMs"] = {"frames": len(gpu), "median": round(gpu[len(gpu) // 2], 2), "p90": round(gpu[int(0.9 * (len(gpu) - 1))], 2),
                                "mean": round(sum(gpu) / len(gpu), 2)}
    return out


def live_settled(r, prop, mode, timeout=60):
    """dForce on in `mode`, until its first settle is in (busy seen, then not, with a drape)."""
    r.cmd("dforce.mode", {"prop": prop, "mode": mode})
    r.cmd("dforce.enable", {"prop": prop, "on": True})
    t = time.perf_counter()
    seen_busy = False
    while time.perf_counter() < t + timeout:
        d = r.topic(f"dforce/{prop}") or {}
        seen_busy = seen_busy or bool(d.get("busy"))
        if seen_busy and not d.get("busy") and d.get("draped", 0) > 0:
            return round(time.perf_counter() - t, 2)
        time.sleep(0.02)
    return None


result = {"label": args.label, "clip": args.clip, "seconds": args.seconds, "windows": []}
with Session(size=size, stream=True, logs=out, settings={"maxTextureSize": 256}, **({"exe": args.exe} if args.exe else {})) as r:
    t = time.perf_counter()
    prop = r.wait_job(r.cmd("load", {"rel": args.figure})["job"]).get("prop")
    r.wait_jobs()
    r.wait_job(r.cmd("wear", {"prop": prop, "rel": args.wear})["job"])
    r.wait_jobs()
    r.cmd("dforce.enable", {"prop": prop, "on": False})
    r.wait_job(r.cmd("load", {"rel": args.clip, "prop": prop, "as": "animation"})["job"])
    r.wait_jobs()
    anim = r.topic("animation") or {}
    if anim.get("current") is not None:
        r.cmd("anim.loop", {"loop": True})
    result["animation"] = {k: anim.get(k) for k in ("current", "playing", "loop")}
    result["setupS"] = round(time.perf_counter() - t, 1)
    # what the load left running in the background (textures landing) done first
    time.sleep(6.0)

    result["windows"].append(window(r, "alone", args.seconds))
    result["liveGpuFirstSettleS"] = live_settled(r, prop, "gpu")
    time.sleep(1.0)
    result["windows"].append(window(r, "live gpu", args.seconds))
    result["topicGpu"] = r.topic(f"dforce/{prop}")
    if args.cpu:
        r.cmd("dforce.enable", {"prop": prop, "on": False})
        time.sleep(1.0)
        result["liveCpuFirstSettleS"] = live_settled(r, prop, "live", timeout=120)
        time.sleep(1.0)
        result["windows"].append(window(r, "live cpu", args.seconds))
    result["animationAfter"] = {k: (r.topic("animation") or {}).get(k) for k in ("current", "playing", "time")}

log = log_lines()
result["log"] = [l for l in log if "dForce GPU" in l or "dforceGpuSettle" in l]
json.dump(result, open(out / "result.json", "w"), indent=1)
print(json.dumps({k: v for k, v in result.items() if k != "log"}, indent=1))
for l in result["log"][-8:]:
    print("  ", l)
