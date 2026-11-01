"""What a real scene costs on the GPU, and what the GPU does at and past its budget: numbers no unit test can
give, as they are the driver's.

    python -I scripts/memory-limit-check.py
    python -I scripts/memory-limit-check.py --rel "People/Genesis 9/Characters/Mia 9.duf" --parts ledger,frame

Ten parts, each printed as it runs and all kept in output/fv/memory-limit/results.json:
- hits: what first hits want, with another character far behind the first, what comes down for it, and what the
  view turning to that one does. It only lowers a setting and allocates nothing, as detail does;
- detail: short of memory past settling and textures at 2K, a worn item comes down a step, and back with room: what
  each holds, on the GPU and in system memory. It only lowers a setting and allocates nothing, so it can run beside
  another program, though its times then aren't this program's alone;
- settle: short of memory, what isn't being edited lets go of what only remakes it: what that frees, whether the
  still is the same, and what the first pose after it costs;
- ram: the same hair put on and taken off, the renderer's system memory each time;
- hitch: how long a moving view stops for a wear, and how soon a clear lets a wear's work go;
- what the scene holds, by who reads it and per mesh, in bytes a triangle (render.ledger), and again at rest;
- drag: the head turned on the real GPU: its frame's timers, and what the ledger holds while it moves;
- what a pixel of the frame costs per mode, from the driver's usage at two sizes;
- the limit: memoryFillMB takes device memory a block at a time while a moving RTX view runs, writing --write MB
  of it each frame so that a block moved to system memory shows in the frame's time, until an allocation fails,
  frames crawl, or --over GB past the budget, then gives it back;
- spill: the same hair on a card with room and on a full one, whose BLASes and streams then land in system memory.

Past the budget the driver may stall the whole desktop for seconds: run the limit part with nothing else on the GPU.
About three minutes. Reads the texture cache through hard links of its own, so a cook or an eviction here doesn't
touch the app's files. Needs what fv.py needs.
"""

import argparse
import json
import math
import os
import re
import shutil
import sys
import threading
import time
from pathlib import Path

import psutil

sys.path.insert(0, str(Path(__file__).resolve().parent))
import fv  # noqa: E402

MB = 1 << 20
LINKS = fv.REPO / "output" / "fv" / "memory-limit-links"
WORK = fv.REPO / "output" / "fv" / "memory-limit"
SKIN = "measured"
CLASSES = ("drawn", "bvh", "remake", "working", "unread", "images", "scene")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--rel", default="People/Genesis 9/Characters/RKS Dejla 9.duf", help="a character in the library")
    ap.add_argument("--wear", default="People/Genesis 9/Hair/FeSoul/dForce FE Elegant Wave Long Hair/dForce FE Elegant Wave Long Hair.duf", help="what it wears")
    ap.add_argument("--other", default="People/Genesis 9/Characters/Mia 9.duf", help="the character far behind it (hits): two of one character share their images")
    ap.add_argument("--step", type=int, default=1024, help="the fill's step, in MB")
    ap.add_argument("--over", type=float, default=3.0, help="how far past the budget to go, in GB")
    ap.add_argument("--write", type=int, default=1024, help="how much of the fill is written whole each frame, in turn, in MB")
    ap.add_argument("--parts", default="ledger,frame,limit", help="which parts, of ledger, ram, hitch, settle, detail, hits, drag, frame, limit and spill")
    ap.add_argument("--idle", type=int, default=30, help="how long the ledger's second reading waits, in s")
    args = ap.parse_args()

    LINKS.mkdir(parents=True, exist_ok=True)
    for f in (fv.ASSETS / ".cache" / "textures").iterdir():
        if f.is_file() and not (LINKS / f.name).exists():
            os.link(f, LINKS / f.name)

    app = json.loads(fv.SETTINGS.read_text(encoding="utf-8"))
    names = ("maxTextureSize", "subdivision")
    settings = {k: app[k] for k in names if k in app}
    parts = args.parts.split(",")
    out = {"settings": settings, "rel": args.rel, "wear": args.wear}

    def session(**more):
        return fv.Session(logs=WORK, tex_cache=LINKS, stream=True, copy_name="vk_gltf_renderer_memlimit.exe", settings=settings, **more)

    def scene(r, wear=True):
        prop = r.load(args.rel)
        if wear and args.wear:
            r.wear(prop, args.wear)
        r.cmd("render.mode", {"mode": "rtx", "skin": SKIN})
        r.params({"dlssEnable": True})
        time.sleep(3)
        return prop

    try:
        if "ledger" in parts:
            with session() as r:
                scene(r)
                out["ledger"] = ledger_report(r)
                # what only a pass reads goes once it has been idle a while (600 frames)
                time.sleep(args.idle)
                print(f"after {args.idle} s at rest:")
                out["ledgerIdle"] = ledger_report(r)
        if "ram" in parts:
            with session() as r:
                out["ram"] = ram_report(r, args.rel, args.wear)
        if "hitch" in parts:
            with session() as r:
                out["hitch"] = hitch_report(r, args.rel, args.wear)
        if "settle" in parts:
            with session() as r:
                out["settle"] = settle_report(r, scene(r))
        if "detail" in parts:
            with session() as r:
                out["detail"] = detail_report(r, scene(r))
        if "hits" in parts:
            with session() as r:
                out["hits"] = hits_report(r, scene(r), args.other)
        if "drag" in parts:
            with session(mcp=True) as r:
                out["drag"] = drag_report(r, scene(r))
        if "frame" in parts:
            out["frame"] = frame_report(session, scene)
        if "spill" in parts:
            out["spill"] = spill_report(session, args.rel, args.wear)
        if "limit" in parts:
            with session() as r:
                scene(r)
                out["limit"] = limit_report(r, args.step, args.over, args.write)
    finally:
        WORK.mkdir(parents=True, exist_ok=True)
        (WORK / "results.json").write_text(json.dumps(out, indent=1), encoding="utf-8")
        shutil.rmtree(LINKS, ignore_errors=True)  # the links only
    print("results:", WORK / "results.json")
    log = WORK / "native.log"
    if log.exists():
        fills = re.findall(r"\[memory fill\] block (\d+): result (-?\d+) in ([\d.]+) ms, memory type (\d+)", log.read_text(encoding="utf-8", errors="replace"))
        slow = sorted(fills, key=lambda f: -float(f[2]))[:5]
        print("slowest allocations:", [(int(b), float(ms), f"type {t}") for b, _, ms, t in slow])
    return 0


