"""A flight over a planted planet, measured: what a moving frame costs and how far behind the stream runs.

    python scripts/world-flight.py --label before
    python scripts/world-flight.py --label after --against output/world-flight/before.json

Stands the default planet with the backdrop's kit (assets/backdrop), finds the wood nearest the
figures' site, and flies four legs from it:

    hover    still, at head height in the wood
    low      19 m/s at 8 m over the ground
    fast     100 m/s at 60 m
    descent  from 3 km up down to 40 m, 100 m/s along and 150 m/s down
    boost    210 m/s at 40 m: the ship boosted near the ground (`--legs` to ask for it)
    jet      600 m/s at 300 m: the ship boosted a few hundred metres up (`--legs` to ask for it)

A leg's numbers: the gaps between rendered frames (/frametimes), the profiler's `Retained sync`
(the scene's sync: its CPU time is what a change costs) and `Path Trace (RTX)` sections, the TLAS
build's GPU time (the `blasTimeBuilds` line in native.log), and the planet's stream
(backdrop.status): quads wanted and not yet drawn, how late the latest is (0: just asked for,
toward 1: the camera is at it), plants standing, and what following the camera costs the host a
frame. `plantWork` is what the plants gave the sync a second (copies re-held, moved a step, shown or
hidden, and shown with their quad), and `log` the leg's bytes of the session's native.log, for lines
read after it (a build's own `fv::timing::Accum` summaries).

Needs what scripts/fv.py needs, the kit downloaded (World > Plants in the app), and a GPU nobody
else is timing on. A few minutes.
"""

import argparse
import json
import math
import re
import statistics
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import fv  # noqa: E402

OUT = fv.REPO / "output" / "world-flight"
KIT = fv.ASSETS / "backdrop"
SECTIONS = ("Retained sync", "Path Trace (RTX)", "DLSS")
TLAS_LINE = re.compile(r"TLAS ([0-9.]+) ms over (\d+) rows(?:; sync of (\d+) entities, (\d+) instances, (\d+) rows)?")

# name: (metres a second along, metres over the ground, seconds); the descent's height is where it ends
LEGS = {"hover": (0.0, 1.7, 8.0), "low": (19.0, 8.0, 20.0), "fast": (100.0, 60.0, 20.0), "descent": (100.0, 40.0, 24.0),
        "boost": (210.0, 40.0, 20.0), "jet": (600.0, 300.0, 20.0)}
FOUR = "hover,low,fast,descent"  # (the legs flown when none are asked: those every earlier run has)
DESCENT_FROM, DESCENT_RATE = 3000.0, 150.0


def percentile(values, share):
    if not values:
        return 0.0
    ordered = sorted(values)
    return ordered[min(len(ordered) - 1, int(share * len(ordered)))]


def gpu_memory():
    """The card's memory in use, MiB (everything on it: read against another run's, not alone)."""
    try:
        return int(subprocess.run(["nvidia-smi", "--query-gpu=memory.used", "--format=csv,noheader,nounits"], capture_output=True, text=True, timeout=10).stdout.split()[0])
    except Exception:  # noqa: BLE001
        return None


def status(s, at=None):
    return s.cmd("backdrop.status", {"at": at} if at else {})["planet"]


def find_wood(s, reach=3000.0, step=150.0):
    """The wood nearest the site with a kilometre of wood ahead of it along some heading: where the
    flight starts, and the heading. The site itself when there is none."""
    def wooded(x, z):
        at = status(s, [x, 0.0, z])["at"]
        return at["biome"] == "forest" and at["share"] > 0.8 and not at["water"] and at["elevation"] > 3.0

    known = {}

    def cell(i, k):
        if (i, k) not in known:
            known[(i, k)] = wooded(i * step, k * step)
        return known[(i, k)]

    n = int(reach / step)
    places = sorted(((i, k) for i in range(-n, n + 1) for k in range(-n, n + 1)), key=lambda p: p[0] * p[0] + p[1] * p[1])
    ahead = max(1, int(1000.0 / step))
    for i, k in places:
        if not cell(i, k):
            continue
        for di, dk in ((1, 0), (0, 1), (-1, 0), (0, -1), (1, 1), (-1, 1), (1, -1), (-1, -1)):
            if all(abs(i + di * a) <= n and abs(k + dk * a) <= n and cell(i + di * a, k + dk * a) for a in range(1, ahead + 1)):
                length = math.hypot(di, dk)
                return [i * step, k * step], [di / length, dk / length]
    return [0.0, 0.0], [1.0, 0.0]


def goto(s, position, heading, down=0.12):
    target = [position[0] + heading[0] * 100.0, position[1] - down * 100.0, position[2] + heading[1] * 100.0]
    s.cmd("camera.goto", {"position": position, "target": target, "up": [0, 1, 0]})


