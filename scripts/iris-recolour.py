"""The texture cooker's iris recolour on real eye maps, offline: a before/after contact sheet to look
at without launching the app, and an audit of the Genesis 9 eye presets' base maps.

Runs src-tauri's `iris` example (the cooker's own `recolour_iris` and `fit_limbus`) over a set of
eye maps: the G9 base eyes, Addy Florence (a centre off the nominal one), Addy Nadine Grey, Rachael
(small, faint limbus), CJ Evangeline (large, greyscale), Ava, and Genesis 8 / 8.1 maps in iris mode
with their Irises surface's UV-island discs. Each map is recoloured with the natural swatches and a
vivid stress colour. Then every G9 eye preset under People/Genesis 9 is read for its Eye Left/Right
base map, and maps where a disc finds no iris (a split or layered iris, a missing file) are listed.

  python -I scripts/iris-recolour.py [--out dir] [--no-build] [--no-audit] [--color #rrggbb ...]

Writes <out>/index.html (default %TEMP%/fv-iris) and prints a summary. Python 3.10, stdlib only;
builds the example with cargo first unless --no-build.
"""

import argparse
import gzip
import html
import json
import os
import subprocess
import sys
import tempfile
import urllib.parse
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
TAURI = REPO / "src-tauri"
EXE = TAURI / "target" / "release" / "examples" / "iris.exe"
LIBRARY = REPO / "assets" / "daz"
TEX = LIBRARY / "Runtime" / "Textures"

G9 = "0.249,0.249,0.108;0.749,0.249,0.108"
# the Irises surface's UV islands (centroid, furthest vertex; y = 1 - v), from the figures' base UV sets
G8F_IRISES = "0.2507,0.7457,0.1974;0.7484,0.7455,0.1958"
G81F_IRISES = "0.25,0.25,0.1083;0.75,0.25,0.1083"

SWATCHES = ["#6a8db5", "#5f7d4a", "#8a6a3b", "#5a3a22", "#8a9298", "#b07a2a", "#c03030"]

# (folder, title, mode, discs, extra args, textures under Runtime/Textures)
SETS = [
    ("g9", "Genesis 9 base eyes", "eye", G9, [], [
        "DAZ/Characters/Genesis9/Base/Eyes/G9_Eyes01_D.jpg",
        "DAZ/Characters/Genesis9/Base/Eyes/G9_Eyes03_D.jpg",
        "DAZ/Characters/Genesis9/Base/Eyes/G9_Eyes09_D.jpg",
        "DAZ/Characters/Genesis9/Base/Eyes/G9_Eyes13_D.jpg",
    ]),
    ("addy", "Addy Florence and Nadine", "eye", G9, [], [
        "Addy/Addy Florence/Addy Florence Eyes/Addy Florence Eyes Blue.jpg",
        "Addy/Addy Florence/Addy Florence Eyes/Addy Florence Eyes Brown.jpg",
        "Addy/Addy Nadine/Addy Nadine Eyes/Addy-Nadine-Eyes-Grey.jpg",
    ]),
    ("rachael", "Rachael G9 (small iris, faint limbus)", "eye", G9, [], [
        "!Kadaj777/Rachael G9/Rachael_Eyes05.jpg",
        "!Kadaj777/Rachael G9/Rachael_Eyes08.jpg",
    ]),
    ("cj", "CJ Evangeline 9 (large greyscale iris)", "eye", G9, [], [
        "Colm Jackson/CJ Evangeline 9/CJ_Evangeline_G9_Eyes01_1005.jpg",
    ]),
    ("ava", "Ava 9", "eye", G9, [], [
        "Chrryt/Ava/Ava9_eyes3_d.jpg",
        "Chrryt/Ava/Ava9_Eyes03D_1007.jpg",
    ]),
    ("g8f", "Genesis 8 Female, iris mode", "iris", G8F_IRISES, [], [
        "DAZ/Characters/Genesis8/FemaleBase/G8FBaseEyes01_1007.jpg",
    ]),
    ("g81f", "Genesis 8.1 Female, iris mode", "iris", G81F_IRISES, [], [
        "DAZ/Characters/Genesis8_1/FemaleBase/A/G8_1FBaseA_Eyes01D_1007.jpg",
    ]),
    ("sclera", "Sclera colour #f0d8d0 with the iris", "eye", G9, ["--sclera", "#f0d8d0"], [
        "Addy/Addy Florence/Addy Florence Eyes/Addy Florence Eyes Brown.jpg",
    ]),
    ("half", "Strength 0.5", "eye", G9, ["--strength", "0.5"], [
        "DAZ/Characters/Genesis9/Base/Eyes/G9_Eyes01_D.jpg",
    ]),
]

