"""The results page of the pipeline baseline runs: output/baseline/index.html.

Reads every output/baseline/<run>/results.json (what scripts/pipeline-baseline.py writes), reduces each
run to the numbers the page shows (the headline metrics of summary.md, the GPU timers, the [fv-time]
lines parsed into numbers), precomputes the frame differences between consecutive runs (a page opened
from file:// cannot read its images into a canvas), and writes one self-contained HTML file from the
template next to this script. The harness calls it after every run; run it by hand after editing the
template:

    python -I scripts/baseline-report.py [--base output/baseline] [--diff RUN_A RUN_B] [--no-diffs] [--open]
"""
import argparse
import json
import os
import re
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
TEMPLATE = Path(__file__).with_name("baseline-report.html")
DEFAULT_BASE = REPO / "output" / "baseline"
DIFF_WIDTH = 960
DIFF_GAIN = 8  # the heatmap shows the per-pixel difference times this, clamped
CAVEAT_BEFORE = "2026-10-25T10:00:00"  # runs before this measured a torso crop (a camera race)
KNOWN_IMAGES = ["raster", "rtx", "rtx-moving", "rtx-still", "raster-dial", "raster-bone", "rtx-dial", "rtx-bone"]


# ----------------------------------------------------------------------------- reading results.json

def num(v):
    return v if isinstance(v, (int, float)) and not isinstance(v, bool) else None


def g(d, *keys):
    """A number at a path, or None: results.json of different ages and modes lack keys."""
    for k in keys:
        if not isinstance(d, dict):
            return None
        d = d.get(k)
    return num(d)


def gv(d, *keys, default=None):
    for k in keys:
        if not isinstance(d, dict):
            return default
        d = d.get(k)
    return default if d is None else d


def tm(r, *path):
    """The median of a GPU timer: tm(r, 'rtx', 'orbitMoving', 'Frame')."""
    *block, name = path
    return g(r, *block, "timers", name, "median")


def trace_ms(r, *block):
    """The path trace's median under whichever technique ran: 'Path Trace (RTX)' or '(RQ)'."""
    v = tm(r, *block, "Path Trace (RTX)")
    return v if v is not None else tm(r, *block, "Path Trace (RQ)")


DIAL_RE = re.compile(
    r"dial: (\d+) steps, setMany ([\d.]+) ms mean, ([\d.]+) max"
    r"(?:; (\d+) pose steps, poseSet ([\d.]+) ms mean)?"
    r".*?applyMesh ([\d.]+) ms mean, ([\d.]+) max(?: \((\d+) uploads, (\d+) whole meshes, (\d+) vertices\))?")
ACCUM_RE = re.compile(r"\[fv-time\] ([\w.]+): (\d+) calls, ([\d.]+) ms mean, ([\d.]+) max")
SCENE_MEM_RE = re.compile(r"GPU memory: scene ([\d.]+) MB")
# a scope line: "[fv-time] <two spaces per depth><name> <ms> ms"; children print before their parent
SCOPE_RE = re.compile(r"\[fv-time\] ( *)(.*?) ([\d.]+) ms\s*$")
TEX_RE = re.compile(r"textures: (\d+) decoded, (\d+) adopted, decode ([\d.]+) ms, upload ([\d.]+) ms(?:, (\d+) prefetched)?")
# the sizes of the scene a compose loaded, one line per compose (renderer createVulkanScene)
COUNTS_RE = re.compile(r"scene counts: (.*)$")
COUNT_KEYS = {"render nodes": "renderNodes", "TLAS instances": "tlasInstances", "BLASes": "blases", "render primitives": "renderPrimitives",
              "materials": "materials", "texture infos": "textureInfos", "textures": "textures", "samplers": "samplers",
              "BLAS scratch bytes": "blasScratchBytes"}
PARSE_RE = re.compile(r"^parse \d+ MB$")
CACHED_RE = re.compile(r"^cached \d+ MB$")  # read from the parsed-file cache instead
WEAR_SLUGS = [("SITB", "outfit"), ("Bob Hair", "hair")]  # the harness scene's wears; the rest sum under "addons"
COMMIT_CHILDREN = {"other dials", "followers and own morphs", "flush", "list own morphs", "addFollower", "adjustment dials"}
# the GPU times of a load's BLAS and TLAS builds, read back inside the render thread's drain
DRAIN_CHILDREN = {"GPU BLAS build", "GPU TLAS build"}


def scope_blocks(lines):
    """The depth-0 scopes in order, each with its children (depth, name, ms, extra) and any texture stats line."""
    blocks, pending = [], []
    for line in lines:
        if DIAL_RE.search(line) or ACCUM_RE.search(line):
            continue
        tex = TEX_RE.search(line)
        if tex:
            pending.append((1, "textures", None, {"decoded": int(tex.group(1)), "adopted": int(tex.group(2)),
                                                  "decodeMs": float(tex.group(3)), "uploadMs": float(tex.group(4)),
                                                  "prefetched": int(tex.group(5) or 0)}))
            continue
        counts = COUNTS_RE.search(line)
        if counts:
            pending.append((1, "counts", None, {COUNT_KEYS[k]: int(n) for n, k in
                                                (part.strip().split(" ", 1) for part in counts.group(1).split(",")) if k in COUNT_KEYS}))
            continue
        m = SCOPE_RE.search(line)
        if not m:
            continue
        depth, name, ms = len(m.group(1)) // 2, m.group(2), float(m.group(3))
        if depth == 0:
            # depth is per thread: the render thread's commitWear prints at depth 0 in the middle of the
            # worker's wear, so it takes only its own children and leaves the worker's for the wear line
            own = COMMIT_CHILDREN if name.startswith(("commitWear ", "wearBase copy")) else DRAIN_CHILDREN if name == "drain load pipeline" else None
            if own is not None:
                mine = [c for c in pending if c[1] in own]
                pending = [c for c in pending if c[1] not in own]
                blocks.append({"name": name, "ms": ms, "children": mine})
                continue
            blocks.append({"name": name, "ms": ms, "children": pending})
            pending = []
        else:
            pending.append((depth, name, ms, None))
    return blocks


