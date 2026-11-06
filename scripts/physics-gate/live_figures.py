"""Live cloth with more than one dressed figure (after physics-plan step 15): 10TEST's figure (HID Kelly in the Charming
Witch outfit, Live on the GPU) walking, and copies of her added one at a time beside her. The app plays one clip at a time,
so the copies either stand (as the app has them today) or sway, a pose sent over the protocol about 25 times a second (hip
turn and thighs swinging, as a walk's), so their cloth steps too. A wide camera sees all three throughout, the same in
every window. Then all three as light cloth, and with cloth off. Each window's frames, the renderer's GPU frame, cloth
steps a second per moving figure and the step's parts go to <out dir>/result.json as they come.

  python -I scripts/physics-gate/live_figures.py <out dir> [seconds]

Run it on an idle GPU (see the memory note on GPU timing). About 3 minutes. It found two figures' cloth submitting to the
one compute queue at once, which lost the device (fixed: fv_physics_gpu.cpp's submitAndWait).
"""
import collections, importlib.util, json, math, os, re, sys, threading, time
from pathlib import Path

REPO = Path(r"F:\Games\Projects\3d")
sys.path.insert(0, str(REPO / "scripts"))
import fv  # noqa
spec = importlib.util.spec_from_file_location("render_scene", REPO / "scripts" / "render-scene.py")
rs = importlib.util.module_from_spec(spec); spec.loader.exec_module(rs)
pb = rs.pb
os.environ.pop("FV_DFORCE_LIGHT", None)
os.environ["FV_PHYSICS_GPU_DEBUG"] = "544"  # 32 GPU timestamps of a step, as the 10TEST runs had; 512 stops a simulation after a frame over 250 ms
out = Path(sys.argv[1]); out.mkdir(parents=True, exist_ok=True)
secs = float(sys.argv[2]) if len(sys.argv) > 2 else 6
scene = json.loads((REPO / "samples" / "10TEST.fvscene").read_text(encoding="utf-8"))
settings = json.loads(pb.SETTINGS.read_text(encoding="utf-8")) if pb.SETTINGS.exists() else {}
settings.update({k: v for k, v in (scene.get("render") or {}).items() if k.startswith("rtx")})
pb.SETTINGS_LOADED.update(settings)
raster = scene.get("raster") or {}
log = out / "logs"
ACCUM = re.compile(r"\[fv-time\] (.+?): (\d+) calls, ([\d.]+) ms mean, ([\d.]+) max")
DRAG = re.compile(r"\[fv-time\] drag frames: (\d+), loop ([\d.]+) ms mean, ([\d.]+) max; host update ([\d.]+) ms mean, ([\d.]+) max \((.*)\); recording ([\d.]+) ms mean")
KEEP = ("dforce: live, the step", "dforceGpu: a frame on the GPU", "dforceGpu: a frame's wait on the GPU",
        "dforceGpu: a frame's collision passes on the GPU", "dforce: the drapes' deltas", "dforce: a light drape kept out of the body",
        "dforce: live, a drape's morph")


def log_lines():
    try:
        return (log / "native.log").read_text(encoding="utf-8", errors="replace").splitlines()
    except OSError:
        return []


def summed(lines):
    acc = {}; frames = 0; host = 0.0; loop = 0.0
    for l in lines:
        m = DRAG.search(l)
        if m:
            n = int(m.group(1)); frames += n; loop += n * float(m.group(2)); host += n * float(m.group(4)); continue
        m = ACCUM.search(l)
        if m:
            a = acc.setdefault(m.group(1), [0, 0.0, 0.0]); n = int(m.group(2)); a[0] += n; a[1] += n * float(m.group(3)); a[2] = max(a[2], float(m.group(4)))
    res = {k: {"calls": a[0], "mean": round(a[1] / max(1, a[0]), 2), "max": round(a[2], 1)} for k, a in sorted(acc.items()) if k in KEEP}
    if frames:
        res["drag"] = {"frames": frames, "loop": round(loop / frames, 1), "host": round(host / frames, 1)}
    return res


def ft(r, since=0):
    try:
        return json.loads(r.get(f"/frametimes?since={since}"))
    except Exception:
        return {"next": 0, "interval": [], "gpu": []}


def q(v, p):
    return round(v[int(p * (len(v) - 1))], 2) if v else None


class Sway:
    """Each figure given swings a walk's way, a pose.set as often as the host takes one, until stopped."""

    def __init__(self, r, props):
        self.r, self.props, self.stop, self.threads, self.sent = r, props, threading.Event(), [], 0

    def run(self, prop, phase):
        t0 = time.perf_counter(); gid = f"sway-{prop}"
        while not self.stop.is_set():
            t = time.perf_counter() - t0
            s = math.sin(2 * math.pi * 0.9 * t + phase)
            v = {"hip/rotation/y": round(12 * math.sin(2 * math.pi * 0.45 * t + phase), 3),
                 "lThighBend/rotation/x": round(-22 * s, 3), "rThighBend/rotation/x": round(22 * s, 3),
                 "lShin/rotation/x": round(max(0, 30 * s), 3), "rShin/rotation/x": round(max(0, -30 * s), 3)}
            self.r.cmd("pose.set", {"prop": prop, "values": v, "gesture": {"id": gid}})
            self.sent += 1
            time.sleep(1 / 40)
        self.r.cmd("pose.set", {"prop": prop, "values": {}, "gesture": {"id": gid, "end": True}})

    def __enter__(self):
        for i, p in enumerate(self.props):
            th = threading.Thread(target=self.run, args=(p, 1.7 * (i + 1)), daemon=True); th.start(); self.threads.append(th)
        time.sleep(1.5)  # the cloth under way before the window opens
        return self

    def __exit__(self, *a):
        self.stop.set()
        for th in self.threads:
            th.join(5)