PRESET_SKIP = ("brow", "lash", "liner", "shadow", "makeup", "moisture", "setting up")


def run_iris(out: Path, mode: str, discs: str, extra: list, colors: list, files: list, audit=False) -> list:
    args = [str(EXE), str(out), "--mode", mode, "--discs", discs, *extra]
    for c in colors:
        args += ["--color", c]
    if audit:
        args.append("--audit")
    proc = subprocess.run(args + [str(f) for f in files], capture_output=True, text=True)
    if proc.stderr.strip():
        print(proc.stderr.strip(), file=sys.stderr)
    return [json.loads(line) for line in proc.stdout.splitlines() if line.startswith("{")]


def delta(a, b) -> float:
    return sum((x - y) ** 2 for x, y in zip(a, b)) ** 0.5


def read_duf(path: Path):
    b = path.read_bytes()
    if b[:2] == b"\x1f\x8b":
        b = gzip.decompress(b)
    return json.loads(b)


def eye_maps(preset: Path) -> dict:
    """{surface: base map path, or a str saying why there is none} for the preset's Eye Left/Eye
    Right materials: a material's own diffuse image, or a hierarchical preset's
    `...#materials/Eye%20Left:?diffuse/image_file` (a path) or `.../image` (an image_library id,
    which may be layered) key."""
    try:
        doc = read_duf(preset)
    except (OSError, ValueError):
        return {}
    images = {i.get("id"): [m.get("url") for m in i.get("map", [])] for i in doc.get("image_library", [])}

    def resolve(v):
        if v is None:
            return "no base map"
        layers = images.get(urllib.parse.unquote(v.lstrip("#")), [v])
        named = [u for u in layers if u]
        if len(layers) > 1:
            return "layered: " + " + ".join(urllib.parse.unquote(u).rsplit("/", 1)[-1] for u in named)
        return LIBRARY / urllib.parse.unquote(named[0]).lstrip("/") if named else "no base map"

    base = ("diffuse", "Diffuse Color", "Base Color")
    out = {}
    scene = doc.get("scene", {})
    for m in scene.get("materials", []):
        groups = m.get("groups") or [urllib.parse.unquote(m.get("url", "").rsplit("#", 1)[-1])]
        surface = next((g for g in groups if g in ("Eye Left", "Eye Right")), None)
        if not surface:
            continue
        channels = [(m.get("diffuse") or {}).get("channel") or {}]
        channels += [ch.get("channel", {}) for extra in m.get("extra", []) for ch in extra.get("channels", [])]
        found = next((c.get("image_file") or c.get("image") for c in channels if c.get("id") in base and (c.get("image_file") or c.get("image"))), None)
        if found:
            out[surface] = resolve(found)
    for a in scene.get("animations", []):
        url = urllib.parse.unquote(a.get("url", ""))
        for surface in ("Eye Left", "Eye Right"):
            channel = url.partition(f"#materials/{surface}:?")[2]
            if any(channel in (f"{b}/{k}", f"extra/studio_material_channels/channels/{b}/{k}") for b in base for k in ("image_file", "image")):
                value = (a.get("keys") or [[0, None]])[0][1]
                if value is not None or surface not in out:
                    out[surface] = resolve(value)
    return out