def load_metrics(blocks):
    """The Load metrics of a run from its scope blocks: per wear (slug) the worker and render-thread parts."""
    def child(block, name):
        vals = [c[2] for c in block["children"] if c[2] is not None and c[1] == name]
        return vals[0] if vals else None

    def parse_total(block, regex=PARSE_RE):
        vals = [c[2] for c in block["children"] if c[2] is not None and regex.match(c[1])]
        return sum(vals) if vals else None

    def add(d, key, v):
        if v is not None:
            d[key] = d.get(key, 0.0) + v

    def drain_after(j):
        """The renderer's wait for the GPU work the compose at block j enqueued ("drain load pipeline",
        a depth-0 scope of its own on the frame that composed), before the next compose."""
        for b in blocks[j + 1:]:
            if b["name"].startswith("compose "):
                return None
            if b["name"] == "drain load pipeline":
                return b
        return None

    def add_gpu_builds(d, j):
        """The drain after the compose at block j, and the GPU's own time on its BLAS and TLAS builds."""
        drain = drain_after(j)
        if drain:
            add(d, "gpuBuildWaitMs", drain["ms"])
            add(d, "gpuBlasMs", child(drain, "GPU BLAS build"))
            add(d, "gpuTlasMs", child(drain, "GPU TLAS build"))

    out = {}
    wears = [(i, b) for i, b in enumerate(blocks) if b["name"].startswith("wear ") and not b["name"].startswith("wear summary")]
    composes = [(i, b) for i, b in enumerate(blocks) if b["name"].startswith("compose ")]
    wear_index = {i for i, _ in wears}
    render_all = 0.0
    for i, b in wears:
        label = b["name"][5:]
        slug = next((s for key, s in WEAR_SLUGS if key in label), "addons")
        d = out.setdefault(slug, {"wallMs": 0.0, "count": 0})
        d["count"] += 1
        d["wallMs"] += b["ms"]
        add(d, "parseMs", parse_total(b))
        add(d, "cachedMs", parse_total(b, CACHED_RE))
        for key, name in (("bindMs", "bindToSurface"), ("strandsMs", "strand directions"), ("wearBaseMs", "wearBase (render thread)"),
                          ("commitMs", "commit (render thread)"), ("loadDsonMs", "loadDson"), ("followersMs", "followers and own morphs"),
                          ("decodeTexturesMs", "decode textures")):
            add(d, key, child(b, name))
        render_all += (child(b, "wearBase (render thread)") or 0) + (child(b, "commit (render thread)") or 0)
        # the composition that followed this wear; a batch of add-ons composes once, after its last wear
        nxt = next(((j, c) for j, c in composes if j > i and "Wearing" in c["name"]), None)
        if nxt and not any(i < k < nxt[0] for k in wear_index):
            c = nxt[1]
            add(d, "composeMs", c["ms"])
            add_gpu_builds(d, nxt[0])
            for key, name in (("buildWaitMs", "buildGltf wait"), ("mergeMs", "merge"), ("loadModelMs", "loadModel"), ("tangentsMs", "tangents"),
                              ("blasMs", "BLAS record"), ("tlasMs", "TLAS record"), ("attachMs", "attach"), ("parseSceneMs", "parseScene")):
                add(d, key, child(c, name))
            tex = next((x[3] for x in c["children"] if x[1] == "textures"), None)
            if tex:
                d["texDecoded"], d["texAdopted"], d["texDecodeMs"] = tex["decoded"], tex["adopted"], tex["decodeMs"]
                d["texPrefetched"], d["texUploadMs"] = tex["prefetched"], tex["uploadMs"]
    for slug, d in out.items():
        d["renderThreadMs"] = d.get("wearBaseMs", 0.0) + d.get("commitMs", 0.0) + d.get("composeMs", 0.0)
    for _, c in composes:
        if "Wearing" in c["name"]:
            render_all += c["ms"]
    out["renderThreadAllWearsMs"] = render_all if wears else None
    # the whole scene's sizes, from the last compose that loaded one
    out["counts"] = next((x[3] for _, c in reversed(composes) for x in c["children"] if x[1] == "counts"), None)
    fig = next((b for b in blocks if b["name"].startswith("Figure::load")), None)
    if fig:
        out["figure"] = {"wallMs": fig["ms"], "parseMs": parse_total(fig), "cachedMs": parse_total(fig, CACHED_RE), "loadDsonMs": child(fig, "loadDson"),
                         "indexMorphsMs": child(fig, "index morphs"), "characterDialsMs": child(fig, "character dials")}
        first = next(((j, c) for j, c in composes if "Adding" in c["name"]), None)
        if first:
            j, first = first
            out["figure"]["composeMs"] = first["ms"]
            add_gpu_builds(out["figure"], j)
            out["figure"]["loadModelMs"] = child(first, "loadModel")
            out["figure"]["tangentsMs"] = child(first, "tangents")
    return out


