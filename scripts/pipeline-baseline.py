"""Phase 0 of docs/pipeline-roadmap.md: the rendering pipeline's numbers on one dressed figure.

Starts the renderer headless (a copy of the built exe, so a parallel build can still link the real
one) and the app's texture server without the app (src-tauri/examples/texserve.rs, same cache and
keys), builds the scene of samples/nativeTest.fvscene with the host's commands (Mirel, the Genesis 9
add-ons, an outfit and hair), sets the lighting, camera and RTX parameters the app would, and
measures each view: frame rate and encode time while orbiting, the renderer's GPU timers (through
its MCP timing tools), input-to-frame latency at the stream socket, idle CPU, a dial drag, a bone
drag, and how long an RTX still takes to converge. Results go to output/baseline/<time>/:
results.json, summary.md, native.log, texserve.log and a few frames.

  python -I scripts/pipeline-baseline.py [--size 3840x2160] [--skip-raster] [--skip-rtx]

Needs: the renderer built (pnpm renderer:build) and the example built
(cargo build --release --example texserve, in src-tauri). Python 3.10, psutil.
Nothing here touches the app's settings; the user's Render settings are read from settings.json.
The pipeline cache lives in output/baseline/cache: the first run after a renderer build pays the
RTX pipeline creation once, which the run records as firstStillSwitch.
"""

import argparse
import collections
import http.client
import json
import math
import os
import secrets
import shutil
import socket
import statistics
import subprocess
import sys
import threading
import time
import urllib.request
from io import BytesIO
from pathlib import Path

import numpy as np
import psutil
from PIL import Image

REPO = Path(__file__).resolve().parents[1]
BIN = REPO / "native" / "vk_gltf_renderer" / "_bin" / "Release"
EXE = BIN / "vk_gltf_renderer.exe"
EXE_COPY = BIN / "vk_gltf_renderer_baseline.exe"
TEXSERVE = REPO / "src-tauri" / "target" / "release" / "examples" / "texserve.exe"
ASSETS = REPO / "assets"
SCENE = REPO / "samples" / "nativeTest.fvscene"
SETTINGS = Path(os.path.expandvars(r"%APPDATA%\io.github.jribakau.figureviewer\settings.json"))

# rtx.ts: the constants and the parameter sets the app sends
REFINE_DELAY_S = 0.4
OPTIONAL = {"ptVolumeDiffuseExit": True, "ptCameraMedium": False}  # rtx.ts OPTIONAL
# the moving view's timers: the OptiX denoiser is listed once enabled but runs only in a still. Each
# list is read on the same frames (measure_all); one that does not run in them costs nothing
PT_TIMERS = ["Frame", "GltfRenderer::onRender", "Path Trace (RTX)", "Path Trace (RQ)", "DLSS", "GltfRenderer::tonemap",
             "Update animation", "SyncTopLevelAS", "Snapshot prev positions", "GltfRenderer::updateSceneChanges"]
RASTER_TIMERS = ["Frame", "GltfRenderer::onRender", "Raster", "Raster Prepass", "Raster Occlusion", "Raster Scene", "Render Opaque Only", "Render Blend Only", "Shadow Map", "Update animation", "SyncTopLevelAS", "GltfRenderer::tonemap", "Sorting blend nodes"]
# --drags: the timers of a deforming frame (renderer.cpp's frame sections); the previous-position
# snapshot runs under DLSS only, so it is measured in RTX alone
# "TLAS build" is every per-frame TLAS sync (inside "SyncTopLevelAS", "AS update" or "GPU transform + TLAS
# update", the last being where a prop drag's transforms land)
RASTER_DRAG_TIMERS = ["Frame", "GltfRenderer::onRender", "Live vertex edits", "Live edit reconcile", "Morph or Skin", "AS update", "SyncTopLevelAS",
                      "TLAS build", "GPU transform + TLAS update"]
RTX_DRAG_TIMERS = ["Frame", "GltfRenderer::onRender", "Live vertex edits", "Live edit reconcile", "Morph or Skin", "AS update", "Snapshot prev positions",
                   "TLAS build", "GPU transform + TLAS update"]
# the model prop the --drags step drags across the floor beside the figure
DRAG_PROP = REPO / "samples" / "khronos" / "SheenChair.glb"


def log(*a):
    print(time.strftime("%H:%M:%S"), *a, flush=True)


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


# rtx.ts (2026-10-24): the renderer hands off from DLSS to OptiX itself (DenoiserHandoff). DLSS renders frame 0
# (every frame while the camera moves), the accumulation takes over from frame 1 with OptiX on its schedule, and
# the shown image blends from DLSS's over dlssHandoffSpp samples. The still starts the frame after the camera
# stops; the thin skin preview goes with the DLSS frames (scatterAsThin 2) and the stream's quality with the
# still, in the renderer. The app sends everything once; its own modes (refine with DLSS, accumulate without the
# denoiser) send a still 0.4 s after the view stops.
HANDOFF_SPP = 32
# --param: renderer parameters for an experiment, sent with every interactive() so a re-send cannot undo them
EXTRA_PARAMS = {}


def hands_off(s):
    return s.get("rtxRefine", True) and s.get("rtxRefineMode", "accumulate") != "dlss" and s.get("rtxDenoise", True)


def interactive(raster):  # rtx.ts rendering() less quality(); the raster argument is kept for the call sites
    s = SETTINGS_LOADED
    return {"dlssEnable": True, "ptSamples": 1, "scatterAsThin": 2, "optixEnable": hands_off(s), "oidnEnable": False,
            "optixAutoDenoiseEnabled": True, "optixAutoDenoiseSpp": 2, "optixBlendMax": s.get("rtxDenoiseBlend", 0.2),
            "ptAdaptiveSampling": True, "dlssHandoffSpp": HANDOFF_SPP, "dlssHandoffDelayMs": int(REFINE_DELAY_S * 1000),
            "streamQuality": 92, "streamFullChroma": False, **EXTRA_PARAMS}


def refining(s, raster):  # rtx.ts refining(): empty when the renderer hands off
    if hands_off(s):
        return {}
    if s.get("rtxRefineMode") == "dlss":
        return {"scatterAsThin": 0}
    return {"dlssEnable": False, "scatterAsThin": 0}


SETTINGS_LOADED = {}


def quality(s):
    return {"ptMaxDepth": s.get("rtxMaxBounces", 8), "ptMaxSamples": s.get("rtxMaxFrames", 500),
            "dlssInputSize": s.get("rtxDlssInput", 1), "dlssPreset": s.get("rtxDlssPreset", 0)}