def audit(out: Path) -> list:
    """Rows of (preset, map, problem) for G9 eye presets whose base map doesn't hold both irises."""
    presets = [p for p in (LIBRARY / "People" / "Genesis 9").rglob("*.duf")
               if "eye" in p.name.lower() and not any(s in p.name.lower() for s in PRESET_SKIP)]
    by_map: dict = {}
    problems = []
    for p in presets:
        # one row per preset and problem, not per eye
        seen = set()
        for surface, m in eye_maps(p).items():
            if isinstance(m, str) or not m.is_file():
                row = (p, None, m) if isinstance(m, str) else (p, m, "map missing")
                if row not in seen:
                    seen.add(row)
                    problems.append(row)
            elif p not in by_map.setdefault(m, []):
                by_map[m].append(p)
    rows = run_iris(out, "eye", G9, [], [], sorted(by_map), audit=True)
    for r in rows:
        m = Path(r["texture"])
        why = []
        if "error" in r:
            why.append(r["error"])
        else:
            if r["size"][0] != r["size"][1]:
                why.append(f"{r['size'][0]}x{r['size'][1]}, not square")
            for i, (f, mean) in enumerate(zip(r["fits"], r["means"])):
                side = "left" if i == 0 else "right"
                if mean is None:
                    why.append(f"{side}: nothing to measure")
                elif not f["fitted"] and f["contrast"] < 0.04:
                    why.append(f"{side}: no limbus (contrast {f['contrast']:.3f})")
            means = [m for m in r["means"] if m]
            if len(means) == 2 and abs(means[0][0] - means[1][0]) > 0.15:
                why.append(f"irises differ (L {means[0][0]:.2f} vs {means[1][0]:.2f})")
        for p in by_map.get(m, []):
            problems.append((p, m, "; ".join(why)) if why else None)
    checked = len(by_map)
    flagged = [x for x in problems if x]
    return checked, len(presets), flagged


def rel(m) -> str:
    if m is None:
        return "–"
    return str(m.relative_to(LIBRARY)) if m.is_relative_to(LIBRARY) else str(m)


def fmt(v, n=3):
    return "–" if v is None else (f"{v:.{n}f}" if isinstance(v, float) else str(v))