def parse_fv(lines):
    """The [fv-time] lines as numbers: the dial lines step-weighted, the accumulators' last line each."""
    dial_lines, accum, raw_dial, raw_acc = [], {}, [], []
    for line in lines:
        m = DIAL_RE.search(line)
        if m:
            steps = int(m.group(1))
            dial_lines.append({
                "steps": steps, "setMany": float(m.group(2)), "setManyMax": float(m.group(3)),
                "poseSteps": int(m.group(4)) if m.group(4) else 0, "poseSet": float(m.group(5)) if m.group(5) else None,
                "applyMesh": float(m.group(6)), "applyMeshMax": float(m.group(7)),
                "uploads": int(m.group(8)) if m.group(8) else None})
            if steps > 0:
                raw_dial.append(line.strip())
            continue
        m = ACCUM_RE.search(line)
        if m:
            accum[m.group(1)] = {"calls": int(m.group(2)), "meanMs": float(m.group(3)), "maxMs": float(m.group(4))}
            raw_acc.append(line.strip())

    def weighted(rows):
        rows = [d for d in rows if d["steps"] > 0]
        if not rows:
            return None
        n = sum(d["steps"] for d in rows)
        out = {"steps": n, "lines": len(rows),
               "setManyMs": sum(d["setMany"] * d["steps"] for d in rows) / n,
               "setManyMaxMs": max(d["setManyMax"] for d in rows),
               "applyMeshMs": sum(d["applyMesh"] * d["steps"] for d in rows) / n,
               "applyMeshMaxMs": max(d["applyMeshMax"] for d in rows)}
        ups = [d for d in rows if d["uploads"] is not None]
        out["uploadsPerStep"] = sum(d["uploads"] for d in ups) / sum(d["steps"] for d in ups) if ups else None
        return out

    pose = [d for d in dial_lines if d["poseSteps"] > 0 and d["poseSet"] is not None]
    pose_ms = sum(d["poseSet"] * d["poseSteps"] for d in pose) / sum(d["poseSteps"] for d in pose) if pose else None
    blocks = scope_blocks(lines)
    tops = [f"{b['name']} {b['ms']:.1f} ms" for b in blocks if b["name"].startswith(("wear ", "compose ", "Figure::load"))]
    return {"dial": weighted(dial_lines),
            "dialPlateau": weighted([d for d in dial_lines if d["steps"] >= 10]),
            "poseSetMs": pose_ms,
            "accum": accum,
            "load": load_metrics(blocks),
            "raw": raw_dial[-6:] + raw_acc[-6:] + tops[-12:],
            "count": len(lines)}


def classify_kind(r):
    rtx, ras = gv(r, "rtx", default={}), gv(r, "raster", default={})
    rtx_orbit, ras_orbit = isinstance(rtx, dict) and "orbitMoving" in rtx, isinstance(ras, dict) and "orbit" in ras
    drags = (isinstance(rtx, dict) and "drags" in rtx) or (isinstance(ras, dict) and "drags" in ras)
    if rtx_orbit and ras_orbit:
        return "full"
    if rtx_orbit:
        return "rtx-only" if ("latencyMoving" in rtx or "drags" in rtx) else "quick"
    if ras_orbit:
        return "raster-only"
    if drags:
        return "drags"
    return "failed"


def classify_view(r, stamp):
    focal = g(r, "cameraTopic", "focalLength")
    if focal is not None:
        return "scene" if abs(focal - 85) < 1 else "frame" if abs(focal - 40) < 1 else f"{focal:g} mm"
    return "torso-race" if stamp < CAVEAT_BEFORE else "unknown"


def parse_commit(s):
    if not isinstance(s, str) or not s.strip():
        return None
    parts = s.strip().split(" ", 4)  # "%h %ci %s" -> hash, date, time, zone, subject
    if len(parts) < 5:
        return {"hash": parts[0], "date": "", "subject": " ".join(parts[1:])}
    return {"hash": parts[0], "date": f"{parts[1]} {parts[2]}", "subject": parts[4]}


# ----------------------------------------------------------------------------- the metric table

def drag(view, kind, prefix, label):
    """The metrics of one drag (view 'raster'|'rtx', kind 'dial'|'bone')."""
    group = "Dial drag" if kind == "dial" else "Bone drag"
    b = (view, "drags", kind)
    return [
        (f"{prefix}.clientFps", group, f"{label}: stream frames/s", "fps", True, lambda r, fv, b=b: g(r, *b, "stats", "clientFramesPerS"), 1),
        (f"{prefix}.rendererFps", group, f"{label}: renderer frames/s", "fps", True, lambda r, fv, b=b: g(r, *b, "stats", "fps"), 1),
        (f"{prefix}.frameMs", group, f"{label}: GPU frame", "ms", False, lambda r, fv, b=b: tm(r, *b, "Frame"), 1),
        (f"{prefix}.reconcileMs", group, f"{label}: live edit reconcile", "ms", False, lambda r, fv, b=b: tm(r, *b, "Live edit reconcile"), 2),
        (f"{prefix}.morphSkinMs", group, f"{label}: morph or skin", "ms", False, lambda r, fv, b=b: tm(r, *b, "Morph or Skin"), 2),
        (f"{prefix}.asUpdateMs", group, f"{label}: AS update", "ms", False, lambda r, fv, b=b: tm(r, *b, "AS update"), 2),
        (f"{prefix}.liveEditMs", group, f"{label}: live vertex edits", "ms", False, lambda r, fv, b=b: tm(r, *b, "Live vertex edits"), 2),
        (f"{prefix}.cpuPct", group, f"{label}: renderer CPU", "% core", False, lambda r, fv, b=b: g(r, *b, "stats", "cpuPercentOfOneCore"), 0),
    ]