def ledger_report(r):
    led = r.cmd("render.ledger")
    budget = r.cmd("render.budget")
    t = led["total"]
    print(f"scene {t['total'] / MB:.0f} MB; allocated {budget['allocatorAllocationBytes'] / MB:.0f} in blocks of {budget['allocatorBlockBytes'] / MB:.0f}; "
          f"driver usage {budget['usageBytes'] / MB:.0f}, budget {budget['budgetBytes'] / MB:.0f} MB")
    print("  " + ", ".join(f"{c} {t[c] / MB:.0f}" for c in CLASSES))
    print("  largest meshes, bytes a triangle:")
    print("    " + " ".join(f"{c:>8}" for c in ("MB", "kTris", *CLASSES[:5])))
    for m in sorted(led["meshes"], key=lambda m: -m["total"])[:8]:
        tris = max(m["triangles"], 1)
        print(f"    {m['total'] / MB:8.0f} {tris / 1000:8.0f} " + " ".join(f"{m[c] / tris:8.1f}" for c in CLASSES[:5]))
    return {"total": t, "idleImages": led["idleImages"], "retiring": led["retiring"], "meshes": led["meshes"],
            "usageBytes": budget["usageBytes"], "budgetBytes": budget["budgetBytes"],
            "allocatorBlockBytes": budget["allocatorBlockBytes"], "allocatorAllocationBytes": budget["allocatorAllocationBytes"]}


def ram_report(r, rel, wear, tries=3):
    """System memory through try-ons: the same hair put on and taken off, the renderer's working set each time."""
    ps = psutil.Process(r.proc.pid)
    reading = lambda: ps.memory_info().rss / MB
    private = lambda: ps.memory_info().private / MB
    prop = r.load(rel)
    time.sleep(2)
    out = {"figure": reading(), "worn": [], "wornLater": [], "wornPrivate": [], "off": []}
    print(f"system memory: the figure {out['figure']:.0f} MB, {private():.0f} private")
    for i in range(tries):
        r.wear(prop, wear)
        time.sleep(2)
        out["worn"].append(reading())
        time.sleep(13)  # what uploads and prefetches held has gone by now
        out["wornLater"].append(reading())
        out["wornPrivate"].append(private())
        items = (r.topic(f"wardrobe/{prop}") or {}).get("items", {}) or {}
        for item in [k for k, v in items.items() if Path(wear).stem in str(v.get("source", v.get("rel", ""))) or Path(wear).stem in str(v.get("label", ""))]:
            r.cmd("wardrobe.remove", {"prop": prop, "item": item})
        time.sleep(3)
        out["off"].append(reading())
        print(f"  try-on {i + 1}: worn {out['worn'][-1]:.0f} MB, 15 s later {out['wornLater'][-1]:.0f} ({out['wornPrivate'][-1]:.0f} private), taken off {out['off'][-1]:.0f} MB")
    return out