def page(sections: list, audit_rows, colors: list) -> str:
    css = """
    body{font:13px/1.4 system-ui,sans-serif;margin:16px;background:#1c1c1e;color:#ddd}
    h1{font-size:18px} h2{font-size:15px;margin-top:28px;border-bottom:1px solid #444}
    h3{font-size:13px;margin:16px 0 4px;color:#aaa}
    .row{display:flex;flex-wrap:wrap;gap:6px}
    figure{margin:0} figure img{width:400px;display:block} figcaption{font-size:11px;color:#999}
    table{border-collapse:collapse;font-size:12px;margin:6px 0} td,th{padding:2px 8px;border-bottom:1px solid #333;text-align:right}
    th{color:#999;font-weight:normal} td:first-child,th:first-child{text-align:left}
    .bad{color:#f77} .chip{display:inline-block;width:10px;height:10px;border-radius:2px;margin-right:4px;vertical-align:-1px}
    """
    out = [f"<!doctype html><meta charset=utf-8><title>Iris recolour</title><style>{css}</style>",
           "<h1>Iris recolour, offline</h1>",
           "<p>Cropped to the discs. Mask: given discs yellow, discs used (fitted) cyan. ΔE is the Oklab distance "
           "of the iris's mean from the target; pupil L is the mean of texels within 0.3r darker than L 0.2; "
           "sclera shift is the mean Oklab change at 1.25r–1.6r.</p>"]
    for folder, title, rows in sections:
        out.append(f"<h2>{html.escape(title)}</h2>")
        for r in rows:
            if "error" in r:
                out.append(f"<p class=bad>{html.escape(r['texture'])}: {html.escape(r['error'])}</p>")
                continue
            out.append(f"<h3>{html.escape(Path(r['texture']).name)} ({r['size'][0]}×{r['size'][1]})</h3>")
            if r["fits"]:
                fits = ", ".join(f"({', '.join(fmt(x, 4) for x in f['disc'])}) {'fitted' if f['fitted'] else 'kept'}"
                                 f" contrast {fmt(f['contrast'])} residual {fmt(f['residual'])} rays {f['rays']}" for f in r["fits"])
                out.append(f"<p>{fits}</p>")
            imgs = [(r["before"], "before"), (r["mask"], "mask")] + [(x["image"], x["color"]) for x in r["results"]]
            out.append("<div class=row>" + "".join(
                f"<figure><img loading=lazy src='{folder}/{urllib.parse.quote(src)}'><figcaption>{html.escape(cap)}</figcaption></figure>"
                for src, cap in imgs) + "</div>")
            out.append("<table><tr><th>colour</th><th>target L a b</th><th>mean before</th><th>mean after</th><th>ΔE</th>"
                       "<th>pupil L before → after</th><th>pupil chroma</th><th>sclera shift</th></tr>")
            for x in r["results"]:
                after = [m for m in x["means_after"] if m]
                de = max((delta(m, x["target"]) for m in after), default=None)
                pupils = [p for p in x["pupil"] if p]
                pl = " / ".join(f"{p['L_before']:.3f} → {p['L_after']:.3f}" for p in pupils) or "–"
                pc = " / ".join(f"{p['chroma_after']:.3f}" for p in pupils) or "–"
                sc = " / ".join(f"{s:.4f}" for s in x["sclera_shift"]) if x["sclera_shift"] is not None else "–"
                lab = lambda m: "–" if m is None else " ".join(f"{v:.3f}" for v in m)
                out.append(f"<tr><td><span class=chip style='background:{x['color']}'></span>{x['color']}</td>"
                           f"<td>{lab(x['target'])}</td><td>{' / '.join(lab(m) for m in x['means_before'])}</td>"
                           f"<td>{' / '.join(lab(m) for m in x['means_after'])}</td><td>{fmt(de)}</td>"
                           f"<td>{pl}</td><td>{pc}</td><td>{sc}</td></tr>")
            out.append("</table>")
    if audit_rows is not None:
        checked, presets, flagged = audit_rows
        out.append(f"<h2>G9 eye presets: {presets} presets, {checked} base maps</h2>")
        if not flagged:
            out.append("<p>Every base map holds both irises.</p>")
        else:
            out.append("<table><tr><th>preset</th><th>base map</th><th>problem</th></tr>")
            for p, m, why in flagged:
                out.append(f"<tr><td>{html.escape(str(p.relative_to(LIBRARY)))}</td><td>{html.escape(rel(m))}</td>"
                           f"<td class=bad>{html.escape(why)}</td></tr>")
            out.append("</table>")
    return "\n".join(out)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--out", type=Path, default=Path(os.environ.get("TEMP", tempfile.gettempdir())) / "fv-iris")
    ap.add_argument("--no-build", action="store_true")
    ap.add_argument("--no-audit", action="store_true")
    ap.add_argument("--color", action="append", help="#rrggbb, repeatable (default: the eye swatches and #c03030)")
    a = ap.parse_args()
    colors = a.color or SWATCHES
    if not a.no_build:
        subprocess.run(["cargo", "build", "--release", "--example", "iris"], cwd=TAURI, check=True)
    a.out.mkdir(parents=True, exist_ok=True)
    sections = []
    for folder, title, mode, discs, extra, files in SETS:
        paths = [TEX / f for f in files]
        missing = [p for p in paths if not p.is_file()]
        for p in missing:
            print(f"missing: {p}", file=sys.stderr)
        rows = run_iris(a.out / folder, mode, discs, extra, colors, [p for p in paths if p.is_file()])
        sections.append((folder, title, rows))
        for r in rows:
            if "error" in r:
                print(f"{r['texture']}: {r['error']}")
                continue
            fits = " ".join(f"r={f['disc'][2]:.4f}{'' if f['fitted'] else '(kept)'}@({f['disc'][0]:.4f},{f['disc'][1]:.4f}) c={f['contrast']:.3f}" for f in r["fits"])
            worst = max((delta(m, x["target"]) for x in r["results"] for m in x["means_after"] if m), default=0.0)
            pupil = max((p["L_after"] - p["L_before"] for x in r["results"] for p in x["pupil"] if p), default=0.0)
            sclera = max((s for x in r["results"] for s in (x["sclera_shift"] or [])), default=0.0)
            print(f"{folder:8} {Path(r['texture']).name:40} {fits}  worst dE {worst:.3f}  pupil +L {pupil:.3f}  sclera {sclera:.4f}")
    audit_rows = None if a.no_audit else audit(a.out / "audit")
    if audit_rows:
        checked, presets, flagged = audit_rows
        print(f"audit: {presets} G9 eye presets, {checked} base maps, {len(flagged)} flagged")
        for p, m, why in flagged:
            print(f"  {p.relative_to(LIBRARY)}: {m.name if m else '-'}: {why}")
    index = a.out / "index.html"
    index.write_text(page(sections, audit_rows, colors), encoding="utf-8")
    print(index)


if __name__ == "__main__":
    main()