def wears_total(r):
    w = gv(r, "scene", "wears", default=None)
    if not isinstance(w, list):
        return None
    vals = [num(x.get("s")) for x in w if isinstance(x, dict)]
    return sum(v for v in vals if v is not None) if vals else None


def fv_dial(key, plateau=False):
    def f(r, fv):
        d = fv.get("dialPlateau" if plateau else "dial")
        return d.get(key) if isinstance(d, dict) else None
    return f


def fv_acc(name):
    return lambda r, fv: g(fv, "accum", name, "meanMs")


METRICS = [
    # id, group, label, unit, higherIsBetter (None: neutral), extractor(raw, fv), digits
    ("rtxMov.clientFps", "RTX moving", "Stream frames/s while orbiting", "fps", True, lambda r, fv: g(r, "rtx", "orbitMoving", "stats", "clientFramesPerS"), 1),
    ("rtxMov.rendererFps", "RTX moving", "Renderer frames/s while orbiting", "fps", True, lambda r, fv: g(r, "rtx", "orbitMoving", "stats", "fps"), 1),
    ("rtxMov.frameMs", "RTX moving", "GPU frame, median", "ms", False, lambda r, fv: tm(r, "rtx", "orbitMoving", "Frame"), 1),
    ("rtxMov.ptMs", "RTX moving", "Path trace, median", "ms", False, lambda r, fv: trace_ms(r, "rtx", "orbitMoving"), 1),
    ("rtxMov.dlssMs", "RTX moving", "DLSS, median", "ms", False, lambda r, fv: tm(r, "rtx", "orbitMoving", "DLSS"), 1),
    ("rtxMov.encodeMs", "RTX moving", "Encode", "ms", False, lambda r, fv: g(r, "rtx", "orbitMoving", "stats", "encodeMs"), 1),
    ("rtxMov.cpuPct", "RTX moving", "Renderer CPU while orbiting", "% core", False, lambda r, fv: g(r, "rtx", "orbitMoving", "stats", "cpuPercentOfOneCore"), 0),
    ("rtxMov.latencyMs", "RTX moving", "Input to frame, median", "ms", False, lambda r, fv: g(r, "rtx", "latencyMoving", "medianMs"), 1),
    ("rtx.enterS", "RTX moving", "Entering RTX", "s", False, lambda r, fv: g(r, "rtx", "enterRtxS"), 2),

    ("still.firstFrameS", "RTX still", "First frame after the stop", "s", False, lambda r, fv: g(r, "rtx", "still", "firstFrameS"), 2),
    ("still.refiningOnS", "RTX still", "Refining on", "s", False, lambda r, fv: g(r, "rtx", "still", "refiningOnS"), 2),
    ("still.refiningOffS", "RTX still", "Refining off (the still is done)", "s", False, lambda r, fv: g(r, "rtx", "still", "refiningOffS"), 2),
    ("still.lastFrameS", "RTX still", "Last frame sent", "s", False, lambda r, fv: g(r, "rtx", "still", "lastFrameS"), 2),
    ("still.framesSent", "RTX still", "Frames sent during the still", "", None, lambda r, fv: g(r, "rtx", "still", "framesSent"), 0),
    ("still.frameMs", "RTX still", "GPU frame while refining, median", "ms", False, lambda r, fv: tm(r, "rtx", "still", "Frame"), 1),
    ("still.ptMs", "RTX still", "Path trace while refining, median", "ms", False, lambda r, fv: trace_ms(r, "rtx", "still"), 1),
    ("still.idleCpuPct", "RTX still", "Idle CPU, converged", "% core", False, lambda r, fv: g(r, "rtx", "idleConverged", "cpuPercentOfOneCore"), 0),
    ("still.idleRenderedPerS", "RTX still", "Idle frames rendered/s", "/s", False, lambda r, fv: g(r, "rtx", "idleConverged", "renderedPerS"), 1),
    ("still.idleEncodedPerS", "RTX still", "Idle frames encoded/s", "/s", False, lambda r, fv: g(r, "rtx", "idleConverged", "encodedPerS"), 1),
    ("still.encodeMs", "RTX still", "Encode, still quality", "ms", False, lambda r, fv: g(r, "rtx", "idleConverged", "encodeMs"), 1),
    ("still.latencyMs", "RTX still", "Input to frame from a still, median", "ms", False, lambda r, fv: g(r, "rtx", "latencyFromStill", "medianMs"), 1),
    ("firstSwitch.lastFrameS", "RTX still", "First still after launch, last frame", "s", None, lambda r, fv: g(r, "rtx", "firstStillSwitch", "lastFrameS"), 2),

    ("ras.clientFps", "Real-time", "Stream frames/s while orbiting", "fps", True, lambda r, fv: g(r, "raster", "orbit", "stats", "clientFramesPerS"), 1),
    ("ras.rendererFps", "Real-time", "Renderer frames/s while orbiting", "fps", True, lambda r, fv: g(r, "raster", "orbit", "stats", "fps"), 1),
    ("ras.frameMs", "Real-time", "GPU frame, median", "ms", False, lambda r, fv: tm(r, "raster", "orbit", "Frame"), 1),
    ("ras.rasterMs", "Real-time", "Raster pass, median", "ms", False, lambda r, fv: tm(r, "raster", "orbit", "Raster"), 1),
    ("ras.encodeMs", "Real-time", "Encode", "ms", False, lambda r, fv: g(r, "raster", "orbit", "stats", "encodeMs"), 1),
    ("ras.cpuPct", "Real-time", "Renderer CPU while orbiting", "% core", False, lambda r, fv: g(r, "raster", "orbit", "stats", "cpuPercentOfOneCore"), 0),
    ("ras.idleCpuPct", "Real-time", "Idle CPU", "% core", False, lambda r, fv: g(r, "raster", "idle", "cpuPercentOfOneCore"), 0),
    ("ras.idleRenderedPerS", "Real-time", "Idle frames rendered/s", "/s", False, lambda r, fv: g(r, "raster", "idle", "renderedPerS"), 1),
    ("ras.latencyMs", "Real-time", "Input to frame, median", "ms", False, lambda r, fv: g(r, "raster", "latency", "medianMs"), 1),

    *drag("raster", "dial", "rasDial", "Real-time"),
    *drag("rtx", "dial", "rtxDial", "RTX"),
    ("rtxDial.holdQuietS", "Dial drag", "RTX: the held dial's still, quiet after", "s", False, lambda r, fv: g(r, "rtx", "drags", "dialHold", "quietS"), 2),
    *drag("raster", "bone", "rasBone", "Real-time"),
    *drag("rtx", "bone", "rtxBone", "RTX"),

    ("fv.setManyMs", "CPU-side dial", "setMany per dial step (step-weighted)", "ms", False, fv_dial("setManyMs"), 1),
    ("fv.setManyPlateauMs", "CPU-side dial", "setMany per dial step (plateau lines)", "ms", False, fv_dial("setManyMs", True), 1),
    ("fv.setManyMaxMs", "CPU-side dial", "setMany, worst step", "ms", False, fv_dial("setManyMaxMs"), 1),
    ("fv.applyMeshMs", "CPU-side dial", "applyMesh per frame (step-weighted)", "ms", False, fv_dial("applyMeshMs"), 1),
    ("fv.uploadsPerStep", "CPU-side dial", "Vertex uploads per dial step", "", None, fv_dial("uploadsPerStep"), 1),
    ("fv.poseSetMs", "CPU-side dial", "pose.set per pose step", "ms", False, lambda r, fv: fv.get("poseSetMs"), 2),
    ("fv.acc.driver.applyWeights", "CPU-side dial", "driver.applyWeights, mean", "ms", False, fv_acc("driver.applyWeights"), 1),
    ("fv.acc.driver.run", "CPU-side dial", "driver.run (the formula graph), mean", "ms", False, fv_acc("driver.run"), 2),
    ("fv.acc.morph.deltas", "CPU-side dial", "morph.deltas, mean per mesh", "ms", False, fv_acc("morph.deltas"), 2),
    ("fv.acc.morph.weld.full", "CPU-side dial", "morph.weld.full, mean per mesh", "ms", False, fv_acc("morph.weld.full"), 2),
    ("fv.acc.morph.weld.partial", "CPU-side dial", "morph.weld.partial, mean per mesh", "ms", False, fv_acc("morph.weld.partial"), 2),
    ("fv.acc.pose.setMany", "CPU-side dial", "pose.setMany, mean", "ms", False, fv_acc("pose.setMany"), 2),
    ("fv.acc.pose.rebind", "CPU-side dial", "pose.rebind, mean", "ms", False, fv_acc("pose.rebind"), 2),

    ("mem.gpuSceneMB", "Memory", "Scene GPU memory (renderer log)", "MB", False, lambda r, fv: None, 1),  # filled from native.log
    ("mem.gpuAfterLoadMB", "Memory", "GPU used after load", "MB", False, lambda r, fv: g(r, "gpuAfterLoad"), 0),
    ("mem.gpuEndMB", "Memory", "GPU used at the end", "MB", False, lambda r, fv: g(r, "gpuEnd"), 0),
    ("mem.gpuBeforeMB", "Memory", "GPU used before launch (other processes)", "MB", None, lambda r, fv: g(r, "gpuBefore", "usedMB"), 0),
    ("mem.rendererRssMB", "Memory", "Renderer working set", "MB", False, lambda r, fv: g(r, "rendererMemoryMB"), 0),

    # the wears of the harness scene, from the [fv-time] scope tree: the worker's parts against the render thread's
    *[(f"load.{slug}.{key}", "Load", f"{label}: {text}", unit, better, (lambda slug, key: lambda r, fv: g(fv, "load", slug, key))(slug, key), digits)
      for slug, label in (("hair", "Hair wear"), ("outfit", "Outfit wear"), ("addons", "Add-on wears"))
      for key, text, unit, better, digits in (
          ("wallMs", "wall time", "ms", False, 0), ("parseMs", "DSON parse", "ms", False, 0), ("cachedMs", "DSON read from the parsed cache", "ms", False, 0),
          ("loadDsonMs", "loadDson", "ms", False, 0),
          ("bindMs", "bind to surface", "ms", False, 0), ("strandsMs", "strand directions", "ms", False, 0),
          ("renderThreadMs", "render thread (wearBase + commit + compose)", "ms", False, 0),
          ("wearBaseMs", "wearBase hop", "ms", False, 0), ("commitMs", "commit", "ms", False, 0), ("followersMs", "followers and own morphs", "ms", False, 0),
          ("composeMs", "compose", "ms", False, 0), ("gpuBuildWaitMs", "GPU builds after the compose (drain load pipeline)", "ms", False, 0),
          ("gpuBlasMs", "GPU BLAS build", "ms", False, 1), ("gpuTlasMs", "GPU TLAS build", "ms", False, 2),
          ("buildWaitMs", "compose: buildGltf wait", "ms", False, 0), ("mergeMs", "compose: merge", "ms", False, 0),
          ("loadModelMs", "compose: loadModel", "ms", False, 0), ("parseSceneMs", "loadModel: parseScene", "ms", False, 0), ("tangentsMs", "loadModel: tangents", "ms", False, 0),
          ("blasMs", "loadModel: BLAS record", "ms", False, 0), ("tlasMs", "loadModel: TLAS record", "ms", False, 0), ("attachMs", "compose: attach", "ms", False, 0),
          ("texDecodeMs", "loadModel: texture decode", "ms", False, 0), ("texUploadMs", "loadModel: texture upload", "ms", False, 0),
          ("decodeTexturesMs", "worker: texture decode", "ms", None, 0),
          ("texDecoded", "textures decoded", "", None, 0), ("texPrefetched", "textures prefetched", "", None, 0), ("texAdopted", "textures adopted", "", None, 0))],
    ("load.renderThreadAllWearsMs", "Load", "Render thread, all wears", "ms", False, lambda r, fv: g(fv, "load", "renderThreadAllWearsMs"), 0),
    ("load.figure.wallMs", "Load", "Figure load (library)", "ms", False, lambda r, fv: g(fv, "load", "figure", "wallMs"), 0),
    ("load.figure.parseMs", "Load", "Figure load: DSON parse", "ms", False, lambda r, fv: g(fv, "load", "figure", "parseMs"), 0),
    ("load.figure.cachedMs", "Load", "Figure load: DSON read from the parsed cache", "ms", False, lambda r, fv: g(fv, "load", "figure", "cachedMs"), 0),
    ("load.figure.indexMorphsMs", "Load", "Figure load: index morphs", "ms", False, lambda r, fv: g(fv, "load", "figure", "indexMorphsMs"), 0),
    ("load.figure.characterDialsMs", "Load", "Figure load: character dials", "ms", False, lambda r, fv: g(fv, "load", "figure", "characterDialsMs"), 0),
    ("load.figure.composeMs", "Load", "Figure's first compose", "ms", False, lambda r, fv: g(fv, "load", "figure", "composeMs"), 0),
    ("load.figure.gpuBuildWaitMs", "Load", "Figure's first compose: GPU builds after it", "ms", False, lambda r, fv: g(fv, "load", "figure", "gpuBuildWaitMs"), 0),
    ("load.figure.gpuBlasMs", "Load", "Figure's first compose: GPU BLAS build", "ms", False, lambda r, fv: g(fv, "load", "figure", "gpuBlasMs"), 1),
    ("load.figure.gpuTlasMs", "Load", "Figure's first compose: GPU TLAS build", "ms", False, lambda r, fv: g(fv, "load", "figure", "gpuTlasMs"), 2),
    ("load.figure.tangentsMs", "Load", "Figure's first compose: tangents", "ms", False, lambda r, fv: g(fv, "load", "figure", "tangentsMs"), 0),
    ("load.figureS", "Load", "Figure load (harness)", "s", False, lambda r, fv: g(r, "scene", "loadFigureS"), 2),
    ("load.withAddOnsS", "Load", "Figure with its add-ons", "s", False, lambda r, fv: g(r, "scene", "loadWithAddOnsS"), 2),
    ("load.wearsTotalS", "Load", "Wears, total", "s", False, lambda r, fv: wears_total(r), 2),
    ("load.startToFirstFrameS", "Load", "Launch to first frame", "s", False, lambda r, fv: g(r, "startToFirstFrameS"), 2),
    ("scene.triangles", "Load", "Triangles in the scene", "", None, lambda r, fv: g(r, "sceneStats", "triangles"), 0),
    *[(f"scene.{key}", "Load", f"Scene at the last compose: {text}", "", None, (lambda key: lambda r, fv: g(fv, "load", "counts", key))(key), 0)
      for text, key in COUNT_KEYS.items()],
]
GROUPS = ["RTX moving", "RTX still", "Real-time", "Dial drag", "Bone drag", "CPU-side dial", "Memory", "Load"]