def detail_report(r, prop):
    """A worn item comes down a step and another as the budget says less, and all the way back when it says what it did."""
    ps = psutil.Process(r.proc.pid)

    def reduced():
        items = (r.topic(f"wardrobe/{prop}") or {}).get("items", {}) or {}
        return {v.get("label"): v["reduced"] for v in items.values() if v.get("reduced")}

    def reading(name):
        led = r.cmd("render.ledger")
        memory = r.topic("memory") or {}
        largest = max(led["meshes"], key=lambda m: m["total"])
        out = {"scene": led["total"]["total"] / MB, "largest": largest["total"] / MB, "triangles": largest["triangles"], "ram": ps.memory_info().rss / MB, "private": ps.memory_info().private / MB,
               "lowered": memory.get("lowered", 0), "settled": memory.get("settled", 0), "reduced": reduced(), "next": memory.get("nextToGo", "")}
        print(f"  {name}: scene {out['scene']:.0f} MB, its largest mesh {out['largest']:.0f} MB of {out['triangles'] / 1000:.0f}K triangles; system memory {out['ram']:.0f} MB, {out['private']:.0f} private; "
              f"{out['lowered']} textures lowered, {out['settled']} settled; with less: {out['reduced']}; next: {out['next']!r}", flush=True)
        return out

    def wait_for(cond, timeout):
        end = time.monotonic() + timeout
        while time.monotonic() < end and not cond():
            time.sleep(0.25)
        return cond()

    # with the view moving, so that no frame is a still's: how long a swap stops the frame
    view = r.cmd("camera.get")
    stop = threading.Event()
    gaps = []

    def moving():
        since = json.loads(r.get("/frametimes"))["next"]
        step = 0
        while not stop.is_set():
            step += 1
            nudge = 0.002 * (1 if step % 2 else -1)
            r.cmd("camera.goto", {"position": [view["position"][0] + nudge, *view["position"][1:]], "target": view["target"], "up": view["up"]})
            if step % 8 == 0:
                answer = json.loads(r.get(f"/frametimes?since={since}"))
                gaps.extend(answer.get("interval") or [])
                since = answer["next"]
            time.sleep(0.05)

    worker = threading.Thread(target=moving)
    worker.start()
    print("a worn item's detail:")
    out = {"before": reading("as it came")}
    budget = r.cmd("render.budget")
    limit = (budget["budgetBytes"] - (budget["headroomBytes"] + 256 * MB) / 0.9) / MB
    start = time.monotonic()
    for _ in range(12):
        r.params({"sceneBudgetMB": int(limit)})
        if wait_for(lambda: reduced(), 8):
            break
        reading(f"at {limit:.0f} MB")
        limit -= 512
    out["cameDownAfter"] = time.monotonic() - start
    time.sleep(12)  # what it was is let go of, and what was asked is resident
    out["down"] = reading(f"down a step, {out['cameDownAfter']:.0f} s on")
    first = dict(reduced())
    limit -= 512
    r.params({"sceneBudgetMB": int(limit)})
    wait_for(lambda: reduced() != first, 24)
    time.sleep(12)
    out["further"] = reading("short again")
    start = time.monotonic()
    r.params({"sceneBudgetMB": 0})
    out["back"] = wait_for(lambda: not reduced(), 180)
    out["backAfter"] = time.monotonic() - start
    time.sleep(12)
    out["up"] = reading(f"room again, back after {out['backAfter']:.0f} s" if out["back"] else "room again, and not back after 180 s")
    stop.set()
    worker.join()
    worst = sorted(gaps, reverse=True)
    out["worstGaps"] = worst[:8]
    print(f"  the frame's longest stops, of {len(gaps)} frames: {[round(g) for g in worst[:8]]} ms", flush=True)
    return out


