"""dForce on the GPU against the CPU, headless: the same garment draped by both solvers in the
renderer itself, exported, and the drapes compared vertex by vertex.

Starts the renderer headless (a copy of the built exe beside the real one, so a build can still
link it), loads a figure, wears an outfit, puts it in a pose, then for each dForce mode asked for
(live on the CPU, live on the GPU) turns dForce on, waits for the drape to come to rest and exports
the figure as a GLB. The GLBs hold the drape baked into the base geometry (the "dforce:<mesh>"
morph applied), so the per-vertex distance between two exports is the difference between the
solvers; an export with dForce off gives the drape's own size for scale. Results go to the output
folder: the GLBs, native.log and compare.json, and a summary is printed.

  python -I scripts/dforce-compare.py [--figure rel] [--wear rel ...] [--pose rel] [--modes live,gpu]
                                      [--meshes SKIRT,SHIRT] [--out dir] [--size 640x360]

Needs the renderer built (pnpm renderer:build); "gpu" needs it built with FV_DFORCE_GPU=ON (the
session topic's features.dforceGpu says). Python 3.10, psutil; numpy for the comparison.
"""

import argparse
import importlib.util
import json
import os
import secrets
import shutil
import struct
import subprocess
import sys
import threading
import time
from pathlib import Path

import numpy as np

REPO = Path(__file__).resolve().parents[1]
BIN = REPO / "native" / "vk_gltf_renderer" / "_bin" / "Release"
EXE = BIN / "vk_gltf_renderer.exe"
EXE_COPY = BIN / "vk_gltf_renderer_dforce.exe"
LIBRARY = REPO / "assets" / "daz"

# the protocol client of the pipeline baseline, by path (its file name is no module name)
_spec = importlib.util.spec_from_file_location("pipeline_baseline", REPO / "scripts" / "pipeline-baseline.py")
_baseline = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(_baseline)
Renderer, free_port, log = _baseline.Renderer, _baseline.free_port, _baseline.log


def read_glb(path):
    """Mesh name -> positions (n x 3 float32), every primitive's POSITION in order."""
    data = Path(path).read_bytes()
    magic, version, length = struct.unpack_from("<III", data, 0)
    if magic != 0x46546C67:
        raise ValueError(f"{path} is not a GLB")
    offset, doc, blob = 12, None, b""
    while offset < length:
        size, kind = struct.unpack_from("<II", data, offset)
        chunk = data[offset + 8 : offset + 8 + size]
        if kind == 0x4E4F534A:
            doc = json.loads(chunk.decode("utf-8"))
        elif kind == 0x004E4942:
            blob = chunk
        offset += 8 + size
    out = {}
    for mesh in doc.get("meshes", []):
        parts = []
        for prim in mesh.get("primitives", []):
            acc = doc["accessors"][prim["attributes"]["POSITION"]]
            view = doc["bufferViews"][acc["bufferView"]]
            start = view.get("byteOffset", 0) + acc.get("byteOffset", 0)
            stride = view.get("byteStride", 12)
            count = acc["count"]
            raw = np.frombuffer(blob, dtype=np.uint8)
            rows = np.lib.stride_tricks.as_strided(raw[start:], shape=(count, 12), strides=(stride, 1))
            parts.append(rows.copy().view(np.float32).reshape(count, 3))
        if parts:
            out[mesh.get("name", f"mesh{len(out)}")] = np.concatenate(parts)
    return out


def wait_rest(r, prop, timeout=120.0):
    """Until the dForce topic reports the drape in place and the driver idle for a moment."""
    end = time.time() + timeout
    quiet = 0
    while time.time() < end:
        d = r.topic(f"dforce/{prop}") or {}
        if d.get("draped", 0) > 0 and not d.get("busy"):
            quiet += 1
            if quiet >= 10:  # a second with nothing in flight: live steps stop once the cloth is still
                return d
        else:
            quiet = 0
        time.sleep(0.1)
    raise TimeoutError("the drape did not settle")