TIMER_VIEWS = {  # view -> the block whose timers it shows
    "rtxMoving": ("rtx", "orbitMoving"), "rtxStill": ("rtx", "still"), "raster": ("raster", "orbit"),
    "rasterDial": ("raster", "drags", "dial"), "rasterBone": ("raster", "drags", "bone"),
    "rtxDial": ("rtx", "drags", "dial"), "rtxBone": ("rtx", "drags", "bone"),
}


# ----------------------------------------------------------------------------- one run

def image_list(folder):
    images, extra = [], []
    for f in sorted(os.listdir(folder)):
        if not f.lower().endswith((".jpg", ".png")):
            continue
        stem = f[:-4]
        if stem in KNOWN_IMAGES:
            size = None
            try:
                from PIL import Image
                with Image.open(folder / f) as im:
                    size = im.size
            except Exception:
                pass
            images.append({"name": stem, "file": f, "w": size[0] if size else None, "h": size[1] if size else None,
                           "bytes": (folder / f).stat().st_size})
        else:
            extra.append(f)
    return images, extra


def load_run(folder):
    run_id = folder.name
    stamp = f"{run_id[0:4]}-{run_id[4:6]}-{run_id[6:8]}T{run_id[9:11]}:{run_id[11:13]}:{run_id[13:15]}" if len(run_id) >= 15 else run_id
    tag = run_id[16:] if len(run_id) > 16 else ""
    base = {"id": run_id, "stamp": stamp, "tag": tag, "family": tag.split("-")[0] if tag else "", "kind": "failed",
            "view": "unknown", "metrics": {}, "timers": {}, "fv": {}, "images": [], "extraFiles": [], "error": None}
    try:
        raw = json.loads((folder / "results.json").read_text(encoding="utf-8"))
    except Exception as e:  # a run that died before writing, or a truncated file
        base["error"] = f"results.json: {e}"
        return base
    fv = parse_fv(raw.get("fvTime") or [])
    scene_mb = None
    try:
        text = (folder / "native.log").read_text(encoding="utf-8", errors="replace")
        hits = SCENE_MEM_RE.findall(text)
        scene_mb = float(hits[-1]) if hits else None
    except OSError:
        pass
    metrics = {}
    for mid, _group, _label, _unit, _better, extract, _digits in METRICS:
        try:
            v = extract(raw, fv)
        except Exception:
            v = None
        metrics[mid] = round(v, 4) if isinstance(v, float) else v
    metrics["mem.gpuSceneMB"] = scene_mb
    timers = {}
    for view, path in TIMER_VIEWS.items():
        block = gv(raw, *path, "timers", default=None)
        if view == "rtxStill" and not block:
            block = gv(raw, "rtx", "stillTimers", default=None)  # the first run's shape
        if isinstance(block, dict) and block:
            timers[view] = {name: round(t["median"], 3) for name, t in block.items()
                            if isinstance(t, dict) and num(t.get("median")) is not None}
    images, extra = image_list(folder)
    other = raw.get("otherProcesses") or []
    base.update({
        "kind": classify_kind(raw),
        "view": classify_view(raw, stamp),
        "commit": parse_commit(raw.get("rendererCommit")),
        "exeMtime": gv(raw, "exe", "mtime"),
        "size": raw.get("size"),
        "renderSettings": raw.get("renderSettings") or {},
        "params": gv(raw, "rtx", "params", default=None),
        "otherProcesses": [p.get("name", "?") for p in other if isinstance(p, dict)],
        "sceneStats": raw.get("sceneStats") or {},
        "wardrobe": raw.get("wardrobe") or [],
        "dragTargets": raw.get("dragTargets") or {},
        "load": {"figureS": g(raw, "scene", "loadFigureS"), "withAddOnsS": g(raw, "scene", "loadWithAddOnsS"),
                 "wears": [{"label": w.get("label"), "s": num(w.get("s"))} for w in (gv(raw, "scene", "wears", default=[]) or []) if isinstance(w, dict)]},
        "gpu": {"beforeMB": g(raw, "gpuBefore", "usedMB"), "afterLoadMB": g(raw, "gpuAfterLoad"), "endMB": g(raw, "gpuEnd"), "sceneMB": scene_mb},
        "rendererMemoryMB": g(raw, "rendererMemoryMB"),
        "startToFirstFrameS": g(raw, "startToFirstFrameS"),
        "textureRequests": raw.get("textureRequests"),
        "pipelineLog": (raw.get("pipelineLog") or [])[:20],
        "cameraTopic": raw.get("cameraTopic"),
        "metrics": metrics, "timers": timers, "fv": fv, "images": images, "extraFiles": extra,
    })
    return base