def hits_report(r, prop, other):
    """What first hits want and what that decides, with a second character far behind the first."""
    view = r.cmd("camera.get")
    far = r.load(other)
    # A level view, for along the floor stays in the frame: well behind the first and off to its side, in what
    # the view is far from it, whatever the scene's units
    along = [t - p for t, p in zip(view["target"], view["position"])]
    distance = math.sqrt(sum(a * a for a in along)) or 1
    level = math.hypot(along[0], along[2]) or 1
    along = [along[0] * distance / level, 0, along[2] * distance / level]
    view["position"] = [t - a for t, a in zip(view["target"], along)]
    r.cmd("camera.goto", {"position": view["position"], "target": view["target"], "up": view["up"]})
    shift = [along[0] * 8 - along[2] * 2.5, 0, along[2] * 8 + along[0] * 2.5]
    r.cmd("prop.set", {"prop": far, "transform": {"t": shift}})

    fitted_to = [r.cmd("render.budget")["budgetBytes"] / MB]

    def budget_for(headroom):
        # a tenth of what the scene is fitted to stays free, so headroom moves by 0.9 of it
        fitted_to[0] += (headroom - r.cmd("render.budget")["headroomBytes"] / MB) / 0.9
        return fitted_to[0]

    nudged = [0.05]

    def nudge():
        # a new rest: a view whose samples are done traces nothing, so it counts nothing either
        nudged[0] = -nudged[0]
        r.cmd("camera.goto", {"position": [view["position"][0] + nudged[0]] + view["position"][1:], "target": view["target"], "up": view["up"]})

    def counted(previous=None, timeout=30):
        end = time.monotonic() + timeout
        hits = []
        while time.monotonic() < end:
            hits = r.cmd("render.ledger").get("hits") or []
            if hits and hits != previous:
                return hits
            time.sleep(0.5)
        return hits

    def show(name, hits):
        by = {}
        for h in hits:
            bins = by.setdefault(h["prop"], [0] * 6)
            for i, n in enumerate(h["bins"]):
                bins[i] += n
        total = sum(sum(b) for b in by.values()) or 1
        print(f"  {name}: {total} hits")
        for p, bins in sorted(by.items()):
            print(f"    prop {p}: {100 * sum(bins) / total:.1f}%, wanting 256 or less to 8K: {bins}", flush=True)
        return by

    def lowered_lines(since):
        lines = (WORK / "native.log").read_text(encoding="utf-8", errors="replace").splitlines()[since:]
        for line in lines:
            if re.search(r"to fit GPU memory,|makes room:|textures raised:", line):
                print("    " + line[line.find("Retained scene:") + 16:][:700], flush=True)
        return since + len(lines)

    def lines_so_far():
        return len((WORK / "native.log").read_text(encoding="utf-8", errors="replace").splitlines())

    def rests(count):
        # from a move to its samples done, as the log has it: both ways round the same frames, so a few ms show
        since = lines_so_far()
        for _ in range(count):
            nudge()
            time.sleep(0.3)
            end = time.monotonic() + 8
            while time.monotonic() < end and not r.cmd("render.status").get("complete"):
                time.sleep(0.1)
        time.sleep(0.5)
        r.cmd("render.ledger")  # the log is written out when a next line comes
        lines = (WORK / "native.log").read_text(encoding="utf-8", errors="replace").splitlines()[since:]
        return [float(m.group(1)) for m in (re.search(r"Rendering finished: ([\d.]+) ms", l) for l in lines) if m]

    def reduced():
        items = {}
        for p in (prop, far):
            for v in ((r.topic(f"wardrobe/{p}") or {}).get("items", {}) or {}).values():
                if v.get("reduced"):
                    items[f"{p}: {v.get('label')}"] = v["reduced"]
        return items

    def state(name):
        memory = r.topic("memory") or {}
        print(f"  {name}: {memory.get('lowered', 0)} textures lowered, the largest to {memory.get('largest', 0)}, {memory.get('settled', 0)} settled; with less: {reduced()}", flush=True)

    print("what first hits want:")
    time.sleep(3)
    near_full = int(budget_for(600))
    # what counting costs: 8 frames of each rest, with the same frames around them
    cost = {"room": [], "counting": []}
    for _ in range(6):
        for name, limit in (("room", 0), ("counting", near_full)):
            r.params({"sceneBudgetMB": limit})
            time.sleep(2)  # the watch reads once a second
            cost[name] += rests(5)
    for name, times in cost.items():
        times.sort()
        print(f"  a rest with {name}: median {times[len(times) // 2]:.1f} ms, {times[0]:.1f} to {times[-1]:.1f}, of {len(times)}", flush=True)
    status = r.cmd("render.status") or {}
    print(f"  a rest is {status.get('samples')} samples of a cap of {status.get('maxSamples')}, in a still: {status.get('still')}")
    out = {"cost": cost}
    nudge()
    out["facing"] = show("facing the first", counted())
    # short of memory: what settles goes first, then what they want least of
    since = lines_so_far()
    for _ in range(12):
        r.params({"sceneBudgetMB": int(budget_for(-400))})
        end = time.monotonic() + 10
        while time.monotonic() < end and not (r.topic("memory") or {}).get("lowered"):
            time.sleep(0.25)
        state("squeezed")
        if (r.topic("memory") or {}).get("lowered"):
            break
    time.sleep(4)
    print("  short of memory:")
    state("came down")
    since = lowered_lines(since)
    before = r.cmd("render.ledger").get("hits")
    # the view turns to the second: what the first has makes way for it, what it has comes up with the room
    position = [p + s for p, s in zip(view["position"], shift)]
    target = [t + s for t, s in zip(view["target"], shift)]
    r.cmd("camera.goto", {"position": position, "target": target, "up": view["up"]})
    time.sleep(1)
    out["turned"] = show("facing the second", counted(before))
    time.sleep(12)
    print("  after it:")
    state("turned")
    since = lowered_lines(since)
    # short again: the first is out of view, hair and all, and gives way before what is looked at
    r.params({"sceneBudgetMB": int(budget_for(-400))})
    time.sleep(20)
    state("short again")
    since = lowered_lines(since)
    # a close-up of the second's face: what it wants back comes back, at the cost of what no ray reaches
    before = r.cmd("render.ledger").get("hits")
    face = [target[0], target[1] * 1.85, target[2]]
    r.cmd("camera.goto", {"position": [f + (p - t) * 0.08 for f, p, t in zip(face, position, target)], "target": face, "up": view["up"]})
    time.sleep(1)
    out["closeUp"] = show("a close-up", counted(before))
    time.sleep(6)
    state("6 s on")
    since = lowered_lines(since)
    time.sleep(40)  # all else a raising waits for: what it finds room for
    state("46 s on")
    lowered_lines(since)
    r.params({"sceneBudgetMB": 0})
    return out