def export(r, prop, path):
    job = r.cmd("export.glb", {"prop": prop, "path": str(path)})["job"]
    r.wait_job(job, timeout=300)
    return path


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--figure", default="People/Genesis 9/Characters/Mirel.duf")
    ap.add_argument("--wear", action="append", default=None)
    ap.add_argument("--pose", default="People/Genesis 9/Poses/3D Sugar/Lifestyle Walk/LW G9 Feminine 05 Standing.duf")
    ap.add_argument("--modes", default="live,gpu")
    ap.add_argument("--meshes", default="SKIRT,SHIRT", help="mesh names to compare, by substring")
    ap.add_argument("--out", default=None)
    ap.add_argument("--size", default="640x360")
    args = ap.parse_args()
    wears = args.wear or ["People/Genesis 9/Clothing/Modu8/She Is The Boss/M8 SITB !Full Load.duf"]
    modes = [m for m in args.modes.split(",") if m]
    size = tuple(int(v) for v in args.size.lower().split("x"))
    out = Path(args.out) if args.out else REPO / "output" / "dforce" / time.strftime("%Y%m%d-%H%M%S")
    out.mkdir(parents=True, exist_ok=True)
    cache_dir = REPO / "output" / "dforce" / "cache"
    cache_dir.mkdir(parents=True, exist_ok=True)

    shutil.copy2(EXE, EXE_COPY)
    port, token = free_port(), secrets.token_hex(16)
    native_log = open(out / "native.log", "w", encoding="utf-8")
    proc = subprocess.Popen([str(EXE_COPY), "--headless", "--frames", "0", "--stream", "--streamPort", str(port), "--fvToken", token,
                             "--size", str(size[0]), str(size[1]), "--cacheDir", str(cache_dir)],
                            cwd=str(BIN), stdout=native_log, stderr=subprocess.STDOUT)
    results = {"exe": {"path": str(EXE), "mtime": time.ctime(EXE.stat().st_mtime)}, "pid": proc.pid, "modes": {}}
    r = Renderer(port, token, None)
    try:
        for _ in range(600):
            try:
                r.stats()
                break
            except Exception:
                if proc.poll() is not None:
                    raise RuntimeError(f"the renderer exited with {proc.returncode}; see {out / 'native.log'}")
                time.sleep(0.1)
        threading.Thread(target=r.events_loop, daemon=True).start()
        for _ in range(100):
            if r.topic("session"):
                break
            time.sleep(0.1)
        session = r.topic("session") or {}
        results["session"] = session
        log("renderer up (pid", proc.pid, "), protocol", session.get("protocol"), "features", session.get("features"))
        if "gpu" in modes and not (session.get("features") or {}).get("dforceGpu"):
            log("this renderer was built without the GPU solver; comparing the CPU modes only")
            modes = [m for m in modes if m != "gpu"]

        r.cmd("settings.apply", {"libraryRoots": [str(LIBRARY)], "rootId": "r0", "maxTextureSize": 256, "subdivision": 0})
        t = time.perf_counter()
        done = r.wait_job(r.cmd("load", {"rel": args.figure})["job"])
        prop = done.get("prop")
        r.wait_jobs()
        log("figure", prop, f"{time.perf_counter() - t:.1f} s")
        for w in wears:
            t = time.perf_counter()
            r.wait_job(r.cmd("wear", {"prop": prop, "rel": w})["job"])
            r.wait_jobs()
            log("wore", Path(w).stem, f"{time.perf_counter() - t:.1f} s")
        if args.pose:
            r.wait_job(r.cmd("load", {"rel": args.pose, "prop": prop})["job"])
            r.wait_jobs()
            time.sleep(0.5)
            log("posed", Path(args.pose).stem)

        exports = {}
        exports["off"] = export(r, prop, out / "off.glb")
        for mode in modes:
            r.cmd("dforce.enable", {"prop": prop, "on": False})
            time.sleep(0.3)
            r.cmd("dforce.mode", {"prop": prop, "mode": mode})
            t = time.perf_counter()
            r.cmd("dforce.enable", {"prop": prop, "on": True})
            d = wait_rest(r, prop)
            settle_s = time.perf_counter() - t
            exports[mode] = export(r, prop, out / f"{mode}.glb")
            results["modes"][mode] = {"settleS": round(settle_s, 2), "topic": d}
            log("mode", mode, f"drape in {settle_s:.1f} s (topic {d})")
        r.cmd("dforce.enable", {"prop": prop, "on": False})
        try:
            r.cmd("session.shutdown", {}, timeout=10)
        except Exception:
            pass
    finally:
        try:
            proc.wait(timeout=15)
        except Exception:
            proc.kill()
        native_log.close()
        try:
            EXE_COPY.unlink()
        except OSError:
            pass

    # the comparison: per mesh, how far each vertex moved from the undraped shape, and between the solvers
    wanted = [m.upper() for m in args.meshes.split(",") if m]
    meshes = {name: read_glb(path) for name, path in exports.items()}
    names = [n for n in meshes["off"] if any(w in n.upper() for w in wanted)]
    log("meshes compared:", names)
    comparison = {}
    for name in names:
        row = {"vertices": int(len(meshes["off"][name]))}
        for mode in modes:
            d = np.linalg.norm(meshes[mode][name] - meshes["off"][name], axis=1)
            row[f"{mode}VsOff"] = {"meanCm": round(float(d.mean()), 3), "p95Cm": round(float(np.percentile(d, 95)), 3), "maxCm": round(float(d.max()), 3)}
        for i, a in enumerate(modes):
            for b in modes[i + 1:]:
                d = np.linalg.norm(meshes[a][name] - meshes[b][name], axis=1)
                row[f"{a}Vs{b.capitalize()}"] = {"meanCm": round(float(d.mean()), 3), "p95Cm": round(float(np.percentile(d, 95)), 3),
                                                  "maxCm": round(float(d.max()), 3), "over1cm": int((d > 1).sum())}
        comparison[name] = row
    results["comparison"] = comparison
    (out / "compare.json").write_text(json.dumps(results, indent=2), encoding="utf-8")
    print(json.dumps({"modes": results["modes"], "comparison": comparison}, indent=2))
    print("written to", out)


if __name__ == "__main__":
    main()