def enter_rtx(r, settings, raster):
    """RTX as the app enters it (rtx.ts rendering()): the mode, the Render tab's quality and the moving
    view's parameters, then the optional ones a build may lack."""
    r.cmd("render.mode", {"mode": "rtx", "skin": settings.get("rtxSkinMode", "volume")})
    r.params({**quality(settings), **interactive(raster)})
    for k, v in OPTIONAL.items():
        try:
            r.params({k: v})
        except Exception as e:
            log("optional parameter", k, e)


def lighting_patch(L, R):
    # lighting.ts lightingPatch, for a scene without an HDR file
    source = "studio" if L.get("envSource") == "hdr" and not L.get("hdri") else L.get("envSource", "studio")
    return {
        "env": {"source": source, "intensity": L["envIntensity"], "rotation": L["envRotation"], "background": L["background"],
                "blur": L["backgroundBlur"], "color": L["backgroundColor"], "plainColor": L["plainColor"]},
        "sun": {"enabled": L["sunEnabled"], "intensity": L["sunIntensity"], "azimuth": L["sunAzimuth"], "elevation": L["sunElevation"],
                "color": L["sunColor"], "softness": L["sunShadowSoftness"], "shadows": R["shadows"]},
        "shadow": {"size": R["shadowSize"], "contactHardening": R["contactHardening"]},
        "ground": {"mode": R["ground"]},
        "tonemap": {"method": R["toneMap"], "exposure": R["exposure"]},
    }


def merge_patch(target, patch):
    if not isinstance(patch, dict):
        return patch
    if not isinstance(target, dict):
        target = {}
    for k, v in patch.items():
        if v is None:
            target.pop(k, None)
        else:
            target[k] = merge_patch(target.get(k), v)
    return target


class Renderer:
    """The host's protocol: /cmd, /input, /stats, /events, the /stream socket, and the MCP timing tools."""

    def __init__(self, port, token, mcp_port):
        self.base = f"http://127.0.0.1:{port}"
        self.port, self.token, self.mcp_port = port, token, mcp_port
        self.topics = {}
        self.cv = threading.Condition()
        self.frames = []  # (arrival perf_counter, jpeg size)
        self.recent = collections.deque(maxlen=64)  # (arrival, jpeg bytes) of the latest frames
        self.last_jpeg = None
        self.stream_lock = threading.Lock()
        self.running = True
        self.mcp_session = None
        self.mcp_id = 0
        self.mcp_lock = threading.Lock()

    def url(self, path):
        sep = "&" if "?" in path else "?"
        return f"{self.base}{path}{sep}t={self.token}"

    def post(self, path, body, timeout=600):
        req = urllib.request.Request(self.url(path), data=json.dumps(body).encode(), headers={"Content-Type": "application/json"}, method="POST")
        with urllib.request.urlopen(req, timeout=timeout) as r:
            data = r.read()
            return json.loads(data) if data else None

    def get(self, path, timeout=10):
        with urllib.request.urlopen(self.url(path), timeout=timeout) as r:
            return r.read()

    def cmd(self, name, args=None, timeout=600):
        a = self.post("/cmd", {"cmd": name, "args": args or {}}, timeout)
        if not a.get("ok"):
            raise RuntimeError(f"{name}: {a.get('error')}")
        return a.get("result")

    def params(self, values):
        if not values:  # a mode the renderer runs on its own has nothing to send
            return None
        return self.cmd("params.set", {"values": values})

    def input(self, events):
        self.post("/input", events)

    def stats(self):
        return json.loads(self.get("/stats"))

    def refining_status(self):
        return bool(self.cmd("render.status").get("refining"))

    # --- topics
    def events_loop(self):
        while self.running:
            try:
                with urllib.request.urlopen(self.url("/events"), timeout=3600) as r:
                    for raw in r:
                        if not self.running:
                            return
                        line = raw.decode("utf-8", "replace").rstrip("\r\n")
                        if not line.startswith("data: "):
                            continue
                        e = json.loads(line[6:])
                        with self.cv:
                            kind, topic = e["kind"], e["topic"]
                            if kind == "reset":
                                self.topics = {}
                            elif kind == "snapshot":
                                self.topics[topic] = e["data"]
                            elif kind == "patch":
                                self.topics[topic] = merge_patch(self.topics.get(topic), e["data"])
                            elif kind == "drop":
                                self.topics.pop(topic, None)
                            self.cv.notify_all()
            except Exception:
                time.sleep(0.2)

    def topic(self, name):
        with self.cv:
            return self.topics.get(name)

    def wait_job(self, key, timeout=300):
        key = str(key)  # the command answers a number; the jobs topic keys it as a string
        end = time.time() + timeout
        with self.cv:
            while time.time() < end:
                job = (self.topics.get("jobs") or {}).get(key)
                if job and job.get("state") == "done":
                    return job
                if job and job.get("state") == "failed":
                    raise RuntimeError(f"job {key} failed: {job.get('error')}")
                self.cv.wait(1.0)
        raise TimeoutError(f"job {key}")

    def jobs_busy(self):
        with self.cv:
            return [k for k, j in (self.topics.get("jobs") or {}).items() if j and j.get("state") not in ("done", "failed")]

    def wait_jobs(self, timeout=300):
        end = time.time() + timeout
        while time.time() < end:
            if not self.jobs_busy():
                return True
            time.sleep(0.2)
        return False

    # --- the MJPEG stream, as one client (the app's viewport)
    def stream_loop(self):
        while self.running:
            try:
                conn = http.client.HTTPConnection("127.0.0.1", self.port, timeout=3600)
                conn.request("GET", f"/stream?t={self.token}")
                r = conn.getresponse()  # chunked: HTTPResponse's readline/read decode the chunks
                while self.running:
                    line = r.readline()
                    if not line:
                        break
                    if not line.startswith(b"--frame"):
                        continue
                    length = 0
                    while True:
                        h = r.readline()
                        if h in (b"\r\n", b"\n", b""):
                            break
                        k, _, v = h.decode().partition(":")
                        if k.strip().lower() == "content-length":
                            length = int(v.strip())
                    data = r.read(length)
                    # the frame's bytes are all here: what a browser that honours Content-Length could show now
                    t = time.perf_counter()
                    with self.stream_lock:
                        self.frames.append((t, len(data)))
                        self.recent.append((t, data))
                        self.last_jpeg = data
            except Exception:
                time.sleep(0.2)

    def frames_since(self, t0):
        with self.stream_lock:
            return [f for f in self.frames if f[0] >= t0]

    def last_frame_time(self):
        with self.stream_lock:
            return self.frames[-1][0] if self.frames else 0.0

    def wait_quiet(self, quiet_s, timeout):
        """Until no frame has arrived for quiet_s. Returns the time of the last frame, or None on timeout."""
        end = time.perf_counter() + timeout
        while time.perf_counter() < end:
            last = self.last_frame_time()
            if time.perf_counter() - last >= quiet_s:
                return last
            time.sleep(0.05)
        return None

    def wait_frame_after(self, t0, timeout):
        end = time.perf_counter() + timeout
        while time.perf_counter() < end:
            f = self.frames_since(t0)
            if f:
                return f[0][0]
            time.sleep(0.001)
        return None

    def wait_new_image_after(self, t0, reference, timeout):
        """The arrival of the first frame after t0 whose picture differs from `reference` (JPEG bytes):
        a re-encode of the image already shown (a quality change, the full-chroma re-send) does not count."""
        ref = pooled(reference) if reference else None
        end = time.perf_counter() + timeout
        seen = 0
        while time.perf_counter() < end:
            with self.stream_lock:
                frames = [f for f in self.recent if f[0] >= t0][seen:]
            for t, data in frames:
                seen += 1
                if ref is None or float(np.abs(pooled(data) - ref).mean()) > 0.3:  # a re-encode differs by ~0.03, another view by 1 and more
                    return t
            time.sleep(0.001)
        return None

    # --- MCP timing tools (Streamable HTTP, JSON-RPC)
    def mcp(self, method, params=None, notify=False):
        with self.mcp_lock:
            body = {"jsonrpc": "2.0", "method": method}
            if params is not None:
                body["params"] = params
            if not notify:
                self.mcp_id += 1
                body["id"] = self.mcp_id
            headers = {"Content-Type": "application/json", "Accept": "application/json, text/event-stream"}
            if self.mcp_session:
                headers["Mcp-Session-Id"] = self.mcp_session
            req = urllib.request.Request(f"http://127.0.0.1:{self.mcp_port}/mcp", data=json.dumps(body).encode(), headers=headers, method="POST")
            with urllib.request.urlopen(req, timeout=600) as r:
                self.mcp_session = r.headers.get("Mcp-Session-Id") or self.mcp_session
                text = r.read().decode("utf-8", "replace")
        if notify or not text.strip():
            return None
        if text.lstrip().startswith("{"):
            msg = json.loads(text)
        else:
            msg = next(json.loads(l[5:].strip()) for l in text.splitlines() if l.startswith("data:"))
        if "error" in msg:
            raise RuntimeError(f"mcp {method}: {msg['error']}")
        return msg.get("result")

    def mcp_init(self):
        self.mcp("initialize", {"protocolVersion": "2025-03-26", "capabilities": {}, "clientInfo": {"name": "pipeline-baseline", "version": "1"}})
        self.mcp("notifications/initialized", notify=True)

    def tool(self, name, args):
        r = self.mcp("tools/call", {"name": name, "arguments": args})
        text = "".join(c.get("text", "") for c in r.get("content", []))
        try:
            return json.loads(text)
        except json.JSONDecodeError:
            return {"raw": text, "isError": r.get("isError")}

    def timer_names(self):
        t = self.tool("vk_gltf_list_timers", {})
        names = t if isinstance(t, list) else t.get("timers", [])
        return [n for n in names if isinstance(n, str)]

    def measure(self, name, frames=60, warmup=5):
        try:
            return self.tool("vk_gltf_measure", {"timer": name, "frames": frames, "warmup": warmup})
        except Exception as e:
            return {"error": str(e)}

    def measure_all(self, names, frames=60, warmup=5, listed=None):
        """Several timers over the same frames, {name: result}. One call: every timer is read while
        the drive lasts, and one that does not run in those frames comes back with an error at once.

        A renderer before the `timers` list (2026-10-25) ignores it and times its default timer; then
        each listed timer is measured on its own, as before, where one that does not tick holds the
        call for the renderer's 60 s first-sample budget."""
        if not names:
            return {}
        try:
            t = self.tool("vk_gltf_measure", {"timers": names, "frames": frames, "warmup": warmup})
        except Exception as e:
            return {n: {"error": str(e)} for n in names}
        if isinstance(t, dict) and isinstance(t.get("timers"), list):
            return {e.get("timer"): e for e in t["timers"]}
        return {n: self.measure(n, frames=frames, warmup=warmup) for n in names if listed is None or n in listed}