def settle(s, timeout=120.0):
    """Until the stream has nothing waiting and no batch out, or the timeout."""
    end = time.time() + timeout
    while time.time() < end:
        p = status(s)
        if p and p["waiting"] == 0 and not p["busy"] and p["shown"] > 0:
            return True
        time.sleep(0.2)
    return False


def fly(s, name, start, heading):
    speed, height, seconds = LEGS[name]
    descent = name == "descent"
    y = 0.0
    # onto the ground's height at the start, the stream caught up, before anything is counted
    for _ in range(40):
        goto(s, [start[0], y, start[1]], heading)
        over = status(s)["eye"]["height"]
        wanted = DESCENT_FROM if descent else height
        if abs(over - wanted) < 0.2:
            break
        y += wanted - over
    goto(s, [start[0], y, start[1]], heading)
    settle(s)
    time.sleep(1.0)

    log = s.logs / "native.log"
    log_from = log.stat().st_size
    times_from = json.loads(s.get("/frametimes"))["next"]
    intervals, sections, waiting, late, standing, heights = [], {n: {"cpu": [], "gpu": []} for n in SECTIONS}, [], [], [], []
    began = status(s)
    follow_from = began.get("follow")  # (a renderer before it counted them has none)
    work_from = began.get("plantWork")
    t0 = time.perf_counter()
    last_poll = last_stats = 0.0
    over = wanted
    while True:
        t = time.perf_counter() - t0
        if t >= seconds:
            break
        along = speed * t
        if descent:
            wanted = max(height, DESCENT_FROM - DESCENT_RATE * t)
        if t - last_poll >= 0.1:
            p = status(s)
            over = p["eye"]["height"]
            y += 0.6 * (wanted - over)  # follows the ground, and the sphere falling away
            waiting.append(p["waiting"])
            late.append(p["late"])
            standing.append(p["standing"] + p["tiled"])
            heights.append(over)
            last_poll = t
        if t - last_stats >= 0.5:
            for section in (s.stats().get("profile") or {}).get("sections", []):
                if section["name"] in sections:
                    sections[section["name"]]["cpu"].append(section["cpu"])
                    sections[section["name"]]["gpu"].append(section["gpu"])
            last_stats = t
            # (the ring holds 512 frames: read before it turns over)
            got = json.loads(s.get(f"/frametimes?since={times_from}"))
            intervals += got["interval"]
            times_from = got["next"]
        goto(s, [start[0] + heading[0] * along, y, start[1] + heading[1] * along], heading, down=0.5 if descent else 0.12)
    intervals += json.loads(s.get(f"/frametimes?since={times_from}"))["interval"]
    ended = status(s)
    follow_to, host, shown = ended.get("follow"), {"ms": None, "slow": None}, ended["shown"]
    if follow_from and follow_to and follow_to["frames"] > follow_from["frames"]:
        host = {"ms": round((follow_to["ms"] - follow_from["ms"]) / (follow_to["frames"] - follow_from["frames"]), 3), "slow": follow_to["slow"] - follow_from["slow"]}
    # what the plants gave the scene's sync, copies of mesh parts a second (a second, not a frame: a
    # slower frame takes in more of the flight)
    work_to = ended.get("plantWork")
    plant_work = {k: round((work_to[k] - work_from[k]) / seconds) for k in work_to} if work_from and work_to else None
    log_to = log.stat().st_size
    with open(log, "r", encoding="utf-8", errors="replace") as f:
        f.seek(log_from)
        found = list(TLAS_LINE.finditer(f.read()))
        tlas = [(float(m.group(1)), int(m.group(2))) for m in found]
        # what a sync looked at, in frames sampled as the builds are: entities, instances, TLAS rows
        work = [tuple(int(m.group(g)) for g in (3, 4, 5)) for m in found if m.group(3)]
    middle = lambda values: round(statistics.median(values), 3) if values else None  # noqa: E731
    return {
        "frames": len(intervals),
        "gapMs": {"median": middle(intervals), "p95": round(percentile(intervals, 0.95), 2), "p99": round(percentile(intervals, 0.99), 2),
                  "worst": round(max(intervals, default=0.0), 2), "over33": sum(1 for i in intervals if i > 33.4), "over50": sum(1 for i in intervals if i > 50.0)},
        "sections": {n: {"cpu": middle(v["cpu"]), "cpuWorst": round(max(v["cpu"], default=0.0), 3), "gpu": middle(v["gpu"]), "gpuWorst": round(max(v["gpu"], default=0.0), 3)}
                     for n, v in sections.items()},
        "tlas": {"builds": len(tlas), "ms": middle([t for t, _ in tlas]), "worstMs": round(max((t for t, _ in tlas), default=0.0), 3), "rows": max((r for _, r in tlas), default=0)},
        "stream": {"waiting": middle(waiting), "waitingWorst": max(waiting, default=0), "late": middle(late), "lateWorst": round(max(late, default=0.0), 3),
                   "plants": int(statistics.median(standing)) if standing else 0, "plantsMost": max(standing, default=0)},
        "height": {"least": round(min(heights, default=0.0), 1), "most": round(max(heights, default=0.0), 1)},
        # what following the camera costs the host a frame (the cut, quads landing, plants shown by
        # their distance, grass tiles), and its frames of over 4 ms
        "host": host,
        "plantWork": plant_work,
        "syncWork": {"entities": middle([w[0] for w in work]), "instances": middle([w[1] for w in work]), "rows": middle([w[2] for w in work]),
                     "instancesMost": max((w[1] for w in work), default=None)},
        "quads": shown,
        "gpuMB": gpu_memory(),
        # the leg's bytes of native.log, for lines read after (fv::timing summaries)
        "log": [log_from, log_to],
    }