def hitch_report(r, rel, wear):
    """How long the view stops when something big comes, with the view moving so that no frame is a still's: the gaps
    between frames through a wear and through taking it off, and how soon a clear lets a wear's work go."""
    ps = psutil.Process(r.proc.pid)
    prop = r.load(rel)
    r.cmd("render.mode", {"mode": "rtx", "skin": SKIN})
    r.params({"dlssEnable": True})
    time.sleep(3)
    view = r.cmd("camera.get")
    stop = threading.Event()

    def moving():
        step = 0
        while not stop.is_set():
            step += 1
            nudge = 0.002 * (1 if step % 2 else -1)
            r.cmd("camera.goto", {"position": [view["position"][0] + nudge, *view["position"][1:]], "target": view["target"], "up": view["up"]})
            time.sleep(0.05)

    def through(name, action):
        # read as it goes: the renderer keeps only its last 512 frames
        since = [json.loads(r.get("/frametimes"))["next"]]
        gaps = []

        def collect():
            answer = json.loads(r.get(f"/frametimes?since={since[0]}"))
            gaps.extend(answer.get("interval") or [])
            since[0] = answer["next"]

        start = time.monotonic()
        worker = threading.Thread(target=action)
        worker.start()
        while worker.is_alive():
            worker.join(2)
            collect()
        took = time.monotonic() - start
        time.sleep(1.5)
        collect()
        gaps.sort(reverse=True)
        gaps = gaps or [0]
        print(f"  {name}: {took:.2f} s; {len(gaps)} frames, median {gaps[len(gaps) // 2]:.0f} ms; worst {[round(g) for g in gaps[:5]]}; "
              f"{sum(g for g in gaps if g > 100) / 1000:.2f} s in gaps past 100 ms", flush=True)
        return {"seconds": took, "gaps": gaps[:20], "frames": len(gaps), "stopped": sum(g for g in gaps if g > 100) / 1000}

    def take_off():
        items = (r.topic(f"wardrobe/{prop}") or {}).get("items", {}) or {}
        for item in [k for k, v in items.items() if Path(wear).stem in str(v.get("source", v.get("rel", ""))) or Path(wear).stem in str(v.get("label", ""))]:
            r.cmd("wardrobe.remove", {"prop": prop, "item": item})

    out = {}
    mover = threading.Thread(target=moving)
    mover.start()
    print("the view moving, the gaps between frames:")
    try:
        out["still"] = through("nothing happening", lambda: time.sleep(2))
        for i in range(2):
            out[f"wear{i + 1}"] = through(f"wearing it, try {i + 1}", lambda: r.wear(prop, wear))
            out[f"off{i + 1}"] = through(f"taking it off, try {i + 1}", take_off)
        out["wearKept"] = through("wearing it again", lambda: r.wear(prop, wear))
        # short of memory far enough for textures to come down, then room again
        lowered = lambda: (r.topic("memory") or {}).get("lowered", 0)  # noqa: E731
        budget = r.cmd("render.budget")
        limit = (budget["budgetBytes"] - (budget["headroomBytes"] + 1100 * MB) / 0.9) / MB

        def wait_for(cond, timeout):
            end = time.monotonic() + timeout
            while time.monotonic() < end and not cond():
                time.sleep(0.05)

        def squeeze():
            r.params({"sceneBudgetMB": int(limit)})
            wait_for(lambda: lowered() > 0, 30)
            time.sleep(4)

        def room():
            r.params({"sceneBudgetMB": 0})
            wait_for(lambda: lowered() == 0, 90)

        out["squeeze"] = through("short of memory", squeeze)
        print(f"    {lowered()} textures lowered", flush=True)
        out["room"] = through("room again, textures going up", room)
        others = []
        out["figure"] = through("a second figure beside it", lambda: others.append(r.load(rel)))
        others += [r.load(rel), r.load(rel)]
        take_off()
        time.sleep(1)

        def together():
            for p in [prop, *others]:
                r.cmd("wear", {"prop": p, "rel": wear})
            r.wait_jobs()

        out["together"] = through("four of it at once", together)
    finally:
        stop.set()
        mover.join()
    # left to run: how soon the jobs end after a clear, which today lets them run to the end and drops the result
    for name, start_it in (("wear", lambda: r.cmd("wear", {"prop": r.load(rel), "rel": wear})), ("figure", lambda: r.cmd("load", {"rel": rel}))):
        start_it()
        time.sleep(0.2)
        start = time.monotonic()
        r.cmd("scene.clear")
        r.wait_jobs()
        out[f"clear {name}"] = time.monotonic() - start
        print(f"  a clear in the middle of a {name}: its work ended after {out[f'clear {name}']:.2f} s", flush=True)
    return out