def pooled(jpeg_bytes):
    """A 96x54 grey average of a frame, as float32 0-255."""
    img = Image.open(BytesIO(jpeg_bytes)).convert("L").resize((96, 54), Image.BOX)
    return np.asarray(img, dtype=np.float32)


def gpu_memory_mb():
    try:
        out = subprocess.run(["nvidia-smi", "--query-gpu=memory.used,utilization.gpu", "--format=csv,noheader,nounits"], capture_output=True, text=True, timeout=10).stdout
        used, util = [int(x) for x in out.strip().split(",")]
        return {"usedMB": used, "utilPercent": util}
    except Exception:
        return None


def other_renderers(own_pid):
    out = []
    for p in psutil.process_iter(["pid", "name"]):
        n = (p.info["name"] or "").lower()
        if p.info["pid"] != own_pid and ("vk_gltf_renderer" in n or "figure-viewer" in n):
            out.append({"pid": p.info["pid"], "name": p.info["name"]})
    return out


class Driver(threading.Thread):
    """Sends something at 60 Hz for a while, like the app's one POST per animation frame."""

    def __init__(self, fn, seconds, hz=60.0):
        super().__init__(daemon=True)
        self.fn, self.seconds, self.hz = fn, seconds, hz
        self.sent = 0

    def run(self):
        n = int(self.seconds * self.hz)
        t_next = time.perf_counter()
        for i in range(n):
            self.fn(i, i / self.hz)
            self.sent += 1
            t_next += 1.0 / self.hz
            delay = t_next - time.perf_counter()
            if delay > 0:
                time.sleep(delay)