# ----------------------------------------------------------------------------- frame differences

def diff_pair(base, a, b, name, out_dir):
    """Mean/max/share-over-8 of the RGB difference of two runs' frame, both scaled to DIFF_WIDTH, and the heatmap PNG."""
    import numpy as np
    from PIL import Image
    pa, pb = base / a / f"{name}.jpg", base / b / f"{name}.jpg"
    with Image.open(pa) as ia, Image.open(pb) as ib:
        ha, hb = round(DIFF_WIDTH * ia.height / ia.width), round(DIFF_WIDTH * ib.height / ib.width)
        if ha != hb:
            return {"error": f"aspect differs ({ia.size} vs {ib.size})"}
        A = np.asarray(ia.convert("RGB").resize((DIFF_WIDTH, ha), Image.BOX), dtype=np.int16)
        B = np.asarray(ib.convert("RGB").resize((DIFF_WIDTH, hb), Image.BOX), dtype=np.int16)
    d = np.abs(A - B)
    per_pixel = d.max(axis=2)
    png = f"{a}__{b}__{name}.png"
    heat = ramp(np.clip(per_pixel.astype(np.float32) * DIFF_GAIN / 255.0, 0, 1))
    out_dir.mkdir(parents=True, exist_ok=True)
    Image.fromarray(heat).save(out_dir / png, optimize=True)
    return {"meanAbs": round(float(d.mean()), 3), "maxAbs": int(d.max()), "pctOver8": round(float((per_pixel > 8).mean() * 100), 3),
            "png": f"_report/diff/{png}", "width": DIFF_WIDTH}