def settle_report(r, prop):
    """Short of memory, what isn't being edited settles: what it holds, whether the still is the same one, and what
    the first pose after it costs. The budget falls by little enough that no texture need come down."""
    r.params({"dlssEnable": False, "ptMaxSamples": 64})

    def still(name):
        view = r.cmd("camera.get")
        r.cmd("camera.goto", {"position": [view["position"][0] + 0.01, *view["position"][1:]], "target": view["target"], "up": view["up"]})
        time.sleep(0.3)
        r.cmd("camera.goto", {"position": view["position"], "target": view["target"], "up": view["up"]})
        time.sleep(0.3)
        path = WORK / f"settle-{name}.hdr"
        r.capture(path)
        return fv.read_hdr(path)

    def differ(a, b):
        return float(((a - b) ** 2).mean() ** 0.5 / max(abs(a).mean(), 1e-6))

    # nothing has been posed: quiet once enough frames have gone by
    time.sleep(20)
    still("settling")
    before = still("before")
    control = differ(before, still("control"))
    print("live:")
    live = ledger_report(r)
    start = r.cmd("render.budget")
    r.params({"sceneBudgetMB": int((start["budgetBytes"] - (start["headroomBytes"] + 128 * MB) / 0.9) / MB)})
    end = time.monotonic() + 60
    while time.monotonic() < end and not (r.topic("memory") or {}).get("settled"):
        time.sleep(0.5)
    memory = r.topic("memory") or {}
    print(f"settled {memory.get('settled', 0)} meshes, {memory.get('lowered', 0)} textures lowered")
    r.params({"sceneBudgetMB": 0})
    time.sleep(10)  # its BVHs, compacted once there is room
    print("settled:")
    settled = ledger_report(r)
    after = still("after")
    difference = differ(before, after)
    print(f"the still: relative difference {difference:.5f}, between two stills before {control:.5f}")

    bones = (r.topic(f"pose/{prop}") or {}).get("bones", {}) or {}
    key = next((f"{bid}/{ak}" for bid, b in bones.items() if "head" in bid.lower() for ak in (b.get("axes") or {}) if ak.startswith("rotation")), None)
    woke = None
    if key:
        t0 = time.monotonic()
        r.cmd("pose.set", {"prop": prop, "values": {key: 15.0}})
        last = r.stats()["rendered"]
        while time.monotonic() - t0 < 20 and r.stats()["rendered"] < last + 3:
            time.sleep(0.01)
        woke = time.monotonic() - t0
        print(f"the first pose after it: {woke * 1000:.0f} ms to three frames")
        r.cmd("pose.set", {"prop": prop, "values": {key: 0.0}})
    time.sleep(2)
    print("woken:")
    return {"live": live, "settled": settled, "wokenLedger": ledger_report(r), "control": control, "difference": difference, "wakeSeconds": woke, "memory": memory}


