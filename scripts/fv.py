"""A client for Figure Viewer's renderer: start one headless, build a scene with its commands, undo
and redo them, and save the scene as an .fvscene the app opens.

    import fv
    with fv.Session() as s:
        mirel = s.load("People/Genesis 9/Characters/Mirel.duf")
        s.wear(mirel, "People/Genesis 9/Clothing/...duf")
        s.set_dial(mirel, {"body_bs_Heavy": 0.4})
        s.pose(mirel, {"l_upperarm/rotation/z": -60})
        s.undo()                       # the bend goes
        with s.group("Dress up"):      # one step of the history
            ...
        s.save("output/mirel.fvscene")

A session starts the app's texture server without the app (src-tauri/examples/texserve.rs, the
same cache and keys) and a copy of the built renderer beside it, headless, and stops both when it
closes. The library is the app's (settings.json's dazLibraryRoot) unless given. Every op is one of
the host's commands (native/vk_gltf_renderer/src/fv_host.hpp); `cmd` sends any other. One that
starts a job waits for it, and for the jobs it set off (a figure's add-ons, a worn item's fitting).

Needs: the renderer built (pnpm renderer:build) and the example built (cargo build --release
--example texserve, in src-tauri). Python 3.10. The stream and the MCP timing tools are there for
the pipeline harness (scripts/pipeline-baseline.py); `pooled` needs numpy and Pillow.
"""

import collections
import contextlib
import http.client
import json
import os
import secrets
import shutil
import socket
import subprocess
import threading
import time
import urllib.request
from io import BytesIO
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
BIN = REPO / "native" / "vk_gltf_renderer" / "_bin" / "Release"
EXE = BIN / "vk_gltf_renderer.exe"
TEXSERVE = REPO / "src-tauri" / "target" / "release" / "examples" / "texserve.exe"
ASSETS = REPO / "assets"
SETTINGS = Path(os.path.expandvars(r"%APPDATA%\io.github.jribakau.figureviewer\settings.json"))

# sceneFile.ts
SCENE_VERSION = 2
# options.ts defaultCamera: the lens a saved free view gets, but for its focal length
DEFAULT_LENS = {"focalLength": 40, "dof": False, "fStop": 2.8, "focusMode": "target", "focusDistance": 3, "blades": 0, "bladeRotation": 0}


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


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


def pooled(jpeg_bytes):
    """A 96x54 grey average of a frame, as float32 0-255."""
    import numpy as np
    from PIL import Image

    img = Image.open(BytesIO(jpeg_bytes)).convert("L").resize((96, 54), Image.BOX)
    return np.asarray(img, dtype=np.float32)


def read_hdr(path):
    """A Radiance .hdr (flat or run-length encoded scanlines, as stb_image_write makes them), as a float32
    array of rows, columns and RGB, in the units the renderer's linear image has."""
    import numpy as np

    data = Path(path).read_bytes()
    end = data.find(b"\n\n")
    if not data.startswith(b"#?") or end < 0:
        raise ValueError(f"{path}: not a Radiance file")
    pos = data.index(b"\n", end + 2)
    y, height, x, width = data[end + 2:pos].split()
    if y != b"-Y" or x != b"+X":
        raise ValueError(f"{path}: unsupported orientation {y} {x}")
    height, width = int(height), int(width)
    pos += 1
    rgbe = np.zeros((height, width, 4), dtype=np.uint8)
    for row in range(height):
        if width < 8 or width > 32767 or data[pos] != 2 or data[pos + 1] != 2:
            rgbe[row] = np.frombuffer(data, np.uint8, width * 4, pos).reshape(width, 4)
            pos += width * 4
            continue
        pos += 4
        for channel in range(4):
            col = 0
            while col < width:
                count = data[pos]
                pos += 1
                if count > 128:  # a run of one value
                    rgbe[row, col : col + count - 128, channel] = data[pos]
                    pos += 1
                    col += count - 128
                else:
                    rgbe[row, col : col + count, channel] = np.frombuffer(data, np.uint8, count, pos)
                    pos += count
                    col += count
    scale = np.where(rgbe[..., 3] > 0, np.ldexp(1.0, rgbe[..., 3].astype(np.int32) - (128 + 8)), 0.0)
    return (rgbe[..., :3] * scale[..., None]).astype(np.float32)