def ramp(v):
    """A single-hue ramp for the heatmap: near-black through the page's blue to white (the same stops as the page's canvas path)."""
    import numpy as np
    stops = np.array([[17, 17, 16], [16, 66, 129], [57, 135, 229], [205, 226, 251], [255, 255, 255]], dtype=np.float32)
    pos = np.array([0.0, 0.25, 0.5, 0.8, 1.0], dtype=np.float32)
    out = np.zeros(v.shape + (3,), dtype=np.float32)
    for i in range(len(pos) - 1):
        m = (v >= pos[i]) & (v <= pos[i + 1])
        t = ((v[m] - pos[i]) / (pos[i + 1] - pos[i]))[:, None]
        out[m] = stops[i] * (1 - t) + stops[i + 1] * t
    return out.round().astype(np.uint8)


def precompute_diffs(base, runs, extra_pairs, enabled):
    cache_path = base / "_report" / "diffs.json"
    try:
        cache = json.loads(cache_path.read_text(encoding="utf-8"))
    except Exception:
        cache = {}
    if not enabled:
        return cache
    by_id = {r["id"]: r for r in runs}
    pairs = [(runs[i - 1]["id"], runs[i]["id"]) for i in range(1, len(runs))] + list(extra_pairs)
    done = 0
    for a, b in pairs:
        ra, rb = by_id.get(a), by_id.get(b)
        if not ra or not rb:
            print(f"warning: --diff names an unknown run: {a} {b}", file=sys.stderr)
            continue
        names = {i["name"] for i in ra["images"]} & {i["name"] for i in rb["images"]}
        for name in sorted(names):
            key = f"{a}|{b}|{name}"
            if key in cache and (cache[key].get("error") or (base / cache[key].get("png", "missing")).exists()):
                continue
            try:
                cache[key] = diff_pair(base, a, b, name, base / "_report" / "diff")
            except Exception as e:
                cache[key] = {"error": str(e)}
            done += 1
    cache_path.parent.mkdir(parents=True, exist_ok=True)
    cache_path.write_text(json.dumps(cache, indent=0), encoding="utf-8")
    if done:
        print(f"frame differences computed: {done}")
    return cache