def orbit_driver(r, size, seconds):
    w, h = size
    state = {"x": w / 2, "y": h / 2}
    r.input([{"t": "down", "b": 0, "x": state["x"], "y": state["y"]}])

    def step(i, t):
        state["x"] += 6.0 * (1 if (i // 120) % 2 == 0 else -1)
        r.input([{"t": "move", "x": state["x"], "y": state["y"]}])

    d = Driver(step, seconds)
    d.finish = lambda: r.input([{"t": "up", "b": 0, "x": state["x"], "y": state["y"]}])
    return d


def dial_driver(r, prop, channel, lo, hi, seconds):
    def step(i, t):
        v = lo + (hi - lo) * 0.5 * (1 - math.cos(2 * math.pi * t / 2.0))  # a 2 s sweep there and back
        r.cmd("morph.set", {"prop": prop, "values": {channel: v}})

    d = Driver(step, seconds)
    d.finish = lambda: r.cmd("morph.set", {"prop": prop, "values": {channel: 0.0}})
    return d


def bone_driver(r, prop, key, lo, hi, seconds):
    def step(i, t):
        v = lo + (hi - lo) * 0.5 * (1 - math.cos(2 * math.pi * t / 2.0))
        r.cmd("pose.set", {"prop": prop, "values": {key: v}})

    d = Driver(step, seconds)
    d.finish = lambda: r.cmd("pose.set", {"prop": prop, "values": {key: 0.0}})
    return d


def prop_driver(r, prop, start, seconds):
    def step(i, t):
        dx = 1.5 * 0.5 * (1 - math.cos(2 * math.pi * t / 2.0))  # 1.5 units across and back every 2 s
        r.cmd("prop.set", {"prop": prop, "transform": {"t": [start[0] + dx, start[1], start[2]]}})

    d = Driver(step, seconds)
    d.finish = lambda: r.cmd("prop.set", {"prop": prop, "transform": {"t": list(start)}})
    return d


def sample_stats(r, proc, seconds):
    """Frames rendered, encoded and sent per second, frames at the client, and the renderer's CPU, over a window."""
    a = r.stats()
    t0 = time.perf_counter()
    proc.cpu_percent(None)
    f0 = len(r.frames_since(0))
    time.sleep(seconds)
    b = r.stats()
    dt = time.perf_counter() - t0
    cpu = proc.cpu_percent(None)
    return {"renderedPerS": round((b["rendered"] - a["rendered"]) / dt, 1), "encodedPerS": round((b["encoded"] - a["encoded"]) / dt, 1),
            "sentPerS": round((b["sent"] - a["sent"]) / dt, 1), "clientFramesPerS": round((len(r.frames_since(0)) - f0) / dt, 1),
            "fps": round(b["fps"], 1), "encodeMs": round(b["encodeMs"], 2), "cpuPercentOfOneCore": round(cpu, 0), "width": b["width"], "height": b["height"],
            # the loop slowed to its idle rate (nothing drew, nothing came in); renderers before 2026-10-24 have no such field
            "idle": b.get("idle")}


def measure_while(r, proc, driver, timers, seconds, frames=40):
    """Run a driver (orbit, dial, bone) while sampling the stream stats and the GPU timers.

    `frames` per timer, all timers on the same frames (measure_all), so the drive must last about
    `frames` frames plus a few of warm-up at the view's frame rate."""
    out = {"timers": {}}
    driver.start()
    time.sleep(0.6)
    listed = r.timer_names()
    out["timerNames"] = listed
    stats = {}
    st = threading.Thread(target=lambda: stats.update(sample_stats(r, proc, max(1.0, seconds - 1.5))))
    st.start()
    # all of them while the driver runs: one after another, the later ones were read after it stopped
    out["timers"] = r.measure_all(list(timers), frames=frames, warmup=3, listed=listed)
    st.join()
    driver.join()
    if hasattr(driver, "finish"):
        driver.finish()
    out["stats"] = stats
    out["sent"] = driver.sent
    return out


def latency_trials(r, size, trials, before=None, settle=None):
    """Input to the first frame at the socket, from a view that has stopped sending frames."""
    w, h = size
    results = []
    for i in range(trials):
        if settle:
            settle()
        if r.wait_quiet(0.4, 30) is None:
            results.append(None)
            continue
        dx = 120 if i % 2 == 0 else -120  # far enough that the new frame's picture differs from the old one
        events = [{"t": "down", "b": 0, "x": w / 2, "y": h / 2}, {"t": "move", "x": w / 2 + dx, "y": h / 2}, {"t": "up", "b": 0, "x": w / 2 + dx, "y": h / 2}]
        with r.stream_lock:
            reference = r.last_jpeg
        t0 = time.perf_counter()
        if before:
            threading.Thread(target=before).start()
        r.input(events)
        first = r.wait_new_image_after(t0, reference, 5)
        results.append(None if first is None else round((first - t0) * 1e3, 1))
    ok = [x for x in results if x is not None]
    return {"trialsMs": results, "medianMs": statistics.median(ok) if ok else None, "minMs": min(ok) if ok else None, "maxMs": max(ok) if ok else None}


def save_frame(r, path):
    with r.stream_lock:
        data = r.last_jpeg
    if data:
        path.write_bytes(data)


def settle_after(r, t0, quiet_s, timeout, reference=None):
    """After a command sent at t0: the first frame after it (with `reference`, the first whose picture
    differs from it), then quiet_s without frames. None on a timeout, logged.

    wait_quiet alone settles on the silence before the command: a converged view sends nothing, so
    after a mode switch it returned at once and the frame saved was whatever came first, which on
    2026-10-25 was the old RTX picture four runs out of about twenty (see improvements.md, *The harness
    saved an RTX frame as raster.jpg*)."""
    end = time.perf_counter() + timeout
    arrived = r.wait_new_image_after(t0, reference, timeout) if reference is not None else r.wait_frame_after(t0, timeout)
    if arrived is None:
        log(f"no {'new picture' if reference is not None else 'frame'} within {timeout} s of the command")
        return None
    last = r.wait_quiet(quiet_s, max(0.1, end - time.perf_counter()))
    if last is None:
        # what kept it busy: how many frames came, how they were spaced, and what the renderer says
        times = [f[0] for f in r.frames_since(t0)]
        gaps = sorted(b - a for a, b in zip(times, times[1:]))
        status = r.cmd("render.status")
        log(f"the view did not settle within {timeout} s of the command: {len(times)} frames, gap median "
            f"{gaps[len(gaps) // 2] * 1e3 if gaps else 0:.0f} ms, longest {gaps[-1] * 1e3 if gaps else 0:.0f} ms; status",
            json.dumps({k: status.get(k) for k in ("mode", "refining", "still", "converged", "complete", "frame", "samples")}))
    return last


def switch_to_raster(r):
    """render.mode raster as the app sends it, alone, and the first raster picture settled.

    The app leaves RTX with the mode alone (native.svelte.ts setMode; RtxQuality sends nothing on the
    way out), and the stream is at the host's 92 / 4:2:0 when this runs (main.cpp's defaults; the RTX
    sections come after). Sending streamQuality and streamFullChroma right after the switch, as this
    script did, made the stream send the old RTX picture first and the raster frame a draw later,
    sometimes over a second later. Returns whether the picture changed from the one before."""
    with r.stream_lock:
        before = r.last_jpeg
    t0 = time.perf_counter()
    r.cmd("render.mode", {"mode": "raster"})
    settled = settle_after(r, t0, 1.0, 20, reference=before)
    with r.stream_lock:
        now = r.last_jpeg
    stale = before is not None and now is not None and float(np.abs(pooled(now) - pooled(before)).mean()) <= 0.3
    if stale:
        log("WARNING: the Real-time frame is the picture from before the switch")
    return settled is not None and not stale


class QuickDone(Exception):
    """--quick: the RTX measurements that matter for a per-ray change are in."""


def still_cycle(r, settings, raster, timers=None):
    """From the moving view, once it stops: how long until the still has converged, counted from the stop.

    The renderer's own hand-off begins the still half a second after the view stops; a mode the app drives
    waits the same, then sends refining().
    Returns the time to the first streamed still frame, to render.status turning refining on and then off,
    to the last frame the stream sent, and the frames sent. `timers` measured while it accumulates."""
    values = refining(settings, raster)
    t0 = time.perf_counter()  # the view stopped: the renderer's hand-off and the app's modes both wait REFINE_DELAY_S
    if values:
        time.sleep(REFINE_DELAY_S)
        r.params(values)
    t_params = time.perf_counter() - t0
    out = {"paramsCallMs": round(t_params * 1e3, 1), "appDriven": bool(values)}
    first = r.wait_frame_after(t0, 120)
    out["firstFrameS"] = None if first is None else round(first - t0, 3)
    # refining is false at frame 0 and after maxFrames: wait for it to turn on, then off
    end = time.perf_counter() + 120
    on = None
    while time.perf_counter() < end:
        if r.refining_status():
            on = time.perf_counter()
            break
        time.sleep(0.02)
    out["refiningOnS"] = None if on is None else round(on - t0, 3)
    if timers:
        # a 64-frame still has few frames to sample: ten, the timers on the same ones
        out["timers"] = r.measure_all(list(timers), frames=10, warmup=1)
    end = time.perf_counter() + 120
    off = None
    while time.perf_counter() < end:
        if not r.refining_status():
            off = time.perf_counter()
            break
        time.sleep(0.05)
    out["refiningOffS"] = None if off is None else round(off - t0, 3)
    last = r.wait_quiet(1.5, 60)
    out["lastFrameS"] = None if last is None else round(last - t0, 3)
    out["framesSent"] = len(r.frames_since(t0))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--size", default="3840x2160")
    ap.add_argument("--skip-raster", action="store_true")
    ap.add_argument("--skip-rtx", action="store_true")
    ap.add_argument("--orbit-seconds", type=float, default=8.0)
    ap.add_argument("--latency-trials", type=int, default=12)
    ap.add_argument("--quick", action="store_true", help="RTX only the moving orbit and the still: the per-ray cost of a change")
    ap.add_argument("--drags", action="store_true",
                    help="only a dial drag, a bone drag and a prop drag in each view, with the deforming frame's timers and a frame of each held pose")
    ap.add_argument("--param", action="append", default=[], metavar="NAME=JSON",
                    help="a renderer parameter sent after the app's (ptOptimalShader=true, ptTexGradScale=1), for an experiment")
    ap.add_argument("--set", action="append", default=[], metavar="KEY=VALUE",
                    help="override a saved Render setting for this run (e.g. rtxDlssInput=1); the settings file is not touched")
    ap.add_argument("--tag", default="", help="suffix for the output folder name")
    ap.add_argument("--tex-cache", default="", help="the texture cache folder texserve cooks into (default: the library's, assets/.cache/textures); a new folder measures a cold cache, then one as the cooker writes it now")
    ap.add_argument("--exe", default="", help="a renderer exe to measure instead of _bin/Release/vk_gltf_renderer.exe (a scratch link while the app holds the installed one); it is copied next to the installed one, where the DLLs and shaders are")
    ap.add_argument("--view", choices=["scene", "frame"], default="scene",
                    help="scene: the scene file's camera; frame: the host's framing after the compose (what runs before 2026-10-25 measured)")
    args = ap.parse_args()
    global EXE
    if args.exe:
        EXE = Path(args.exe).resolve()
    size = tuple(int(v) for v in args.size.lower().split("x"))

    stamp = time.strftime("%Y%m%d-%H%M%S") + (f"-{args.tag}" if args.tag else "")
    out = REPO / "output" / "baseline" / stamp
    out.mkdir(parents=True, exist_ok=True)
    cache_dir = REPO / "output" / "baseline" / "cache"
    cache_dir.mkdir(parents=True, exist_ok=True)
    settings = json.loads(SETTINGS.read_text(encoding="utf-8")) if SETTINGS.exists() else {}
    for kv in args.set:
        k, _, v = kv.partition("=")
        settings[k] = json.loads(v)
    SETTINGS_LOADED.update(settings)
    for kv in args.param:
        k, _, v = kv.partition("=")
        EXTRA_PARAMS[k] = json.loads(v)
    scene = json.loads(SCENE.read_text(encoding="utf-8"))
    raster = scene["raster"]
    results = {"when": stamp, "size": size, "exe": {"path": str(EXE), "mtime": time.ctime(EXE.stat().st_mtime)},
               "renderSettings": {k: settings.get(k) for k in ("rtxMaxBounces", "rtxMaxFrames", "rtxDlssInput", "rtxDlssPreset", "rtxRefine", "rtxRefineMode",
                                                                "rtxDenoise", "rtxDenoiseBlend", "rtxStillSamples", "rtxSkinMode", "maxTextureSize", "subdivision")}}
    results["rendererCommit"] = subprocess.run(["git", "-C", str(REPO / "native" / "vk_gltf_renderer"), "log", "-1", "--format=%h %ci %s"], capture_output=True, text=True).stdout.strip()
    results["gpuBefore"] = gpu_memory_mb()
    results["otherProcesses"] = other_renderers(os.getpid())
    if results["otherProcesses"]:
        log("WARNING: other renderer or app processes are running; GPU numbers may be shared:", results["otherProcesses"])

    procs = []
    copied = False
    r = None
    try:
        # the texture server
        tex_port, tex_token = free_port(), secrets.token_hex(16)
        roots = [str(ASSETS / "daz"), settings.get("dazLibraryRoot") or str(ASSETS)]
        tex_log = open(out / "texserve.log", "w", encoding="utf-8")
        procs.append(subprocess.Popen([str(TEXSERVE), str(tex_port), tex_token, str(Path(args.tex_cache) if args.tex_cache else ASSETS / ".cache" / "textures"), *roots], stdout=tex_log, stderr=subprocess.STDOUT))

        # the renderer, as a copy beside the real one so it can still be linked while this runs
        shutil.copy2(EXE, EXE_COPY)
        copied = True
        port, token, mcp_port = free_port(), secrets.token_hex(16), free_port()
        native_log = open(out / "native.log", "w", encoding="utf-8")
        t_launch = time.perf_counter()
        proc = subprocess.Popen([str(EXE_COPY), "--headless", "--frames", "0", "--stream", "--streamPort", str(port), "--fvToken", token,
                                 "--size", str(size[0]), str(size[1]), "--cacheDir", str(cache_dir), "--mcp", "--mcpPort", str(mcp_port)]
                                + os.environ.get("FV_RENDERER_EXTRA_ARGS", "").split(),  # e.g. "--vvl 1" for the validation layers
                                cwd=str(BIN), stdout=native_log, stderr=subprocess.STDOUT)
        procs.append(proc)
        ps = psutil.Process(proc.pid)
        r = Renderer(port, token, mcp_port)
        for _ in range(600):
            try:
                r.stats()
                break
            except Exception:
                if proc.poll() is not None:
                    raise RuntimeError(f"the renderer exited with {proc.returncode}; see {out / 'native.log'}")
                time.sleep(0.1)
        results["startToStatsS"] = round(time.perf_counter() - t_launch, 2)
        threading.Thread(target=r.events_loop, daemon=True).start()
        threading.Thread(target=r.stream_loop, daemon=True).start()
        t_first = r.wait_frame_after(0, 15)
        results["startToFirstFrameS"] = round(t_first - t_launch, 2) if t_first else None
        r.mcp_init()
        log("renderer up,", results["startToFirstFrameS"], "s to the first frame")

        # the scene, as the app builds it
        r.cmd("settings.apply", {"libraryRoots": roots, "rootId": "r0", "texServer": f"http://127.0.0.1:{tex_port}/{tex_token}",
                                 "maxTextureSize": settings.get("maxTextureSize", 4096), "subdivision": settings.get("subdivision", scene.get("subdivision", 0)),
                                 # the figure paths' host settings (gpu-figures-plan.md), off unless given with --set
                                 **{k: settings[k] for k in ("figureGpuRefine", "figureDazSkinning", "figureDazOrder") if k in settings}})
        r.cmd("lighting.set", lighting_patch(scene["lighting"], raster))
        # the renderer starts in RTX: with the app's settings from the start, as the app has them. On
        # its own defaults the still after the load and after the camera move ran to a sample count
        # no app sets, and the settles waiting on it ran out (30 s each)
        enter_rtx(r, settings, raster)
        timings = {}
        t = time.perf_counter()
        job = r.cmd("load", {"rel": scene["model"]["rel"]})["job"]
        done = r.wait_job(job)
        timings["loadFigureS"] = round(time.perf_counter() - t, 2)
        prop = done.get("prop")
        # the load wears the figure's own add-ons (lashes, tear, eyes, mouth) by itself: let those finish
        r.wait_jobs()
        time.sleep(0.5)
        timings["loadWithAddOnsS"] = round(time.perf_counter() - t, 2)
        items = (r.topic(f"wardrobe/{prop}") or {}).get("items", {})
        worn_labels = {i.get("label") for i in items.values()}
        log("figure", prop, f"{timings['loadFigureS']:.2f} s, with add-ons {timings['loadWithAddOnsS']:.2f} s; wearing", sorted(worn_labels))
        seen = set()
        timings["wears"] = []
        for w in scene.get("worn", []):
            if w["label"] in worn_labels or w["rel"] in seen:
                continue
            seen.add(w["rel"])
            t = time.perf_counter()
            job = r.cmd("wear", {"prop": prop, "rel": w["rel"]})["job"]
            r.wait_job(job)
            r.wait_jobs()
            timings["wears"].append({"label": w["label"], "s": round(time.perf_counter() - t, 2)})
            log("wore", w["label"], f"{timings['wears'][-1]['s']:.2f} s")
        if isinstance(scene.get("morphs"), dict) and scene["morphs"]:
            try:
                r.cmd("morph.set", {"prop": prop, "values": scene["morphs"]})
            except Exception as e:
                log("morphs not applied:", e)
        # the host frames the scene two frames after a composition (frameCamera); place the camera only
        # once the view is quiet, or the framing lands after it (runs before 2026-10-25 measured that
        # framed view, not the scene's camera)
        r.wait_jobs()
        r.wait_quiet(1.0, 30)
        if args.view == "scene":
            cam = scene["camera"]
            t_goto = time.perf_counter()
            r.cmd("camera.goto", {"position": cam["position"], "target": cam["target"], "focalLength": cam["focalLength"]})
            settle_after(r, t_goto, 1.0, 30)
        time.sleep(1)
        results["cameraTopic"] = r.topic("camera")
        log("camera", json.dumps(results["cameraTopic"])[:200])
        results["scene"] = timings
        results["sceneStats"] = ((r.topic("scene") or {}).get("props") or {}).get(prop, {}).get("stats")
        results["wardrobe"] = sorted(i.get("label", "") for i in ((r.topic(f"wardrobe/{prop}") or {}).get("items", {}) or {}).values())
        results["gpuAfterLoad"] = gpu_memory_mb()
        results["rendererMemoryMB"] = round(ps.memory_info().rss / 2**20)

        # a dial and a bone to drag: a visible full-body dial, and a shoulder or upper-arm bend
        channels = (r.topic(f"morphs/{prop}") or {}).get("channels", {}) or {}
        dial = None
        for want in ("body_bs_", "fbm", "body", "heavy", "thin"):
            for name, ch in channels.items():
                if want in name.lower() and ch.get("max", 0) > ch.get("min", 0):
                    dial = (name, ch)
                    break
            if dial:
                break
        if not dial and channels:
            name = next(iter(channels))
            dial = (name, channels[name])
        bones = (r.topic(f"pose/{prop}") or {}).get("bones", {}) or {}
        bone = None
        for want in ("l_upperarm", "l_shoulder", "lShldr", "l_forearm", "spine"):
            for bid, b in bones.items():
                if want.lower() in bid.lower() or want.lower() in str(b.get("name", "")).lower():
                    for ak, a in (b.get("axes") or {}).items():
                        if ak.startswith("rotation"):
                            bone = (f"{bid}/{ak}", a)
                            break
                if bone:
                    break
            if bone:
                break
        results["dragTargets"] = {"dial": dial[0] if dial else None, "bone": bone[0] if bone else None}
        log("drag targets", results["dragTargets"])

        def drags(r, ps, timers, seconds=4.0, frames=40, hold=None, prop_drag=False):
            """A dial drag, then a bone drag. `hold`: a view name; the dial at its end and the bone at its
            angle are each held until the view is quiet and the frame saved as <hold>-dial.jpg / -bone.jpg.
            `prop_drag`: then a prop drag, of a model prop added for it and removed after, so a later
            view's dial and bone see the scene as before."""
            d = {}
            if dial:
                lo, hi = 0.0, min(1.0, dial[1].get("max", 1.0))
                d["dial"] = measure_while(r, ps, dial_driver(r, prop, dial[0], lo, hi, seconds), timers, seconds, frames)
                r.wait_quiet(0.5, 10)
                if hold:
                    t_hold = time.perf_counter()
                    r.cmd("morph.set", {"prop": prop, "values": {dial[0]: hi}})
                    status = [r.cmd("render.status")]
                    time.sleep(0.4)
                    status.append(r.cmd("render.status"))
                    quiet = r.wait_quiet(1.0, 30)
                    status.append(r.cmd("render.status"))
                    d["dialHold"] = {"status": status, "quietS": None if quiet is None else round(quiet - t_hold, 2), "frames": len(r.frames_since(t_hold))}
                    log(hold, "dial held", json.dumps(d["dialHold"]))
                    save_frame(r, out / f"{hold}-dial.jpg")
                    r.cmd("morph.set", {"prop": prop, "values": {dial[0]: 0.0}})
                    r.wait_quiet(0.5, 10)
            if bone:
                a = bone[1]
                hi = min(45.0, a.get("max", 45.0)) if a.get("max", 0) > 0 else max(-45.0, a.get("min", -45.0))
                d["bone"] = measure_while(r, ps, bone_driver(r, prop, bone[0], 0.0, hi, seconds), timers, seconds, frames)
                r.wait_quiet(0.5, 10)
                if hold:
                    r.cmd("pose.set", {"prop": prop, "values": {bone[0]: hi}})
                    r.wait_quiet(1.0, 30)
                    save_frame(r, out / f"{hold}-bone.jpg")
                    r.cmd("pose.set", {"prop": prop, "values": {bone[0]: 0.0}})
                    r.wait_quiet(0.5, 10)
            if prop_drag:
                chair = r.wait_job(r.cmd("prop.add", {"path": str(DRAG_PROP)})["job"]).get("prop")
                r.wait_jobs()
                start = [1.0, 0.0, 0.0]
                r.cmd("prop.set", {"prop": chair, "transform": {"t": start}})
                r.wait_quiet(1.0, 30)
                d["prop"] = measure_while(r, ps, prop_driver(r, chair, start, seconds), timers, seconds, frames)
                r.cmd("prop.remove", {"prop": chair})
                r.wait_jobs()
                r.wait_quiet(0.5, 10)
            return d

        # --- drags only: what a dial, a bone and a prop drag cost in each view (phase 6; the prop drag P0a)
        if args.drags:
            for view in ("raster", "rtx"):
                if (view == "raster" and args.skip_raster) or (view == "rtx" and args.skip_rtx):
                    continue
                t_switch = time.perf_counter()
                if view == "raster":
                    results["rasterFrameStale"] = not switch_to_raster(r)
                    timers = RASTER_DRAG_TIMERS
                else:
                    enter_rtx(r, settings, raster)
                    timers = RTX_DRAG_TIMERS
                    settle_after(r, t_switch, 1.0, 60)
                save_frame(r, out / f"{view}.jpg")
                # the timers read together over ten frames; the drag's length is for its frame rate
                res = {"drags": drags(r, ps, timers, seconds=12.0, frames=10, hold=view, prop_drag=True)}
                results[view] = res
                for which, m in res["drags"].items():
                    if "stats" in m:
                        log(view, which, json.dumps(m["stats"]), json.dumps({k: round(v["median"], 2) for k, v in m["timers"].items() if "median" in v}))
            raise QuickDone()

        # --- Real-time
        if not args.skip_raster:
            results["rasterFrameStale"] = not switch_to_raster(r)
            save_frame(r, out / "raster.jpg")
            res = {"idle": sample_stats(r, ps, 4)}
            res["orbit"] = measure_while(r, ps, orbit_driver(r, size, args.orbit_seconds), RASTER_TIMERS, args.orbit_seconds)
            res["latency"] = latency_trials(r, size, args.latency_trials)
            res["drags"] = drags(r, ps, RASTER_TIMERS)
            results["raster"] = res
            log("raster", json.dumps(res["orbit"]["stats"]), "latency", res["latency"]["medianMs"])

        # --- RTX
        if not args.skip_rtx:
            t = time.perf_counter()
            enter_rtx(r, settings, raster)
            res = {"enterRtxS": round(time.perf_counter() - t, 2), "params": args.param}
            r.wait_frame_after(t, 30)
            time.sleep(1)
            # warm-up: the first moving -> still switch creates the DLSS-off pipeline when the cache lacks it
            res["firstStillSwitch"] = still_cycle(r, settings, raster)
            log("first still", json.dumps(res["firstStillSwitch"]))
            r.params(interactive(raster))
            r.wait_frame_after(time.perf_counter(), 30)
            time.sleep(1)

            res["orbitMoving"] = measure_while(r, ps, orbit_driver(r, size, args.orbit_seconds), PT_TIMERS, args.orbit_seconds)
            save_frame(r, out / "rtx-moving.jpg")
            log("rtx moving", json.dumps(res["orbitMoving"]["stats"]))

            # the still: the app's 500 ms timer, then refining(); GPU timers while it accumulates
            # OptiX runs outside the frame's command buffer (its own submits), so it has no GPU timer:
            # its share is the still's frame time less the path trace
            res["still"] = still_cycle(r, settings, raster, timers=["Frame", "Path Trace (RTX)"])
            save_frame(r, out / "rtx-still.jpg")
            log("rtx still", json.dumps({k: v for k, v in res["still"].items() if k != "timers"}))
            if args.quick:
                results["rtx"] = res
                raise QuickDone()
            res["idleConverged"] = sample_stats(r, ps, 4)

            # latency from a converged still: the app's touch() sends interactive() as the input goes out
            res["latencyFromStill"] = latency_trials(
                r, size, max(4, args.latency_trials // 2),
                before=lambda: r.params(interactive(raster)),
                settle=lambda: (time.sleep(REFINE_DELAY_S), r.params(refining(settings, raster)), r.wait_quiet(1.5, 90)))
            log("rtx latency from still", res["latencyFromStill"]["medianMs"])
            # latency while already moving (DLSS, no mode switch): from a paused drag
            r.params(interactive(raster))
            time.sleep(1)
            res["latencyMoving"] = latency_trials(r, size, max(4, args.latency_trials // 2))
            log("rtx latency moving", res["latencyMoving"]["medianMs"])
            res["drags"] = drags(r, ps, PT_TIMERS)
            results["rtx"] = res

    except QuickDone:
        pass
    finally:
        results["gpuEnd"] = gpu_memory_mb()
        text = (out / "native.log").read_text(encoding="utf-8", errors="replace").splitlines()
        results["fvTime"] = [l for l in text if "[fv-time]" in l]
        results["pipelineLog"] = [l for l in text if "pipeline creation" in l or "Variant" in l or "Slang compile" in l]
        tex_tail = (out / "texserve.log").read_text(encoding="utf-8", errors="replace").splitlines()
        counts = [l for l in tex_tail if l.startswith("[texserve-count]")]
        results["textureRequests"] = counts[-1] if counts else None
        if r:
            r.running = False
            try:
                r.cmd("session.shutdown", timeout=10)
            except Exception:
                pass
        for p in reversed(procs):
            try:
                p.wait(10)
            except subprocess.TimeoutExpired:
                p.kill()  # this run's own processes, by handle
        if copied:
            for _ in range(20):
                try:
                    EXE_COPY.unlink()
                    break
                except PermissionError:
                    time.sleep(0.5)
        (out / "results.json").write_text(json.dumps(results, indent=1), encoding="utf-8")
        write_summary(results, out / "summary.md")
        log("results in", out)
        try:  # the results page next to the runs (output/baseline/index.html); never a reason for the run to fail
            subprocess.run([sys.executable, "-I", str(REPO / "scripts" / "baseline-report.py")], timeout=300, check=False)
        except Exception as e:
            log("results page not regenerated:", e)


def fmt(v, digits=1):
    if v is None:
        return "—"
    return f"{v:.{digits}f}" if isinstance(v, (int, float)) else str(v)


def med(timer):
    return timer.get("median") if isinstance(timer, dict) else None


def write_summary(res, path):
    L = [f"# Pipeline baseline {res.get('when')}", "",
         f"Renderer {res.get('rendererCommit')}; exe built {res.get('exe', {}).get('mtime')}. Size {res.get('size')}.",
         f"Render settings: {res.get('renderSettings')}.", f"Scene: {res.get('sceneStats')}; wearing {res.get('wardrobe')}.",
         f"Other processes: {res.get('otherProcesses') or 'none'}.", ""]
    ra, rt = res.get("raster") or {}, res.get("rtx") or {}

    def st(block, key):
        return ((block or {}).get("stats") or {}).get(key)

    rows = [
        ("Stream frames/s while orbiting", st(rt.get("orbitMoving"), "clientFramesPerS"), None, st(ra.get("orbit"), "clientFramesPerS")),
        ("GPU frame ms, median", med((rt.get("orbitMoving") or {}).get("timers", {}).get("Frame")), med(((rt.get("still") or {}).get("timers") or {}).get("Frame")), med((ra.get("orbit") or {}).get("timers", {}).get("Frame"))),
        ("Encode ms", st(rt.get("orbitMoving"), "encodeMs"), (rt.get("idleConverged") or {}).get("encodeMs"), st(ra.get("orbit"), "encodeMs")),
        ("Renderer CPU while orbiting, % of a core", st(rt.get("orbitMoving"), "cpuPercentOfOneCore"), None, st(ra.get("orbit"), "cpuPercentOfOneCore")),
        ("Idle CPU, % of a core", None, (rt.get("idleConverged") or {}).get("cpuPercentOfOneCore"), (ra.get("idle") or {}).get("cpuPercentOfOneCore")),
        ("Idle frames rendered/s (encoded/s)", None, f"{fmt((rt.get('idleConverged') or {}).get('renderedPerS'))} ({fmt((rt.get('idleConverged') or {}).get('encodedPerS'))})",
         f"{fmt((ra.get('idle') or {}).get('renderedPerS'))} ({fmt((ra.get('idle') or {}).get('encodedPerS'))})"),
        ("Input to frame at the socket, median ms", (rt.get("latencyMoving") or {}).get("medianMs"), (rt.get("latencyFromStill") or {}).get("medianMs"), (ra.get("latency") or {}).get("medianMs")),
        ("Dial drag: stream frames/s", st(((rt.get("drags") or {}).get("dial")), "clientFramesPerS"), None, st(((ra.get("drags") or {}).get("dial")), "clientFramesPerS")),
        ("Dial drag: GPU frame ms", med((((rt.get("drags") or {}).get("dial") or {}).get("timers") or {}).get("Frame")), None, med((((ra.get("drags") or {}).get("dial") or {}).get("timers") or {}).get("Frame"))),
        ("Bone drag: stream frames/s", st(((rt.get("drags") or {}).get("bone")), "clientFramesPerS"), None, st(((ra.get("drags") or {}).get("bone")), "clientFramesPerS")),
        ("Bone drag: GPU frame ms", med((((rt.get("drags") or {}).get("bone") or {}).get("timers") or {}).get("Frame")), None, med((((ra.get("drags") or {}).get("bone") or {}).get("timers") or {}).get("Frame"))),
    ]
    L += ["| Measure | RTX moving | RTX still | Real-time |", "|---|---|---|---|"]
    L += [f"| {a} | {fmt(b)} | {fmt(c)} | {fmt(d)} |" for a, b, c, d in rows]
    still = rt.get("still") or {}
    first = rt.get("firstStillSwitch") or {}
    L += ["", f"RTX still (after the 500 ms delay): first frame {fmt(still.get('firstFrameS'), 2)} s, refining on {fmt(still.get('refiningOnS'), 2)} s, "
              f"off {fmt(still.get('refiningOffS'), 2)} s, last frame {fmt(still.get('lastFrameS'), 2)} s, {still.get('framesSent')} frames sent.",
          f"First switch to a still after launch: first frame {fmt(first.get('firstFrameS'), 2)} s, last frame {fmt(first.get('lastFrameS'), 2)} s "
          f"(pipeline creation on a cache miss, see pipelineLog). Entering RTX: {fmt(rt.get('enterRtxS'), 2)} s.", ""]
    L.append("GPU timers, median ms (RTX moving / RTX still / Real-time orbit / RTX dial drag / RTX bone drag):")
    names = []
    for blk in ((rt.get("orbitMoving") or {}).get("timers", {}), (still.get("timers") or {}), (ra.get("orbit") or {}).get("timers", {})):
        for n in blk:
            if n not in names:
                names.append(n)
    for n in names:
        vals = [med((rt.get("orbitMoving") or {}).get("timers", {}).get(n)), med((still.get("timers") or {}).get(n)), med((ra.get("orbit") or {}).get("timers", {}).get(n)),
                med((((rt.get("drags") or {}).get("dial") or {}).get("timers") or {}).get(n)), med((((rt.get("drags") or {}).get("bone") or {}).get("timers") or {}).get(n))]
        L.append(f"- {n}: " + " / ".join(fmt(v, 2) for v in vals))
    sc = res.get("scene") or {}
    L += ["", f"Scene build: figure {fmt(sc.get('loadFigureS'), 2)} s (with its add-ons {fmt(sc.get('loadWithAddOnsS'), 2)} s); wears " + ", ".join(f"{w['label']} {w['s']:.2f} s" for w in sc.get("wears", [])) + ".",
          f"Start to first frame: {fmt(res.get('startToFirstFrameS'), 2)} s. GPU memory: before {res.get('gpuBefore')}, after load {res.get('gpuAfterLoad')}, end {res.get('gpuEnd')}. Renderer RSS {res.get('rendererMemoryMB')} MB.",
          f"Textures: {res.get('textureRequests')}", f"Drag targets: {res.get('dragTargets')}", "", "Pipeline log:"] + [f"    {l}" for l in res.get("pipelineLog", [])]
    L += ["", "fv-time:"] + [f"    {l}" for l in res.get("fvTime", [])]
    path.write_text("\n".join(L) + "\n", encoding="utf-8")


if __name__ == "__main__":
    sys.exit(main())