def region_mean(image, x0=0.0, y0=0.0, x1=1.0, y1=1.0):
    """An image's mean RGB over a rectangle given in fractions of its size, y down."""
    h, w = image.shape[:2]
    part = image[int(y0 * h) : max(int(y1 * h), int(y0 * h) + 1), int(x0 * w) : max(int(x1 * w), int(x0 * w) + 1)]
    return [float(c) for c in part.reshape(-1, 3).mean(axis=0)]


def _round(n, digits=5):
    return round(float(n), digits)


def _round3(v, default):
    return [_round(v[0]), _round(v[1]), _round(v[2])] if isinstance(v, list) and len(v) >= 3 else list(default)


class Renderer:
    """The host's protocol: /cmd, /input, /stats, /events, the /stream socket, and the MCP timing tools,
    with the scene's ops on top. Topics arrive once `events_loop` runs (a Session starts it)."""

    def __init__(self, port, token, mcp_port=None):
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
        self.subdivision = 0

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

    def capture(self, path, timeout=600):
        """The converged still as a linear .hdr (read_hdr reads it, before tone mapping and any denoiser);
        returns the host's {samples, converged}. A view that stays under DLSS never converges: an error."""
        deadline = time.monotonic() + timeout
        while not self.cmd("render.status").get("converged"):
            if time.monotonic() > deadline:
                raise TimeoutError(f"the still did not converge in {timeout} s")
            time.sleep(0.05)
        return self.cmd("render.capture", {"path": str(Path(path).resolve()).replace("\\", "/")})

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

    # --- the scene's ops
    def _settled(self, answer, settle):
        """A command's answer once its job is done (and, with `settle`, every job it set off): the job's end state."""
        if not isinstance(answer, dict) or answer.get("job") is None:
            return answer
        done = self.wait_job(answer["job"])
        if settle:
            self.wait_jobs()
        return done

    def load(self, rel=None, *, path=None, prop=None, settle=True):
        """Opens a library file (`rel`) or one on disk (`path`): a figure or model is a new prop, whose id
        this returns; a wearable goes on `prop` (or the only figure), a preset applies to it (None).
        `settle`: also wait for what the load set off, a figure's own add-ons."""
        args = {"rel": rel} if rel is not None else {"path": str(path)}
        if prop is not None:
            args["prop"] = prop
        return (self._settled(self.cmd("load", args), settle) or {}).get("prop")

    def wear(self, prop, rel, settle=True):
        """Puts a library wearable on a figure; returns the job's end state."""
        return self._settled(self.cmd("wear", {"prop": prop, "rel": rel}), settle)

    def set_dial(self, prop, values, value=None):
        """A figure's dials: {name: value}, or one name and its value."""
        self.cmd("morph.set", {"prop": prop, "values": values if value is None else {values: value}})

    def pose(self, prop, values):
        """Bone channels, {"bone/kind/axis": value}: kind rotation (degrees), translation or scale."""
        self.cmd("pose.set", {"prop": prop, "values": values})

    def ride(self, prop, parent=None, bone=None):
        """Puts a prop on another (None: on nothing), on one of its bones when that is a figure (a hat
        on "head", the pose carrying it); it stays where it is in the world."""
        self.cmd("prop.set", {"prop": prop, "parent": parent, "bone": bone})

    def state(self, prop):
        """A figure's or model's part of a scene file, as scene.state gives it."""
        return self.cmd("scene.state", {"prop": prop})

    def undo(self):
        """Undoes the last step; returns its label (None when there was nothing to undo)."""
        return self._history("history.undo")

    def redo(self):
        return self._history("history.redo")

    def _history(self, name):
        answer = self.cmd(name) or {}
        if answer.get("job") is not None:  # a prop it puts back loads
            self.wait_job(answer["job"])
            self.wait_jobs()
        if answer.get("problems"):
            raise RuntimeError(f"{name} {answer.get('label')}: {'; '.join(map(str, answer['problems']))}")
        return answer.get("label")

    @contextlib.contextmanager
    def group(self, label):
        """What is done inside is one step of the history, `label`."""
        self.cmd("history.begin", {"label": label})
        try:
            yield
        finally:
            self.cmd("history.end")

    def scene_file(self):
        """The scene as the app's scene file records it (native/scene.ts nativeScene). The lighting and
        the Render tab's options are the app's: left out, a file opened keeps the app's own."""
        self.wait_jobs()
        time.sleep(0.2)  # the topics trail a command by a frame
        scene = self.topic("scene") or {}
        listed = scene.get("props") or {}
        order = [i for i in scene.get("order") or [] if i in listed] + [i for i in listed if i not in (scene.get("order") or [])]
        props = []
        for pid in order:
            p = listed[pid]
            t = p.get("transform") or {}
            out = {"id": pid, "kind": p.get("kind"), "name": p.get("name", p.get("kind")), "parent": p.get("parent"),
                   **({"bone": p["bone"]} if p.get("parent") and p.get("bone") else {}), "visible": p.get("visible", True),
                   "transform": {"t": _round3(t.get("t"), [0, 0, 0]), "r": [_round(n, 7) for n in t.get("r") or [0, 0, 0, 1]],
                                 "e": _round3(t.get("e"), [0, 0, 0]), "s": _round3(t.get("s"), [1, 1, 1])}}
            if out["kind"] in ("figure", "model"):
                host = self.state(pid)
                src = host.get("source") or {}
                if out["kind"] == "model":
                    fmt = src["path"].rsplit(".", 1)[-1].lower() if src.get("path") else "gltf"
                else:
                    fmt = "duf"
                out["source"] = {"path": src.get("path"), "rel": src.get("rel"), "format": fmt}
                materials = {k: {"edits": v} for k, v in (host.get("materials") or {}).items()}
                if out["kind"] == "figure":
                    f = {"worn": host.get("worn", []), "morphs": host.get("morphs", {}), "pose": host.get("pose", []),
                         "materials": materials, "materialPresets": host.get("materialPresets") or []}
                    for k in ("eyes", "skin", "makeup", "collision", "dforce", "dforceMode"):
                        if k in host:
                            f[k] = host[k]
                    out["figure"] = f
                else:
                    out["model"] = {"materials": materials}
            for k in ("camera", "light"):
                if p.get(k):
                    out[k] = p[k]
            props.append(out)
        cam = self.topic("camera") or {}
        free = cam.get("free") or cam
        render = self.topic("render") or {}
        return {"version": SCENE_VERSION, "app": "Figure Viewer", "subdivision": self.subdivision, "props": props,
                "view": {"active": cam.get("view") if cam.get("view") in listed else None,
                         "free": {"position": _round3(free.get("position"), [0, 1, 3]), "target": _round3(free.get("target"), [0, 1, 0]),
                                  "up": _round3(free.get("up"), [0, 1, 0]), "lens": {**DEFAULT_LENS, "focalLength": free.get("focalLength", cam.get("focalLength", 40))}}},
                "render": {"mode": "rtx" if render.get("mode") == "rtx" else "raster", "rtxSkinMode": render.get("skin", "volume")}}

    def save(self, path):
        """Writes the scene as an .fvscene the app opens (File > Open)."""
        path = Path(path)
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(json.dumps(self.scene_file(), indent=1), encoding="utf-8")
        return path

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
        import numpy as np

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
        self.mcp("initialize", {"protocolVersion": "2025-03-26", "capabilities": {}, "clientInfo": {"name": "fv.py", "version": "1"}})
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


