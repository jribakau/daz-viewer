"""Renders a scene file (.fvscene) to a PNG, headless: the renderer opens the file's props as the app
does (src/lib/native/scene.ts openScene), takes the file's lighting and the Render tab's settings,
views through one of its cameras and saves the converged RTX still.

    python -I scripts/render-scene.py samples/test4.fvscene --camera "Camera 3"
    python -I scripts/render-scene.py samples/test4.fvscene --camera 3 --size 3840x2160 --out C:/renders/test4.png

--camera takes a camera's name or its place among the file's cameras (1-based); without it, the view
the file was saved with. The PNG goes beside the scene file unless --out says otherwise. Needs what
pipeline-baseline.py needs: a built renderer and texserve.
"""

import argparse
import importlib.util
import json
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import fv  # noqa: E402

_spec = importlib.util.spec_from_file_location("pipeline_baseline", Path(__file__).resolve().parent / "pipeline-baseline.py")
pb = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(pb)


def pick_camera(scene, which):
    cameras = [p for p in scene["props"] if p.get("kind") == "camera"]
    if which is None:
        return (scene.get("view") or {}).get("active")
    if which.isdigit() and 1 <= int(which) <= len(cameras):
        return cameras[int(which) - 1]["id"]
    for c in cameras:
        if c.get("name", "").lower() == which.lower():
            return c["id"]
    raise SystemExit(f"no camera {which!r}; the file has {[c.get('name') for c in cameras]}")


def host_materials(materials):
    # scene.ts hostMaterials: the edits of each material that has any
    return {k: v["edits"] for k, v in (materials or {}).items() if isinstance(v, dict) and v.get("edits")}


# props.ts DAZ_KINDS: what a DAZ object can be (scene files from before the kinds say "figure")
DAZ_KINDS = ("character", "creature", "vehicle", "set", "prop")


def restore_args(prop, f):
    # scene.ts restoreArgs
    args = {"prop": prop, "worn": f.get("worn", []), "morphs": f.get("morphs", {}), "pose": f.get("pose", []),
            "materialPresets": f.get("materialPresets", []), "materials": host_materials(f.get("materials"))}
    # the clip is loaded by whoever plays it (record-scene.py), not here
    for k in ("materialPresetsOver", "eyes", "skin", "makeup", "tattoos", "shaders", "collision", "contact", "physics", "secondary", "soft",
              "dforce", "dforceMode", "dforceLight"):
        if k in f:
            args[k] = f[k]
    return args


def standing(p):
    t = p["transform"]
    return {"transform": {"t": t["t"], "r": t["r"], **({"e": t["e"]} if t.get("e") else {}), "s": t["s"]}}