# ----------------------------------------------------------------------------- the page

def render(runs, diffs, generated_at):
    template = TEMPLATE.read_text(encoding="utf-8")
    payload = {
        "generatedAt": generated_at,
        "caveat": {"before": CAVEAT_BEFORE,
                   "text": "Runs before 2026-10-25 10:00 measured a torso crop: the host's framing two frames after the compose "
                           "overrode the harness's camera. Later runs record the view: scene camera (85 mm, head and shoulders, "
                           "hair-bound in RTX) or the framed whole figure (40 mm)."},
        "metrics": [{"id": m[0], "group": m[1], "label": m[2], "unit": m[3], "better": m[4], "digits": m[6]} for m in METRICS],
        "groups": GROUPS,
        "runs": runs,
        "diffs": diffs,
        "diffGain": DIFF_GAIN,
        "diffWidth": DIFF_WIDTH,
    }
    blob = json.dumps(payload, separators=(",", ":"), ensure_ascii=False).replace("</", "<\\/")
    if len(blob) > 2_000_000:
        print(f"warning: the embedded data is {len(blob) / 1e6:.1f} MB", file=sys.stderr)
    marker = "/*__DATA__*/"
    if marker not in template:
        raise SystemExit(f"{TEMPLATE} has no {marker} marker")
    return template.replace(marker, "const DATA = " + blob + ";", 1), len(blob)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--base", default=str(DEFAULT_BASE), help="the folder of runs (default output/baseline)")
    ap.add_argument("--diff", nargs=2, action="append", default=[], metavar=("RUN_A", "RUN_B"),
                    help="also precompute the frame differences of this pair (any two run folder names)")
    ap.add_argument("--no-diffs", action="store_true", help="skip the frame differences (the cached ones stay)")
    ap.add_argument("--open", action="store_true", help="open the page afterwards")
    args = ap.parse_args()
    base = Path(args.base).resolve()
    folders = sorted(p for p in base.iterdir() if p.is_dir() and (p / "results.json").exists())
    runs = [load_run(p) for p in folders]
    diffs = precompute_diffs(base, runs, [tuple(p) for p in args.diff], not args.no_diffs)
    import datetime
    html, blob_len = render(runs, diffs, datetime.datetime.now().strftime("%Y-%m-%d %H:%M"))
    out = base / "index.html"
    tmp = out.with_suffix(".tmp")
    tmp.write_text(html, encoding="utf-8")
    os.replace(tmp, out)
    print(f"{out}: {len(runs)} runs, {blob_len / 1e3:.0f} kB of data, {len(diffs)} frame comparisons")
    if args.open:
        os.startfile(out)  # noqa: S606 - the user asked to open it


if __name__ == "__main__":
    main()