def window(r, name, figures, moving):
    n0 = len(log_lines()); f0 = ft(r).get("next", 0)
    with r.stream_lock:
        r.recent = collections.deque(maxlen=100000)
    t0 = time.perf_counter(); time.sleep(secs)
    frames = r.frames_since(t0)
    f = ft(r, f0); g = sorted(f.get("gpu", []))
    time.sleep(1.2)
    new = log_lines()[n0:]
    t = [x[0] for x in frames]; d = sorted((b - a) * 1000 for a, b in zip(t, t[1:]))
    c = summed(new)
    steps = c.get("dforce: live, the step", {}).get("calls", 0)
    res = {"name": name, "figures": figures, "movingCloth": moving, "fps": round((len(t) - 1) / (t[-1] - t[0]), 1) if len(t) > 1 else 0,
           "gapMedian": q(d, .5), "gapP99": q(d, .99), "rendererGpuMedian": q(g, .5),
           "stepsPerSecondEach": round(steps / secs / max(1, moving), 1), "counted": c,
           "longFrames": [l for l in new if "a frame took" in l][:3], "memory": {k: (r.topic("memory") or {}).get(k) for k in ("usedBytes", "budgetBytes", "spilledBytes", "lowered")}}
    print(json.dumps(res), flush=True)
    results.append(res); json.dump(results, open(out / "result.json", "w"), indent=1)
    if res["longFrames"]:
        raise SystemExit("a GPU frame over 250 ms: stopped")
    return res


def settled(r, prop, timeout=180):
    t = time.perf_counter(); seen = False
    while time.perf_counter() < t + timeout:
        d = r.topic(f"dforce/{prop}") or {}
        seen = seen or bool(d.get("busy"))
        # a settle over before this looked: draped and idle for a while
        if (seen or time.perf_counter() > t + 5) and not d.get("busy") and d.get("draped", 0) > 0:
            return round(time.perf_counter() - t, 1)
        time.sleep(0.05)


def add_copy(r, p, x, z):
    q2 = json.loads(json.dumps(p)); q2["transform"]["t"] = [x, 0, z]
    f = q2["figure"]; f.pop("animation", None)
    place = {"name": f"{p['name']} {x:+.1f}", "visible": True, **rs.standing(q2)}
    prefetch = sorted({w["rel"] for w in f.get("worn", [])})
    a = r.cmd("prop.add", {"rel": p["source"]["rel"], "place": place, "prefetch": prefetch})
    pid = a["prop"] if a.get("prop") else r.wait_job(a["job"], timeout=600)["prop"]
    t = time.perf_counter()
    res = r.cmd("scene.restore", rs.restore_args(pid, f))
    if isinstance(res, dict) and res.get("job") is not None:
        r.wait_job(res["job"], timeout=900)
    r.wait_jobs(900)
    s = settled(r, pid)
    print(f"added {pid}: loaded {time.perf_counter() - t:.1f} s, first live settle {s} s", flush=True)
    return pid


results = []
with fv.Session(size=(1280, 720), roots=[str(pb.ASSETS / "daz"), settings.get("dazLibraryRoot") or str(pb.ASSETS)],
                settings={"maxTextureSize": settings.get("maxTextureSize", 4096), "subdivision": scene.get("subdivision", 0)},
                stream=True, logs=log, copy_name="vk_gltf_renderer_mf.exe") as r:
    r.cmd("lighting.set", pb.lighting_patch(scene["lighting"], raster))
    ids = rs.open_scene(r, scene)
    r.cmd("view.use", {"camera": None})
    r.cmd("camera.goto", {"position": [0.3, 1.25, 5.2], "target": [0.3, 0.9, -0.3], "up": [0, 1, 0], "focalLength": 35})
    pb.enter_rtx(r, settings, raster)
    p1 = scene["props"][0]; walker = ids[p1["id"]]
    r.wait_job(r.cmd("load", {"rel": p1["figure"]["animation"]["rel"], "prop": walker, "as": "animation"})["job"], timeout=300); r.wait_jobs()
    r.cmd("anim.loop", {"loop": True}); r.cmd("anim.play", {})
    print("walker's live settle", settled(r, walker), flush=True); time.sleep(3)
    window(r, "1 walking", 1, 1)

    copies = []
    for x in (1.2, -1.0):
        copies.append(add_copy(r, p1, x, -0.6))
        time.sleep(7)  # the copy's cloth comes to rest and stops stepping
        window(r, f"1 walking + {len(copies)} standing", 1 + len(copies), 1)
        with Sway(r, copies) as sw:
            window(r, f"1 walking + {len(copies)} swaying", 1 + len(copies), 1 + len(copies))
        print("sway commands", sw.sent, flush=True)
        time.sleep(4)

    everyone = [walker] + copies
    for pid in everyone:
        r.cmd("dforce.light", {"prop": pid, "on": True})
    for pid in everyone:
        print("light settle", pid, settled(r, pid), flush=True)
    time.sleep(3)
    with Sway(r, copies):
        window(r, "light: 1 walking + 2 swaying", 3, 3)

    for pid in everyone:
        r.cmd("dforce.enable", {"prop": pid, "on": False})
    time.sleep(3)
    with Sway(r, copies):
        window(r, "cloth off: 1 walking + 2 swaying", 3, 0)
    r.cmd("dforce.enable", {"prop": walker, "on": True}); r.cmd("dforce.light", {"prop": walker, "on": False})
    print("walker alone again", settled(r, walker), flush=True); time.sleep(3)
    for pid in copies:
        r.cmd("prop.set", {"prop": pid, "visible": False})
    time.sleep(3)
    window(r, "1 walking, the copies hidden", 1, 1)
json.dump(results, open(out / "result.json", "w"), indent=1)