def open_scene(r, scene):
    """scene.ts openScene: every prop added where the file has it, side by side, its file state restored as
    it comes in, and what rides on another placed after. Returns the file's prop ids mapped to the renderer's."""
    ids, restores, jobs = {}, [], {}

    def restore(p, fv_id):
        if p.get("figure"):
            restores.append(r.cmd("scene.restore", {**restore_args(fv_id, p["figure"]), **({"kind": p["kind"]} if p["kind"] in DAZ_KINDS else {})}))
        elif p.get("model"):
            r.cmd("scene.restore", {"prop": fv_id, "materials": host_materials(p["model"].get("materials"))})
        print(f"added {p['name']} as {fv_id}", flush=True)

    # scene.ts: a DAZ object (a file from before the kinds says "figure") or a model loads from its file
    # and says what it is; a camera, a light or a group is made at once
    def loads(p):
        return p["kind"] in DAZ_KINDS or p["kind"] in ("figure", "model")

    for p in sorted(scene["props"], key=loads):
        place = {"name": p["name"], "visible": p.get("visible", True), **({"camera": p["camera"]} if p.get("camera") else {}),
                 **({"light": p["light"]} if p.get("light") else {}), **({} if p.get("parent") else standing(p))}
        if loads(p):
            s = p["source"]
            kind = {"kind": p["kind"]} if p["kind"] in DAZ_KINDS else {}
            if s.get("rel") and p["kind"] != "model":
                prefetch = sorted({w["rel"] for w in (p.get("figure") or {}).get("worn", [])})
                answer = r.cmd("prop.add", {"rel": s["rel"], "place": place, **kind, **({"prefetch": prefetch} if prefetch else {})})
            else:
                answer = r.cmd("prop.add", {"path": s.get("path") or s.get("rel"), "place": place, **kind})
        else:
            answer = r.cmd("prop.add", {"kind": p["kind"], "name": p["name"], "place": place, **({"type": p["light"]["type"]} if p.get("light") else {})})
        if isinstance(answer, dict) and answer.get("prop"):
            ids[p["id"]] = answer["prop"]
            restore(p, answer["prop"])
        else:
            jobs[p["id"]] = (p, answer["job"])
    for pid, (p, job) in jobs.items():
        ids[pid] = r.wait_job(job, timeout=600)["prop"]
        restore(p, ids[pid])
    for p in scene["props"]:
        if not p.get("parent"):
            continue
        parent = ids.get(p["parent"])
        r.cmd("prop.set", {"prop": ids[p["id"]], "parent": parent})
        if parent and p.get("bone"):
            r.cmd("prop.set", {"prop": ids[p["id"]], "bone": p["bone"]})
        r.cmd("prop.set", {"prop": ids[p["id"]], **standing(p)})
    r.cmd("scene.order", {"order": [ids[p["id"]] for p in scene["props"]]})
    for answer in restores:
        if isinstance(answer, dict) and answer.get("job") is not None:
            r.wait_job(answer["job"], timeout=900)
    r.wait_jobs(900)
    return ids


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("scene", type=Path)
    ap.add_argument("--camera", help="a camera's name or 1-based place among the file's cameras (default: the file's view)")
    ap.add_argument("--size", default="3840x2160")
    ap.add_argument("--out", type=Path, help="the PNG (default: beside the scene file)")
    ap.add_argument("--timeout", type=float, default=600, help="seconds to wait for the still to converge")
    ap.add_argument("--param", action="append", default=[], metavar="NAME=JSON",
                    help="a renderer parameter set once RTX is on (e.g. ptAdaptiveStop=false); repeatable")
    args = ap.parse_args()

    scene = json.loads(args.scene.read_text(encoding="utf-8"))
    size = tuple(int(v) for v in args.size.lower().split("x"))
    camera = pick_camera(scene, args.camera)
    name = next((p["name"] for p in scene["props"] if p["id"] == camera), "view").replace(" ", "-")
    out = (args.out or args.scene.with_name(f"{args.scene.stem}-{name}.png")).resolve()

    settings = json.loads(pb.SETTINGS.read_text(encoding="utf-8")) if pb.SETTINGS.exists() else {}
    settings.update({k: v for k, v in (scene.get("render") or {}).items() if k.startswith("rtx")})
    pb.SETTINGS_LOADED.update(settings)
    raster = scene.get("raster") or {}

    with fv.Session(size=size, roots=[str(pb.ASSETS / "daz"), settings.get("dazLibraryRoot") or str(pb.ASSETS)],
                    settings={"maxTextureSize": settings.get("maxTextureSize", 4096), "subdivision": scene.get("subdivision", settings.get("subdivision", 0))},
                    stream=True, copy_name="vk_gltf_renderer_render.exe") as r:
        t0 = time.perf_counter()
        r.cmd("lighting.set", pb.lighting_patch(scene["lighting"], raster))
        ids = open_scene(r, scene)
        print(f"scene open in {time.perf_counter() - t0:.1f} s", flush=True)
        if camera:
            r.cmd("view.use", {"camera": ids[camera]})
        pb.enter_rtx(r, settings, raster)
        if args.param:
            r.params({k: json.loads(v) for k, v in (p.split("=", 1) for p in args.param)})
        values = pb.refining(settings, raster)
        if values:
            time.sleep(pb.REFINE_DELAY_S)
            r.params(values)
        # the still: refining turns on after the hand-off's delay, and off at the sample cap
        t1 = time.perf_counter()
        end = t1 + 60
        while time.perf_counter() < end and not r.refining_status():
            time.sleep(0.05)
        end = t1 + args.timeout
        while time.perf_counter() < end and r.refining_status():
            time.sleep(0.2)
        r.wait_quiet(1.5, 60)
        print(f"still converged in {time.perf_counter() - t1:.1f} s", flush=True)
        out.parent.mkdir(parents=True, exist_ok=True)
        r.params({"screenshot": str(out)})
        for _ in range(100):
            if out.exists() and out.stat().st_size > 0:
                break
            time.sleep(0.1)
    print(out if out.exists() else f"no image was written to {out}")
    return 0 if out.exists() else 1


if __name__ == "__main__":
    sys.exit(main())