def drag_report(r, prop, seconds=8.0):
    """The head turned back and forth on the real GPU, so what it wears is posed and refined each step: the GPU's
    timers on those frames, the frames a second, and what the ledger holds while it moves and after."""
    bones = (r.topic(f"pose/{prop}") or {}).get("bones", {}) or {}
    key = None
    for want in ("head", "neck"):
        for bid, b in bones.items():
            if want in bid.lower() or want in str(b.get("name", "")).lower():
                key = next((f"{bid}/{ak}" for ak in (b.get("axes") or {}) if ak.startswith("rotation")), None)
                if key:
                    break
        if key:
            break
    if not key:
        raise SystemExit("no head or neck bone to turn")

    moving = threading.Event()
    def turn():
        t0 = time.monotonic()
        while not moving.is_set():
            r.cmd("pose.set", {"prop": prop, "values": {key: 20.0 * math.sin(time.monotonic() - t0)}})
    before = r.stats()["rendered"]
    t0 = time.monotonic()
    driver = threading.Thread(target=turn)
    driver.start()
    time.sleep(1.0)
    timers = ["Frame", "GltfRenderer::onRender", "Morph or Skin", "AS update", "Path Trace (RTX)", "Path Trace (RQ)", "DLSS"]
    measured = r.measure_all(timers, frames=40, warmup=3, listed=r.timer_names())
    during = ledger_report(r)
    time.sleep(max(0.0, seconds - (time.monotonic() - t0)))
    moving.set()
    driver.join()
    rate = (r.stats()["rendered"] - before) / (time.monotonic() - t0)
    r.cmd("pose.set", {"prop": prop, "values": {key: 0.0}})
    print(f"turning {key}: {rate:.1f} frames a second; GPU timers, median ms:")
    medians = {name: m["median"] for name, m in measured.items() if isinstance(m, dict) and m.get("median") is not None}
    for name, ms in sorted(medians.items(), key=lambda kv: -kv[1])[:12]:
        print(f"  {name}: {ms:.2f}")
    return {"bone": key, "framesPerS": rate, "timers": measured, "during": during}


def set_size(r, w, h):
    r.get(f"/size?w={w}&h={h}")
    end = time.monotonic() + 20
    while time.monotonic() < end:
        s = r.stats()
        if s["width"] == w and s["height"] == h:
            break
        time.sleep(0.1)
    time.sleep(2.5)  # what the resize let go of is back by now


def frame_report(session, scene):
    """A session of its own per mode, growing only: what a mode left behind, or a block the allocator kept, would
    otherwise read as this mode's."""
    report = {}
    sizes = ((1920, 1080), (3840, 2160))
    pixels = sizes[1][0] * sizes[1][1] - sizes[0][0] * sizes[0][1]
    print("what a pixel of the frame costs, from the driver's usage at 1080p and 4K:")
    for name, mode, values in (("rtx dlss", "rtx", {"dlssEnable": True}), ("rtx", "rtx", {"dlssEnable": False}), ("raster", "raster", {"dlssEnable": False})):
        with session() as r:
            scene(r, wear=False)
            r.params(values)
            r.cmd("render.mode", {"mode": mode} | ({"skin": SKIN} if mode == "rtx" else {}))
            time.sleep(3)
            usage = []
            for w, h in sizes:
                set_size(r, w, h)
                usage.append(r.cmd("render.budget")["usageBytes"])
        per_pixel = (usage[1] - usage[0]) / pixels
        report[name] = {"usage1080p": usage[0], "usage4K": usage[1], "bytesPerPixel": per_pixel}
        print(f"  {name:10} {per_pixel:6.0f} B/px   ({usage[0] / MB:.0f} MB at 1080p, {usage[1] / MB:.0f} MB at 4K)", flush=True)
    return report