class Session(Renderer):
    """A headless renderer of this session's own and the texture server it reads from.

    `logs`: a folder for native.log and texserve.log (default: a temp folder). `exe`: the renderer to
    run; it is copied beside the built one as `copy_name`, where the DLLs and shaders are, so a build
    can still link the real one while this runs. `roots`: the library folders (default: assets/daz and
    the app's library). `settings`: settings.apply's further values (maxTextureSize, subdivision, ...).
    `stream`: read the MJPEG stream (frames, last_jpeg); `mcp`: the timing tools."""

    def __init__(self, *, size=(1920, 1080), exe=EXE, logs=None, cache_dir=None, tex_cache=None, roots=None, settings=None,
                 stream=False, mcp=False, copy_name=None):
        super().__init__(free_port(), secrets.token_hex(16), free_port() if mcp else None)
        self.size, self.exe = tuple(size), Path(exe)
        self.logs = Path(logs) if logs else Path(os.environ.get("TEMP", ".")) / f"fv-session-{os.getpid()}"
        self.cache_dir = Path(cache_dir) if cache_dir else REPO / "output" / "fv" / "cache"
        self.tex_cache = Path(tex_cache) if tex_cache else ASSETS / ".cache" / "textures"
        if roots is None:
            app = json.loads(SETTINGS.read_text(encoding="utf-8")) if SETTINGS.exists() else {}
            roots = [str(ASSETS / "daz"), app.get("dazLibraryRoot") or str(ASSETS)]
        self.roots = [str(r) for r in roots]
        self.settings = dict(settings or {})
        self.subdivision = self.settings.get("subdivision", 0)
        self.stream, self.use_mcp = stream, mcp
        self.copy = BIN / (copy_name or f"vk_gltf_renderer_fv{os.getpid()}.exe")
        self.proc = self.texserve = None
        self.timing = {}

    def start(self):
        self.logs.mkdir(parents=True, exist_ok=True)
        self.cache_dir.mkdir(parents=True, exist_ok=True)
        tex_port, tex_token = free_port(), secrets.token_hex(16)
        self._tex_log = open(self.logs / "texserve.log", "w", encoding="utf-8")
        self.texserve = subprocess.Popen([str(TEXSERVE), str(tex_port), tex_token, str(self.tex_cache), *self.roots], stdout=self._tex_log, stderr=subprocess.STDOUT)
        shutil.copy2(self.exe, self.copy)
        self._native_log = open(self.logs / "native.log", "w", encoding="utf-8")
        args = [str(self.copy), "--headless", "--frames", "0", "--stream", "--streamPort", str(self.port), "--fvToken", self.token,
                "--size", str(self.size[0]), str(self.size[1]), "--cacheDir", str(self.cache_dir)]
        if self.use_mcp:
            args += ["--mcp", "--mcpPort", str(self.mcp_port)]
        t_launch = time.perf_counter()
        self.proc = subprocess.Popen(args + os.environ.get("FV_RENDERER_EXTRA_ARGS", "").split(),  # e.g. "--vvl 1" for the validation layers
                                     cwd=str(BIN), stdout=self._native_log, stderr=subprocess.STDOUT)
        for _ in range(600):
            try:
                self.stats()
                break
            except Exception:
                if self.proc.poll() is not None:
                    raise RuntimeError(f"the renderer exited with {self.proc.returncode}; see {self.logs / 'native.log'}")
                time.sleep(0.1)
        self.timing["startToStatsS"] = round(time.perf_counter() - t_launch, 2)
        threading.Thread(target=self.events_loop, daemon=True).start()
        if self.stream:
            threading.Thread(target=self.stream_loop, daemon=True).start()
            t_first = self.wait_frame_after(0, 15)
            self.timing["startToFirstFrameS"] = round(t_first - t_launch, 2) if t_first else None
        if self.use_mcp:
            self.mcp_init()
        self.cmd("settings.apply", {"libraryRoots": self.roots, "rootId": "r0", "texServer": f"http://127.0.0.1:{tex_port}/{tex_token}",
                                    "maxTextureSize": 4096, "subdivision": self.subdivision, **self.settings})
        return self

    def close(self):
        """A clean exit for the renderer, then the texture server goes; this session's own processes, by handle."""
        self.running = False
        if self.proc and self.proc.poll() is None:
            try:
                self.cmd("session.shutdown", timeout=10)
            except Exception:
                pass
            try:
                self.proc.wait(10)
            except subprocess.TimeoutExpired:
                self.proc.kill()
        if self.texserve and self.texserve.poll() is None:
            self.texserve.kill()
            self.texserve.wait(10)
        for f in (getattr(self, "_native_log", None), getattr(self, "_tex_log", None)):
            if f:
                f.close()
        for _ in range(20):
            try:
                self.copy.unlink(missing_ok=True)
                break
            except PermissionError:
                time.sleep(0.5)

    def __enter__(self):
        try:
            return self.start()
        except BaseException:
            self.close()
            raise

    def __exit__(self, *exc):
        self.close()
