"""A short video of a scene file's clip playing, headless: the renderer opens the file as the app does
(scripts/render-scene.py's open_scene), its saved free view and lighting, RTX as the app enters it, the
figure's clip from the file looped and playing, dForce as the file has it (Live on the GPU), and the
viewport's stream recorded to an MP4 at the pace it came, plus stills to look at.

    python -I scripts/record-scene.py samples/10TEST.fvscene output/rec [--seconds 10] [--light 2] [--size 1280x720] [--name x]

Writes <name>.mp4 (30 frames a second, each the latest streamed frame by then, so the clip plays at its own
speed) and four stills. --light: FV_DFORCE_LIGHT, the light copy of the cloth with faces that wide (cm).
Uses the GPU for as long as it records: run it with the GPU idle, not under the user's game.
"""
import argparse
import collections
import importlib.util
import json
import os
import sys
import time
from pathlib import Path

import cv2
import numpy as np

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "scripts"))
import fv  # noqa: E402

spec = importlib.util.spec_from_file_location("render_scene", REPO / "scripts" / "render-scene.py")
rs = importlib.util.module_from_spec(spec)
spec.loader.exec_module(rs)
pb = rs.pb

ap = argparse.ArgumentParser()
ap.add_argument("scene", type=Path)
ap.add_argument("out", type=Path)
ap.add_argument("--seconds", type=float, default=10)
ap.add_argument("--light", type=float, default=0)
ap.add_argument("--size", default="1280x720")
ap.add_argument("--name", default="")
args = ap.parse_args()
name = args.name or (f"light{args.light:g}" if args.light else "full")
args.out.mkdir(parents=True, exist_ok=True)
size = tuple(int(v) for v in args.size.lower().split("x"))
if args.light:
    os.environ["FV_DFORCE_LIGHT"] = str(args.light)
else:
    os.environ.pop("FV_DFORCE_LIGHT", None)
os.environ.pop("FV_PHYSICS_GPU_DEBUG", None)

scene = json.loads(args.scene.read_text(encoding="utf-8"))
settings = json.loads(pb.SETTINGS.read_text(encoding="utf-8")) if pb.SETTINGS.exists() else {}
settings.update({k: v for k, v in (scene.get("render") or {}).items() if k.startswith("rtx")})
pb.SETTINGS_LOADED.update(settings)
raster = scene.get("raster") or {}
log = args.out / f"{name}-logs"

with fv.Session(size=size, roots=[str(pb.ASSETS / "daz"), settings.get("dazLibraryRoot") or str(pb.ASSETS)],
                settings={"maxTextureSize": settings.get("maxTextureSize", 4096), "subdivision": scene.get("subdivision", 0)},
                stream=True, logs=log, copy_name="vk_gltf_renderer_rec.exe") as r:
    t0 = time.perf_counter()
    r.cmd("lighting.set", pb.lighting_patch(scene["lighting"], raster))
    ids = rs.open_scene(r, scene)
    print(f"scene open in {time.perf_counter() - t0:.1f} s", flush=True)
    free = (scene.get("view") or {}).get("free")
    if free:
        r.cmd("view.use", {"camera": None})
        lens = free.get("lens") or {}
        r.cmd("camera.set", {k: lens[k] for k in ("focalLength", "dof", "fStop", "focusMode", "focusDistance", "blades", "bladeRotation") if k in lens})
        r.cmd("camera.goto", {"position": free["position"], "target": free["target"], "up": free.get("up", [0, 1, 0]), "focalLength": lens.get("focalLength", 35)})
    pb.enter_rtx(r, settings, raster)
    # the figure's clip, looped and playing
    for p in scene["props"]:
        anim = (p.get("figure") or {}).get("animation")
        if anim and anim.get("rel"):
            fid = ids[p["id"]]
            r.wait_job(r.cmd("load", {"rel": anim["rel"], "prop": fid, "as": "animation"})["job"], timeout=300)
            r.wait_jobs()
            r.cmd("anim.loop", {"loop": True})
            r.cmd("anim.play", {})
            dforce = fid
            break
    else:
        raise SystemExit("the scene has no clip")
    # Live's first settle in, then a little more of the clip
    t1 = time.perf_counter()
    seen_busy = False
    while time.perf_counter() < t1 + 120:
        d = r.topic(f"dforce/{dforce}") or {}
        seen_busy = seen_busy or bool(d.get("busy"))
        if seen_busy and not d.get("busy") and d.get("draped", 0) > 0:
            break
        time.sleep(0.05)
    print(f"dforce: {r.topic(f'dforce/{dforce}')} after {time.perf_counter() - t1:.1f} s", flush=True)
    time.sleep(3.0)
    # the stream's frames over the window, at the pace they came
    with r.stream_lock:
        r.recent = collections.deque(maxlen=100000)
    ts = time.perf_counter()
    time.sleep(args.seconds)
    with r.stream_lock:
        frames = [f for f in r.recent if f[0] >= ts]
    print(f"{len(frames)} frames in {args.seconds} s; animation {r.topic('animation')}", flush=True)

if not frames:
    raise SystemExit("no frames")
fps = 30
first = cv2.imdecode(np.frombuffer(frames[0][1], np.uint8), cv2.IMREAD_COLOR)
h, w = first.shape[:2]
video = args.out / f"{name}.mp4"
vw = cv2.VideoWriter(str(video), cv2.VideoWriter_fourcc(*"mp4v"), fps, (w, h))
# at 30 a second, each tick the latest frame that had come by then: the clip at its own speed
k, last = 0, first
for i in range(int(args.seconds * fps)):
    t = ts + i / fps
    while k < len(frames) and frames[k][0] <= t:
        last = cv2.imdecode(np.frombuffer(frames[k][1], np.uint8), cv2.IMREAD_COLOR)
        k += 1
    vw.write(last)
vw.release()
for at in (0.1, 0.35, 0.6, 0.85):
    f = frames[min(len(frames) - 1, int(at * len(frames)))]
    cv2.imwrite(str(args.out / f"{name}-{int(at * 100):02d}.png"), cv2.imdecode(np.frombuffer(f[1], np.uint8), cv2.IMREAD_COLOR))
gaps = sorted((b[0] - a[0]) * 1000 for a, b in zip(frames, frames[1:]))
print(json.dumps({"video": str(video), "frames": len(frames), "fps": round(len(frames) / args.seconds, 1),
                  "medianGapMs": round(gaps[len(gaps) // 2], 1) if gaps else None}), flush=True)