def moving_frames(r, seconds):
    """Frame times while the view moves, so that it never settles into a finished still: (median, worst) ms."""
    view = r.cmd("camera.get")
    start = r.get("/frametimes")
    since = json.loads(start)["next"]
    end = time.monotonic() + seconds
    step = 0
    while time.monotonic() < end:
        step += 1
        nudge = 0.002 * (1 if step % 2 else -1)
        r.cmd("camera.goto", {"position": [view["position"][0] + nudge, *view["position"][1:]], "target": view["target"], "up": view["up"]})
        time.sleep(0.1)
    r.cmd("camera.goto", {"position": view["position"], "target": view["target"], "up": view["up"]})
    answer = json.loads(r.get(f"/frametimes?since={since}"))
    times = sorted(answer.get("interval") or [0])
    gpu = sorted(answer.get("gpu") or [0])
    return times[len(times) // 2], times[-1], len(times), gpu[len(gpu) // 2]


def spill_report(session, rel, wear, app_skin=SKIN):
    """The same figure and hair on a card with room, then on one that is full when the hair comes, whose buffers
    and BLASes then land in system memory: what rays pay to read them over the bus."""
    report = {}

    def measure(r, name):
        median, worst, frames, gpu = moving_frames(r, 5)
        led = r.cmd("render.ledger")
        report[name] = {"medianMs": median, "worstMs": worst, "frames": frames, "gpuMs": gpu, "spilled": led["spilled"], "scene": led["total"]["total"]}
        print(f"  {name:24} GPU {gpu:7.1f} ms, frame {median:7.1f} ms (worst {worst:7.1f}), scene {led['total']['total'] / MB:6.0f} MB, of it in system memory {led['spilled'] / MB:6.0f} MB", flush=True)

    def view(r, prop):
        r.cmd("render.mode", {"mode": "rtx", "skin": app_skin})
        r.params({"dlssEnable": True})
        r.cmd("camera.goto", {"position": [0, 1.6, 0.9], "target": [0, 1.55, 0], "up": [0, 1, 0]})  # a head and its hair, close
        time.sleep(3)

    print("the scene's own data in system memory, the view on the hair:")
    with session() as r:
        prop = r.load(rel)
        r.wear(prop, wear)
        view(r, prop)
        measure(r, "the card has room")
    with session() as r:
        prop = r.load(rel)
        view(r, prop)
        b = r.cmd("render.budget")
        fill = int((b["budgetBytes"] - b["usageBytes"]) / MB + 1024)
        r.params({"memoryFillMB": fill})
        time.sleep(4)
        r.wear(prop, wear)
        time.sleep(4)
        measure(r, "the card is full")
        r.params({"memoryFillMB": 0})
        # room again: what spilled comes back by itself (Residency::bringBack), a piece at a time
        end = time.monotonic() + 120
        while time.monotonic() < end and r.cmd("render.ledger")["spilled"] > 64 * MB:
            time.sleep(2)
        report["cameBackAfterS"] = 120 - (end - time.monotonic())
        print(f"  room again: {r.cmd('render.ledger')['spilled'] / MB:.0f} MB in system memory after {report['cameBackAfterS']:.0f} s")
        measure(r, "room again")
    return report


def limit_report(r, step, over, write):
    rows = []
    r.params({"memoryFillWriteMB": write})
    base, _, _, _ = moving_frames(r, 3)
    print(f"the limit, {step} MB at a time; a moving view runs at {base:.1f} ms a frame with no fill:")
    print(f"  {'fill MB':>8} {'usage MB':>9} {'budget MB':>10} {'past MB':>8} {'median ms':>10} {'worst ms':>9} {'frames':>7}")
    fill = 0
    try:
        while True:
            fill += step
            r.params({"memoryFillMB": fill})
            time.sleep(1.5)
            median, worst, frames, _ = moving_frames(r, 2.5)
            b = r.cmd("render.budget")
            rows.append({"fillMB": fill, "usageMB": b["usageBytes"] / MB, "budgetMB": b["budgetBytes"] / MB, "medianMs": median, "worstMs": worst, "frames": frames})
            past = (b["usageBytes"] - b["budgetBytes"]) / MB
            print(f"  {fill:8} {b['usageBytes'] / MB:9.0f} {b['budgetBytes'] / MB:10.0f} {past:8.0f} {median:10.1f} {worst:9.1f} {frames:7}", flush=True)
            if re.search(r"\[memory fill\] block \d+: result -\d+", (WORK / "native.log").read_text(encoding="utf-8", errors="replace")):
                print("  an allocation failed: the fill stopped there")
                break
            if past > over * 1024:
                print(f"  {over} GB past the budget: far enough")
                break
            if median > max(base * 5, 500):
                print(f"  frames crawl at {median:.0f} ms against {base:.1f}: stopping")
                break
    finally:
        r.params({"memoryFillMB": 0})
    time.sleep(4)
    median, worst, _, _ = moving_frames(r, 3)
    b = r.cmd("render.budget")
    print(f"  given back: usage {b['usageBytes'] / MB:.0f} MB, {median:.1f} ms a frame (worst {worst:.1f})")
    return {"baseMs": base, "rows": rows, "afterMs": median, "afterUsageMB": b["usageBytes"] / MB}


if __name__ == "__main__":
    sys.exit(main())