def table(result, against=None):
    rows = [("", "frames", "gap med", "p95", "worst", ">33", ">50", "sync cpu", "worst", "host cpu", ">4", "trace gpu", "tlas gpu", "rows", "late", "worst", "waiting", "plants", "quads", "gpu MB",
             "held/s", "stepped/s", "flipped/s", "revealed/s")]
    for runs in ([result] if not against else [against, result]):
        for name, leg in runs["legs"].items():
            g, sec, st = leg["gapMs"], leg["sections"], leg["stream"]
            host = leg.get("host") or {"ms": None, "slow": None}
            work = leg.get("plantWork") or {}
            rows.append((f"{runs['label']} {name}", leg["frames"], g["median"], g["p95"], g["worst"], g["over33"], g["over50"], sec["Retained sync"]["cpu"], sec["Retained sync"]["cpuWorst"],
                         host["ms"], host["slow"], sec["Path Trace (RTX)"]["gpu"], leg["tlas"]["ms"], leg["tlas"]["rows"], st["late"], st["lateWorst"], st["waitingWorst"], st["plants"], leg.get("quads"), leg.get("gpuMB"),
                         work.get("held"), work.get("stepped"), work.get("flipped"), work.get("revealed")))
    widths = [max(len(str(r[c])) for r in rows) for c in range(len(rows[0]))]
    return "\n".join("  ".join(str(v).rjust(w) if c else str(v).ljust(w) for c, (v, w) in enumerate(zip(r, widths))) for r in rows)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--label", default="run")
    ap.add_argument("--legs", default=FOUR, help=f"of {', '.join(LEGS)}")
    ap.add_argument("--size", default="1280x720")
    ap.add_argument("--radius", type=float, default=20.0, help="the planet's, km")
    ap.add_argument("--density", type=float, default=1.0)
    ap.add_argument("--against", help="an earlier run's .json, printed above this one")
    ap.add_argument("--exe", default=str(fv.EXE))
    ap.add_argument("--params", default="{}", help="renderer parameters over the session's, as JSON (the app's own: src/lib/native/rtx.ts)")
    ap.add_argument("--settle", type=float, default=0.0, help="seconds in the wood before the first leg (a shader variant building)")
    args = ap.parse_args()
    if not (KIT / "kit.json").exists():
        sys.exit(f"no kit at {KIT}: download the plants in the app (World > Plants)")
    size = tuple(int(v) for v in args.size.split("x"))
    OUT.mkdir(parents=True, exist_ok=True)
    result = {"label": args.label, "size": list(size), "radius": args.radius, "density": args.density, "legs": {}}
    with fv.Session(size=size, exe=args.exe, logs=OUT / f"{args.label}-logs", stream=True, settings={"backdropKit": str(KIT)}) as s:
        # the app's own: a bare session starts every camera path "in water" on a planet
        s.params({"ptVolumeDiffuseExit": True, "ptCameraMedium": False, "blasTimeBuilds": True} | json.loads(args.params))
        s.cmd("backdrop.set", {"kind": "planet", "radius": args.radius, "density": args.density})
        end = time.time() + 300
        while time.time() < end:
            answer = s.cmd("backdrop.status")
            if answer["state"] == "ready" and answer["planet"] and answer["planet"]["standing"] + answer["planet"]["tiled"] > 0:
                break
            time.sleep(0.25)
        else:
            sys.exit("the planet did not stand planted in 300 s")
        # (a large planet's woods may be far from where the figures stand)
        reach = max(3000.0, 300.0 * args.radius)
        start, heading = find_wood(s, reach, max(150.0, reach / 60.0))
        result["start"], result["heading"] = start, heading
        print(f"wood at {start}, heading {heading}", flush=True)
        if args.settle > 0.0:
            goto(s, [start[0], 30.0, start[1]], heading)
            time.sleep(args.settle)
        for name in args.legs.split(","):
            result["legs"][name] = fly(s, name, start, heading)
            print(f"{name}: {json.dumps(result['legs'][name])}", flush=True)
    path = OUT / f"{args.label}.json"
    path.write_text(json.dumps(result, indent=1), encoding="utf-8")
    against = json.loads(Path(args.against).read_text(encoding="utf-8")) if args.against else None
    print(table(result, against))
    print(path)


if __name__ == "__main__":
    main()
