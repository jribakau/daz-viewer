"""Derelict structures for the procedural worlds: sheds, a barn, a garage, a ruin, a pillbox, towers,
containers, a tank, a hangar, a cabin, a concrete frame and fence pieces, each a glTF over one shared
folder of textures.

The shapes are made here (numpy only); the materials are CC0 texture sets from Poly Haven, fetched by
name into `textures/` and named by the glTFs, never copied into them. The dirt at the foot of a wall
and the difference between one sheet or board and the next are vertex colours.

Poly Haven's colour maps are photographs evened out, not measurements, and some are far darker than
what they show: its weathered planks reflect 6% of the light, real ones 15 to 25%, and a barn of them
is black inside. Where MATS gives a material an `albedo`, the glTFs name a copy of its map scaled in
linear light to reflect that much on average (colour_map, made by --fetch and on first use; it needs
Pillow), each pixel's colour and the map's grain kept.

    python derelict_kit.py --out resources/structures --fetch          the textures (2K, ~127 MB) and their calibrated copies
    python derelict_kit.py --out resources/structures --recolour [folder]
                                                                       glTFs written before a material's albedo was set or
                                                                       changed (the kit's own, or those under a folder):
                                                                       their colour maps named as it now is
    python derelict_kit.py --out resources/structures [--only a,b]     the glTFs and structures.json
    python derelict_kit.py --out resources/structures --make panel_block:floors=4,sections=2,decay=0.8,style=brick,seed=7 [--name n]
                                                                       one more from a generator (GENERATORS), by its numbers
    blender --background --factory-startup --python derelict_kit.py -- --out resources/structures --preview [--only a,b]

Modelled Z up, x to the right, the front at -y, the ground at z = 0 and the origin at the middle of
the footprint; written Y up (x, z, -y). Everything that meets the ground goes on under it, so a
slope shows no gap.
"""
import json
import math
import os
import random
import sys
import time
import urllib.request
from contextlib import contextmanager

import numpy as np

ARGS = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else sys.argv[1:]


def opt(name, default=None):
    if name not in ARGS:
        return default
    i = ARGS.index(name)
    if i + 1 < len(ARGS) and not ARGS[i + 1].startswith("--"):
        return ARGS[i + 1]
    return True


OUT = os.path.abspath(opt("--out", "structures_out"))
TEXDIR = os.path.join(OUT, "textures")
RES = opt("--tex", "2k")
# How far under its ground line a piece is kept, metres. Pieces are modelled a metre into the ground,
# for ground that slopes; the app lays its floor at the lowest thing drawn in a scene, so a piece that
# reached under its ground line would lower the floor by as much. As written they end at the line.
BELOW = float(opt("--below", 0.0))
ONLY = opt("--only", None)
T0 = time.time()
AGENT = "structures-kit/1.0"


def log(*a):
    print("[kit %6.1fs]" % (time.time() - T0), *a, flush=True)


# ------------------------------------------------------------------ materials
# name: the Poly Haven texture set and the metres one tile covers (its `dimensions`); `albedo`, where
# its map is darker than what it shows, the share of the light it is made to reflect on average
# (luminance, linear; colour_map). Each is from what such surfaces measure: weathered wood 0.15-0.25,
# concrete 0.2-0.35, rusted steel about 0.1, dark soil 0.08-0.13, a red brick's luminance 0.12-0.18.
# The maps as fetched, for comparison: planks 0.06, boards 0.13, timber 0.15, floor 0.06, shutter
# 0.03, rust 0.08, redtin and green 0.07, brick 0.10, plaster 0.24, tin 0.16, dirt 0.04.
MATS = {
    "tin": dict(tex="rusty_metal_sheet", size=2.0, albedo=0.22),             # galvanised sheet, rust blooming
    "rust": dict(tex="rusty_metal_04", size=2.0, albedo=0.12),               # steel gone to rust
    "redtin": dict(tex="rusty_painted_metal", size=2.2, albedo=0.10),        # red oxide paint, streaked
    "green": dict(tex="green_metal_rust", size=1.0, albedo=0.10),            # green paint, scratched
    "planks": dict(tex="weathered_planks", size=2.0, albedo=0.18),           # weathered wood, grain up the image
    "boards": dict(tex="worn_planks", size=1.4, albedo=0.22),                # paler boards, paint left on some
    "timber": dict(tex="weathered_peeling_timber", size=1.1, albedo=0.24),   # peeling painted wood
    "concrete": dict(tex="concrete_wall_008", size=2.71),                    # cast concrete, form lines
    "stained": dict(tex="dirty_concrete", size=3.0),                         # concrete, weather stained
    "floor": dict(tex="concrete_floor_damaged_01", size=5.0, albedo=0.20),   # floor slab, patched and stained
    "brick": dict(tex="broken_brick_wall", size=1.8, albedo=0.14),
    "plaster": dict(tex="damaged_plaster", size=1.85, albedo=0.30),          # plaster fallen off brick
    "render": dict(tex="painted_worn_brick", size=1.8),                      # brick under old yellow paint
    "grey": dict(tex="plaster_grey_04", size=1.5),                           # bare grey plaster, indoors
    "shutter": dict(tex="rusted_shutter", size=1.8, albedo=0.10),            # roller door slats
    "rubble": dict(tex="concrete_debris", size=2.0),
    "panel": dict(tex="gravel_concrete_02", size=2.1),         # precast panel, pebble-dashed
    "yellowbrick": dict(tex="yellow_brick", size=2.0),         # sand-lime brick
    "tar": dict(tex="asphalt_02", size=3.0),                   # a flat roof, a road
    "dirt": dict(tex="muddy_tracks", size=2.25, albedo=0.12),  # a track's earth, rutted
    "glass": dict(color=(0.62, 0.68, 0.66), rough=0.2, transmission=0.9),
}
SCALE = {k: v.get("size", 1.0) for k, v in MATS.items()}

# Poly Haven models (CC0) for what stands about a place: `--fetch` brings them in beside the textures
# (found/<id>/, not in the repository), and makes of each thing in a file a model of its own that
# stands on the ground at its middle (found/index.json lists them as the manifest lists the kit).
FOUND = {
    "Barrel_01": "oil drum",
    "Barrel_02": "oil drum",
    "barrel_03": "oil drum",
    "barrel_stove": "drum made into a stove",
    "old_tyre": "tyre",
    "rusted_wheel_rim_01": "wheel rim",
    "rusted_wheel_rim_02": "wheel rim",
    "metal_trash_can": "dustbin",
    "trashbag": "rubbish bag",
    "concrete_road_barrier": "road barrier",
    "concrete_road_barrier_02": "road barrier, chipped",
    "covered_car": "a car under a tarpaulin",
    "painted_wooden_bench": "bench",
    "wooden_picnic_table": "table with benches",
    "wooden_crate_01": "crate",
    "wooden_crate_02": "crate",
    "old_military_crate": "ammunition crate",
    "wooden_military_crate": "ammunition crate",
    "propane_tank": "gas bottle",
    "metal_jerrycan": "jerrycan",
    "wooden_bucket_01": "bucket",
    "wooden_barrels_01": "wooden barrels",
    "wooden_ladder": "ladder",
    "hand_truck": "sack truck",
    "utility_box_01": "junction box",
    "street_lamp_01": "street lamp",
}
FOUNDRES = "1k"


def node_matrix(n):
    if "matrix" in n:
        return np.array(n["matrix"], float).reshape(4, 4).T
    m = np.eye(4)
    x, y, z, w = n.get("rotation", (0, 0, 0, 1))
    m[:3, :3] = np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
                          [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
                          [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]]) * np.array(n.get("scale", (1, 1, 1)), float)[None, :]
    m[:3, 3] = n.get("translation", (0, 0, 0))
    return m


def found_pieces(folder, ident, what):
    """Of a fetched model's glTF, a glTF for each thing in it (a root node of its scene): that thing
    alone, its middle over the origin and its lowest point on the ground. Their manifest entries."""
    with open(os.path.join(folder, "%s_%s.gltf" % (ident, FOUNDRES)), encoding="utf8") as f:
        doc = json.load(f)
    nodes = doc["nodes"]

    def box(i, M, lo, hi, tris):
        n = nodes[i]
        M = M @ node_matrix(n)
        if "mesh" in n:
            for prim in doc["meshes"][n["mesh"]]["primitives"]:
                a = doc["accessors"][prim["attributes"]["POSITION"]]
                c = np.array([(x, y, z, 1.0) for x in (a["min"][0], a["max"][0]) for y in (a["min"][1], a["max"][1]) for z in (a["min"][2], a["max"][2])]) @ M.T
                lo, hi = np.minimum(lo, c[:, :3].min(0)), np.maximum(hi, c[:, :3].max(0))
                tris += doc["accessors"][prim["indices"]]["count"] // 3 if "indices" in prim else a["count"] // 3
        for k in n.get("children", []):
            lo, hi, tris = box(k, M, lo, hi, tris)
        return lo, hi, tris

    # what touches is one thing (a car and its wheels, a bin under its lid); what stands apart is another
    roots = doc["scenes"][doc.get("scene", 0)]["nodes"]
    boxes = [box(i, np.eye(4), np.full(3, 1e9), np.full(3, -1e9), 0) for i in roots]
    group = list(range(len(roots)))
    for a in range(len(roots)):
        for b in range(a):
            if boxes[a][2] and boxes[b][2] and np.all(boxes[a][0] - 0.03 <= boxes[b][1]) and np.all(boxes[b][0] - 0.03 <= boxes[a][1]):
                ga, gb = group[a], group[b]
                group = [gb if g == ga else g for g in group]
    things = [[k for k in range(len(roots)) if group[k] == g and boxes[k][2]] for g in sorted(set(group))]
    things = [t for t in things if t]
    out = []
    for n, t in enumerate(things):
        lo, hi = np.min([boxes[k][0] for k in t], 0), np.max([boxes[k][1] for k in t], 0)
        tris = sum(boxes[k][2] for k in t)
        if max(hi - lo) < 0.25:
            continue  # a bolt, a cap
        # the same file with these roots alone, under a node that moves them to the origin
        one = json.loads(json.dumps(doc))
        shift = [float(-(lo[0] + hi[0]) / 2), float(-lo[1]), float(-(lo[2] + hi[2]) / 2)]
        one["nodes"].append({"name": ident, "children": [roots[k] for k in t], "translation": shift})
        one["scenes"] = [{"nodes": [len(one["nodes"]) - 1]}]
        one["scene"] = 0
        name = ident.lower() if len(things) == 1 else "%s_%d" % (ident.lower(), n + 1)
        with open(os.path.join(folder, name + ".gltf"), "w") as f:
            json.dump(one, f, separators=(",", ":"))
        half = (hi - lo) / 2
        out.append({"name": name, "file": "found/%s/%s.gltf" % (ident, name), "kind": "found", "note": what, "source": "https://polyhaven.com/a/" + ident,
                    "size": [round(float(v), 2) for v in (hi - lo)], "min": [round(float(-half[0]), 2), 0.0, round(float(-half[2]), 2)],
                    "max": [round(float(half[0]), 2), round(float(hi[1] - lo[1]), 2), round(float(half[2]), 2)], "triangles": int(tris)})
    return out


def fetch_found(get):
    """Downloads the models of FOUND (glTF, its buffer and its maps), and lists what is in them."""
    root = os.path.join(OUT, "found")
    pieces, size = [], 0
    for ident, what in FOUND.items():
        folder = os.path.join(root, ident)
        try:
            files = json.loads(get("https://api.polyhaven.com/files/" + ident))
            entry = files["gltf"][FOUNDRES]["gltf"]
            for rel, part in [("%s_%s.gltf" % (ident, FOUNDRES), entry)] + list(entry.get("include", {}).items()):
                path = os.path.join(folder, rel.replace("/", os.sep))
                os.makedirs(os.path.dirname(path), exist_ok=True)
                if not os.path.exists(path) or os.path.getsize(path) != part["size"]:
                    get(part["url"], path)
                size += os.path.getsize(path)
            mine = found_pieces(folder, ident, what)
        except Exception as e:  # one model gone from the site is no reason to have none
            log("found: %s could not be had: %s" % (ident, e))
            continue
        pieces += mine
        log("found %-26s %s" % (ident, ", ".join("%s %.1f x %.1f x %.1f m" % (q["name"], q["size"][0], q["size"][1], q["size"][2]) for q in mine)))
    with open(os.path.join(root, "index.json"), "w") as f:
        json.dump({"source": "https://polyhaven.com (CC0)", "resolution": FOUNDRES, "structures": pieces}, f, indent=1)
    log("found: %d models, %d things, %.0f MB" % (len(FOUND), len(pieces), size / 1e6))


# A calibrated map's light rolls off toward white past this (linear), so a bright fleck scaled up does
# not clip
SHOULDER = 0.8
LUMA = np.array([0.2126, 0.7152, 0.0722])


def to_linear(srgb):
    return np.where(srgb <= 0.04045, srgb / 12.92, ((srgb + 0.055) / 1.055) ** 2.4)


def to_srgb(linear):
    return np.where(linear <= 0.0031308, linear * 12.92, 1.055 * np.power(np.maximum(linear, 0.0), 1.0 / 2.4) - 0.055)


def rolled(x):
    """Light past SHOULDER brought toward white, never to it: the same below it."""
    return np.where(x <= SHOULDER, x, SHOULDER + (1.0 - SHOULDER) * (1.0 - np.exp(-(x - SHOULDER) / (1.0 - SHOULDER))))


def calibrated(srgb, albedo):
    """An sRGB image (floats, 0 to 1) scaled in linear light so that its mean luminance is `albedo`:
    every channel of every pixel by one factor (the roll-off past SHOULDER aside), so its colours,
    its grain and the order of its tones are kept."""
    lin = to_linear(np.asarray(srgb, np.float32))
    k = albedo / max(float((lin @ LUMA).mean()), 1e-6)
    for _ in range(8):  # (the roll-off takes a little back)
        k *= albedo / max(float((rolled(lin * k) @ LUMA).mean()), 1e-6)
    return np.clip(to_srgb(rolled(lin * k)), 0.0, 1.0)


def colour_map(m, e, texdir):
    """The file in `texdir` a material of MATS (`m`, its set's entry `e`) is drawn with: its set's colour
    map, or where it has an `albedo` a calibrated copy of it beside it, made the first time it is asked
    for (the name says the albedo, so a new one is a new file). Without Pillow, the map as it is."""
    if "albedo" not in m:
        return e["color"]
    stem = os.path.splitext(e["color"])[0]
    name = "%s_a%03d.jpg" % (stem, round(m["albedo"] * 1000))
    path = os.path.join(texdir, name)
    if not os.path.exists(path):
        try:
            from PIL import Image
        except ImportError:
            log("no Pillow: %s is drawn as it was fetched, darker than it should be" % e["color"])
            return e["color"]
        img = np.asarray(Image.open(os.path.join(texdir, e["color"])).convert("RGB"), np.float32) / 255.0
        out = Image.fromarray(np.round(calibrated(img, m["albedo"]) * 255.0).astype(np.uint8))
        out.save(path + ".part", format="JPEG", quality=95, subsampling=0)
        os.replace(path + ".part", path)
        log("calibrated", name)
    return name


def recolour(folder):
    """Every glTF under `folder` whose materials are MATS' and name a colour map as fetched, or as an
    earlier albedo had it, names the one its material is drawn with now (colour_map). Nothing else
    in the file moves."""
    with open(os.path.join(TEXDIR, "index.json")) as f:
        sets = json.load(f)["sets"]
    changed = 0
    for top, _, files in os.walk(folder):
        for fname in files:
            if not fname.endswith(".gltf"):
                continue
            path = os.path.join(top, fname)
            with open(path) as f:
                doc = json.load(f)
            touched = False
            for mat in doc.get("materials", []):
                m = MATS.get(mat.get("name"))
                ref = mat.get("pbrMetallicRoughness", {}).get("baseColorTexture")
                if not m or "tex" not in m or ref is None:
                    continue
                e = sets[m["tex"]]
                image = doc["images"][doc["textures"][ref["index"]]["source"]]
                where, have = os.path.split(image["uri"])
                stem = os.path.splitext(e["color"])[0]
                if have != e["color"] and not have.startswith(stem + "_a"):
                    continue  # (a map of its own)
                want = colour_map(m, e, os.path.normpath(os.path.join(top, where)))
                if want != have:
                    image["uri"] = (where + "/" if where else "") + want
                    touched = True
            if touched:
                with open(path, "w") as f:
                    json.dump(doc, f, separators=(",", ":"))
                changed += 1
    log("recoloured", changed, "glTFs under", folder)


def fetch():
    """Downloads the colour, normal (GL) and AO/roughness/metal maps of each material and lists them."""
    os.makedirs(TEXDIR, exist_ok=True)
    index = {}

    def get(url, path=None):
        req = urllib.request.Request(url, headers={"User-Agent": AGENT})
        with urllib.request.urlopen(req, timeout=120) as r:
            data = r.read()
        if path:
            with open(path, "wb") as f:
                f.write(data)
        return data

    for name, m in MATS.items():
        if "tex" not in m:
            continue
        files = json.loads(get("https://api.polyhaven.com/files/" + m["tex"]))
        entry = {"metal": "Metal" in files}
        for key, slot in (("Diffuse", "color"), ("nor_gl", "normal"), ("arm", "arm")):
            url = files[key][RES]["jpg"]["url"]
            fname = url.rsplit("/", 1)[1]
            path = os.path.join(TEXDIR, fname)
            if not os.path.exists(path) or os.path.getsize(path) != files[key][RES]["jpg"]["size"]:
                get(url, path)
                log("fetched", fname, "%.1f MB" % (os.path.getsize(path) / 1e6))
            entry[slot] = fname
        index[m["tex"]] = entry
        colour_map(m, entry, TEXDIR)  # (and the copy its glTFs name, where it has one)
    with open(os.path.join(TEXDIR, "index.json"), "w") as f:
        json.dump({"source": "https://polyhaven.com (CC0)", "resolution": RES, "sets": index}, f, indent=1)
    log("textures", len(index), "sets")
    fetch_found(get)


# ------------------------------------------------------------------ maths
def T(x=0.0, y=0.0, z=0.0):
    m = np.eye(4)
    m[:3, 3] = (x, y, z)
    return m


def R(axis, a):
    c, s = math.cos(a), math.sin(a)
    m = np.eye(4)
    if axis == "x":
        m[1, 1], m[1, 2], m[2, 1], m[2, 2] = c, -s, s, c
    elif axis == "y":
        m[0, 0], m[0, 2], m[2, 0], m[2, 2] = c, s, -s, c
    else:
        m[0, 0], m[0, 1], m[1, 0], m[1, 1] = c, -s, s, c
    return m


def unit(v):
    v = np.asarray(v, float)
    n = np.linalg.norm(v)
    return v / n if n > 1e-12 else v


def frame(o, X, Z):
    """A frame at `o` with local x along X and local z along Z; local -y (X cross Z) is its outside."""
    Z = unit(Z)
    X = np.asarray(X, float)
    X = unit(X - Z * float(np.dot(X, Z)))
    m = np.eye(4)
    m[:3, 0], m[:3, 1], m[:3, 2], m[:3, 3] = X, np.cross(Z, X), Z, o
    return m


def faces(x0, y0, x1, y1, z=0.0, t=0.0):
    """Frames of the four walls of a box, x running anticlockwise seen from above and y inwards, with
    the length of each. With a thickness the side walls stand between the front and the back ones."""
    up = (0, 0, 1)
    return {
        "front": (frame((x0, y0, z), (1, 0, 0), up), x1 - x0),
        "right": (frame((x1, y0 + t, z), (0, 1, 0), up), y1 - y0 - 2 * t),
        "back": (frame((x1, y1, z), (-1, 0, 0), up), x1 - x0),
        "left": (frame((x0, y1 - t, z), (0, -1, 0), up), y1 - y0 - 2 * t),
    }


def above(V, I, h):
    """What of a mesh is over a cut: `V` its vertex arrays (a row a vertex each), `I` its triangles,
    `h` each vertex height over the cut. Triangles across the cut are cut along it, their new vertices
    between the old by every array. Returns the arrays and the triangles, no vertex left unused."""
    I = np.asarray(I).reshape(-1, 3)
    h = np.asarray(h, float)
    up = h[I] >= 0
    n = up.sum(1)
    tris, more, count = [I[n == 3]], [[] for _ in V], len(h)
    for k in (1, 2):
        T, u = I[n == k], up[n == k]
        if not len(T):
            continue
        # the one vertex on its side of the cut first, the others in the order they were
        lone = np.argmax(u if k == 1 else ~u, axis=1)
        a, b, c = np.take_along_axis(T, (lone[:, None] + np.arange(3)) % 3, 1).T
        tb, tc = h[a] / (h[a] - h[b]), h[a] / (h[a] - h[c])
        ab = count + np.arange(len(T))
        ac = ab + len(T)
        count += 2 * len(T)
        for arr, new in zip(V, more):
            new.append(arr[a] + (arr[b] - arr[a]) * tb[:, None])
            new.append(arr[a] + (arr[c] - arr[a]) * tc[:, None])
        tris += [np.stack([a, ab, ac], 1)] if k == 1 else [np.stack([ab, b, c], 1), np.stack([ab, c, ac], 1)]
    I = np.concatenate(tris)
    V = [np.concatenate([arr] + new) for arr, new in zip(V, more)]
    used = np.unique(I)
    to = np.zeros(count, np.int64)
    to[used] = np.arange(len(used))
    return [arr[used] for arr in V], to[I]


def smooth(x):
    x = np.clip(x, 0.0, 1.0)
    return x * x * (3.0 - 2.0 * x)


def _hash(i, j, seed):
    n = (i * 374761393 + j * 668265263 + seed * 2246822519) & 0xffffffff
    n = ((n ^ (n >> 13)) * 1274126177) & 0xffffffff
    return ((n ^ (n >> 16)) & 0xffff) / 65535.0


def vnoise(x, y=0.0, seed=0):
    xi, yi = math.floor(x), math.floor(y)
    fx, fy = x - xi, y - yi
    fx, fy = fx * fx * (3 - 2 * fx), fy * fy * (3 - 2 * fy)
    a, b = _hash(xi, yi, seed), _hash(xi + 1, yi, seed)
    c, d = _hash(xi, yi + 1, seed), _hash(xi + 1, yi + 1, seed)
    return (a + (b - a) * fx) * (1 - fy) + (c + (d - c) * fx) * fy


def fbm(x, y=0.0, seed=0):
    return 0.55 * vnoise(x, y, seed) + 0.3 * vnoise(2.1 * x, 2.1 * y, seed + 1) + 0.15 * vnoise(4.3 * x, 4.3 * y, seed + 2)


def const(v):
    return lambda x: v


# ------------------------------------------------------------------ the mesh builder
HEXA_FACES = ((0, 3, 2, 1), (4, 5, 6, 7), (0, 1, 5, 4), (1, 2, 6, 5), (2, 3, 7, 6), (3, 0, 4, 7))


class Builder:
    """Collects triangles by material: positions, normals, texture coordinates in metres over the
    tile of the material, and a colour that tints one part against the next and darkens the foot."""

    def __init__(self, name, seed=1):
        self.name = name
        self.rng = random.Random(seed)
        self.seed = seed
        self.M = np.eye(4)
        self.parts = {}
        self.meta = {}
        self.grow = {}                              # where plants take hold, by kind (sprout)
        self.grime = True                           # what is near the ground is darker; not what lies on it (a road)
        self.grng = random.Random(seed * 7919 + 1)  # its own dice, so marking them moves no geometry

    @contextmanager
    def at(self, x=0.0, y=0.0, z=0.0, rz=0.0, ry=0.0, rx=0.0, M=None):
        old = self.M
        m = M if M is not None else T(x, y, z) @ R("z", rz) @ R("y", ry) @ R("x", rx)
        self.M = old @ m
        try:
            yield
        finally:
            self.M = old

    def tint(self, spread=0.16, hue=0.05, base=1.0):
        r = self.rng
        v = base * (1.0 - spread * r.random())
        return np.array([v * (1 + hue * (r.random() - 0.5)), v, v * (1 + hue * (r.random() - 0.5))])

    def uvo(self):
        return np.array([self.rng.random(), self.rng.random()])

    def world(self, p):
        return np.asarray(p, float) @ self.M[:3, :3].T + self.M[:3, 3]

    # ---- where plants take hold: "foot" (the ground by a wall), "floor" (a floor or slab open to
    # the weather), "roof" (a flat roof or deck), "rubble" (a heap). The manifest lists them (`grow`).
    def sprout(self, kind, pts):
        self.grow.setdefault(kind, []).extend(self.world(np.asarray(pts, float).reshape(-1, 3)).tolist())

    def sprout_line(self, kind, p0, p1, every=1.0, z=0.0):
        p0, p1 = np.asarray(p0, float), np.asarray(p1, float)
        n = max(1, int(float(np.linalg.norm(p1 - p0)) / every))
        for i in range(n):
            q = p0 + (p1 - p0) * (i + self.grng.random()) / n
            self.sprout(kind, [(q[0], q[1], z)])

    def sprout_round(self, x0, y0, x1, y1, off=0.3, every=1.0, kind="foot"):
        """Along the outside of a rectangle, `off` from it."""
        c = [(x0 - off, y0 - off), (x1 + off, y0 - off), (x1 + off, y1 + off), (x0 - off, y1 + off)]
        for a, e in zip(c, c[1:] + c[:1]):
            self.sprout_line(kind, a, e, every)

    def sprout_area(self, kind, x0, y0, x1, y1, z=0.0, per=0.2):
        """`per` to the square metre over a rectangle at height z."""
        for _ in range(int((x1 - x0) * (y1 - y0) * per + 0.5)):
            self.sprout(kind, [(self.grng.uniform(x0, x1), self.grng.uniform(y0, y1), z)])

    def sprout_about(self, x, y, r=0.7, n=3, kind="foot"):
        for _ in range(n):
            self.sprout(kind, [(x + self.grng.uniform(-r, r), y + self.grng.uniform(-r, r), 0.0)])

    def emit(self, mat, P, N, UV, I, tint=None):
        P = np.asarray(P, float).reshape(-1, 3)
        N = np.asarray(N, float).reshape(-1, 3)
        UV = np.asarray(UV, float).reshape(-1, 2)
        Pw = P @ self.M[:3, :3].T + self.M[:3, 3]
        Nw = N @ self.M[:3, :3].T
        if tint is None:
            tint = self.tint()
        if mat == "glass":
            C = np.ones((len(P), 3))
        else:
            g = 0.68 + 0.32 * smooth(Pw[:, 2] / 0.5) if self.grime else np.ones(len(Pw))
            C = g[:, None] * np.asarray(tint, float)[None, :]
        part = self.parts.setdefault(mat, {"P": [], "N": [], "UV": [], "C": [], "I": [], "n": 0})
        part["I"].append(np.asarray(I, np.uint32).reshape(-1, 3) + part["n"])
        part["P"].append(Pw)
        part["N"].append(Nw)
        part["UV"].append(UV)
        part["C"].append(C)
        part["n"] += len(P)

    # ---- flat pieces
    def quad(self, mat, pts, uvs, tint=None):
        P = np.asarray(pts, float)
        n = np.cross(P[1] - P[0], P[3] - P[0])
        if np.linalg.norm(n) < 1e-10:
            n = np.cross(P[2] - P[1], P[0] - P[1])
        if np.linalg.norm(n) < 1e-10:
            return
        self.emit(mat, P, np.tile(unit(n), (4, 1)), uvs, [(0, 1, 2), (0, 2, 3)], tint)

    def tri(self, mat, pts, uvs, tint=None):
        P = np.asarray(pts, float)
        n = np.cross(P[1] - P[0], P[2] - P[0])
        if np.linalg.norm(n) > 1e-10:
            self.emit(mat, P, np.tile(unit(n), (3, 1)), uvs, [(0, 1, 2)], tint)

    def hexa(self, mat, P8, grain=None, tint=None, skip=()):
        """A six-sided solid from its eight corners (the lower four anticlockwise, then the upper),
        mapped by box projection in its own frame; `grain` is the axis the wood runs along."""
        P8 = np.asarray(P8, float)
        sc = SCALE[mat]
        uo = self.uvo()
        if tint is None:
            tint = self.tint()
        for k, f in enumerate(HEXA_FACES):
            if k in skip:
                continue
            p = P8[list(f)]
            n = np.cross(p[1] - p[0], p[3] - p[0])
            if np.linalg.norm(n) < 1e-10:
                continue
            ax = int(np.argmax(np.abs(n)))
            if grain is not None and grain != ax:
                other = 3 - ax - grain
                uv = np.stack([p[:, other], -p[:, grain]], 1)
            elif ax == 2:
                uv = np.stack([p[:, 0], p[:, 1]], 1)
            else:
                uv = np.stack([p[:, 1 - ax], -p[:, 2]], 1)
            self.quad(mat, p, uv / sc + uo, tint)

    def box(self, mat, lo, hi, top=None, bottom=None, **kw):
        """An axis-aligned box; `top` = (z at x0, z at x1) slopes its top, `bottom` its underside."""
        (x0, y0, z0), (x1, y1, z1) = lo, hi
        zl, zr = top if top is not None else (z1, z1)
        bl, br = bottom if bottom is not None else (z0, z0)
        self.hexa(mat, [(x0, y0, bl), (x1, y0, br), (x1, y1, br), (x0, y1, bl),
                        (x0, y0, zl), (x1, y0, zr), (x1, y1, zr), (x0, y1, zl)], **kw)

    def beam(self, mat, p0, p1, wx, wy, up=(0, 0, 1), grain=True, **kw):
        """A bar from p0 to p1: wx wide across (level, for a level or sloping bar), wy deep."""
        p0, p1 = np.asarray(p0, float), np.asarray(p1, float)
        d = p1 - p0
        L = float(np.linalg.norm(d))
        if L < 1e-6:
            return
        Z = d / L
        X = np.cross(up, Z)
        if np.linalg.norm(X) < 1e-6:
            X = np.array([1.0, 0.0, 0.0])
        with self.at(M=frame(p0, X, Z)):
            self.box(mat, (-wx / 2, -wy / 2, 0.0), (wx / 2, wy / 2, L), grain=2 if grain else None, **kw)

    def prism(self, mat, poly, z0, z1, top=None, bottom=None, tint=None):
        """An upright prism over a convex outline given anticlockwise."""
        poly = [np.asarray(p, float) for p in poly]
        n = len(poly)
        if tint is None:
            tint = self.tint()
        sc = SCALE[mat]
        run = 0.0
        for i in range(n):
            a, b = poly[i], poly[(i + 1) % n]
            ln = float(np.linalg.norm(b - a))
            self.quad(mat, [(a[0], a[1], z0), (b[0], b[1], z0), (b[0], b[1], z1), (a[0], a[1], z1)],
                      np.array([(run, -z0), (run + ln, -z0), (run + ln, -z1), (run, -z1)]) / sc, tint)
            run += ln
        c = sum(poly) / n
        for m_, z, flip in ((top or mat, z1, False), (bottom or mat, z0, True)):
            P = np.array([(c[0], c[1], z)] + [(p[0], p[1], z) for p in poly])
            I = [(0, i + 1, (i + 1) % n + 1) for i in range(n)]
            if flip:
                I = [(a, c_, b) for a, b, c_ in I]
            N = np.tile((0.0, 0.0, -1.0 if flip else 1.0), (n + 1, 1))
            self.emit(m_, P, N, P[:, :2] / SCALE[m_], I, tint)

    # ---- curved pieces
    def grid(self, mat, P, UV, tint=None, flip=False, wrap=False):
        """A sheet of points P[row][column], smooth shaded; its front is column cross row."""
        P = np.asarray(P, float)
        h, w = P.shape[:2]
        du = P[:, 1:] - P[:, :-1]
        dv = P[1:, :] - P[:-1, :]
        fn = np.cross(du[:-1], dv[:, :-1]) + np.cross(du[1:], dv[:, 1:])
        N = np.zeros_like(P)
        N[:-1, :-1] += fn
        N[1:, :-1] += fn
        N[:-1, 1:] += fn
        N[1:, 1:] += fn
        if wrap:
            s = N[:, 0] + N[:, -1]
            N[:, 0] = s
            N[:, -1] = s
        ln = np.linalg.norm(N, axis=-1, keepdims=True)
        N = np.where(ln > 1e-12, N / np.maximum(ln, 1e-12), np.array([0.0, 0.0, 1.0]))
        j, i = np.meshgrid(np.arange(h - 1), np.arange(w - 1), indexing="ij")
        a = (j * w + i).ravel()
        I = np.concatenate([np.stack([a, a + 1, a + w + 1], 1), np.stack([a, a + w + 1, a + w], 1)])
        if flip:
            I = I[:, ::-1]
            N = -N
        self.emit(mat, P.reshape(-1, 3), N.reshape(-1, 3), np.asarray(UV, float).reshape(-1, 2), I, tint)

    def lathe(self, mat, prof, segs=16, tint=None, a0=0.0, a1=2 * math.pi, flip=False):
        """Turns a profile of (radius, z) about z; outside faces out for a profile given upwards."""
        prof = np.asarray(prof, float)
        th = np.linspace(a0, a1, segs + 1)
        r, z = prof[:, 0][:, None], prof[:, 1][:, None]
        P = np.stack([r * np.cos(th), r * np.sin(th), z + 0 * th], -1)
        s = np.concatenate([[0.0], np.cumsum(np.hypot(np.diff(prof[:, 0]), np.diff(prof[:, 1])))])[:, None]
        sc = SCALE[mat]
        uo = self.uvo()
        UV = np.stack([th * float(prof[:, 0].max()) / sc + uo[0] + 0 * s, -s / sc + uo[1] + 0 * th], -1)
        self.grid(mat, P, UV, tint, flip=flip, wrap=abs(a1 - a0 - 2 * math.pi) < 1e-6)

    def disc(self, mat, r, z, up=True, segs=16, tint=None):
        th = np.linspace(0, 2 * math.pi, segs + 1)[:-1]
        P = np.concatenate([[(0.0, 0.0, z)], np.stack([r * np.cos(th), r * np.sin(th), z + 0 * th], 1)])
        I = [(0, i + 1, (i + 1) % segs + 1) for i in range(segs)]
        if not up:
            I = [(a, c, b) for a, b, c in I]
        self.emit(mat, P, np.tile((0.0, 0.0, 1.0 if up else -1.0), (segs + 1, 1)), P[:, :2] / SCALE[mat] + self.uvo(), I, tint)

    def tube(self, mat, p0, p1, r, segs=8, caps=True, r1=None, tint=None):
        p0, p1 = np.asarray(p0, float), np.asarray(p1, float)
        d = p1 - p0
        L = float(np.linalg.norm(d))
        if L < 1e-6:
            return
        Z = d / L
        X = np.cross((0, 0, 1), Z)
        if np.linalg.norm(X) < 1e-6:
            X = np.array([1.0, 0.0, 0.0])
        r1 = r if r1 is None else r1
        if tint is None:
            tint = self.tint()
        with self.at(M=frame(p0, X, Z)):
            self.lathe(mat, [(r, 0.0), (r1, L)], segs, tint)
            if caps:
                self.disc(mat, r, 0.0, False, segs, tint)
                self.disc(mat, r1, L, True, segs, tint)

    def ring(self, mat, r, z, rt, n=24, segs=6, tint=None):
        """A hoop of radius r at height z, of straight lengths of tube."""
        if tint is None:
            tint = self.tint()
        for i in range(n):
            a, b = 2 * math.pi * i / n, 2 * math.pi * (i + 1) / n
            self.tube(mat, (r * math.cos(a), r * math.sin(a), z), (r * math.cos(b), r * math.sin(b), z), rt, segs, False, tint=tint)

    def mound(self, mat, rx, ry, h, rings=7, segs=18, tint=None):
        """A heap: a lumpy dome whose rim goes under the ground."""
        seed = self.rng.randrange(1 << 20)
        th = np.linspace(0, 2 * math.pi, segs + 1)
        P = np.zeros((rings + 1, segs + 1, 3))
        for j in range(rings + 1):
            q = j / rings
            for i in range(segs + 1):
                c, s = math.cos(th[i]), math.sin(th[i])
                rad = q * (0.8 + 0.4 * vnoise(c * 1.5 + 7, s * 1.5 + 7, seed))
                x, y = rx * rad * c, ry * rad * s
                z = h * (1 - q * q) ** 1.3 * (0.35 + 1.3 * fbm(x * 1.1 + 3, y * 1.1 + 3, seed)) - 0.08 * q ** 4
                P[j, i] = (x, y, z)
        self.grid(mat, P, P[..., :2] / SCALE[mat] + self.uvo(), tint, flip=True)
        for _ in range(max(2, int(rx * ry * 1.2))):
            self.sprout("rubble", [P[self.grng.randrange(1, rings - 1), self.grng.randrange(segs)]])

    # ---- sheet metal
    def sheet(self, mat, w, l0, l1=None, pitch=0.076, depth=0.018, per=5, rows=1, cuts=(), bend=0.0,
              shape=None, tint=None):
        """A corrugated sheet standing in x-z, its outside to -y: w across, l0 long at x = 0 and l1
        at x = w. `shape` moves its points (an arch); `bend` bows its top outwards."""
        l1 = l0 if l1 is None else l1
        n = max(2, int(math.ceil(w / pitch * per)))
        x = np.linspace(0.0, w, n + 1)
        off = 0.5 * depth * np.sin(2 * math.pi * x / pitch)
        arc = np.concatenate([[0.0], np.cumsum(np.hypot(np.diff(x), np.diff(off)))])
        lx = l0 + (l1 - l0) * x / w
        zr = [np.zeros(n + 1)]
        for c in sorted(cuts):
            if 0.05 < c < min(l0, l1) - 0.05:
                zr.append(np.full(n + 1, float(c)))
        for j in range(1, rows):
            zr.append(lx * j / rows)
        zr.append(lx)
        Z = np.stack(zr)
        P = np.stack([np.broadcast_to(x, Z.shape), np.broadcast_to(off, Z.shape), Z], -1).copy()
        if bend:
            P[..., 1] -= bend * (Z / max(l0, l1)) ** 2
        if shape is not None:
            P = shape(P)
        sc = SCALE[mat]
        uo = self.uvo()
        UV = np.stack([np.broadcast_to(arc, Z.shape) / sc + uo[0], -Z / sc + uo[1]], -1)
        self.grid(mat, P, UV, tint)

    def ribbed(self, mat, w, l, prof, period, tint=None):
        """A pressed sheet (a container side) standing in x-z: `prof` is (x, depth inwards) over one
        period, flat faces between its points."""
        pts = []
        x = 0.0
        while x < w - 1e-6:
            for dx, d in prof:
                if x + dx < w - 1e-6:
                    pts.append((x + dx, d))
            x += period
        pts.append((w, 0.0))
        sc = SCALE[mat]
        uo = self.uvo()
        if tint is None:
            tint = self.tint()
        run = 0.0
        zs = [0.0, 0.5, l] if l > 0.9 and abs(self.M[2, 2]) > 0.9 else [0.0, l]
        for (xa, da), (xb, db) in zip(pts[:-1], pts[1:]):
            ln = math.hypot(xb - xa, db - da)
            for za, zb in zip(zs[:-1], zs[1:]):
                self.quad(mat, [(xa, da, za), (xb, db, za), (xb, db, zb), (xa, da, zb)],
                          np.array([(run, -za), (run + ln, -za), (run + ln, -zb), (run, -zb)]) / sc + uo, tint)
            run += ln

    def clad(self, mat, xa, xb, top, z0=0.03, cover=0.76, lap=0.07, missing=0.0, loose=0.0, pitch=0.076,
             depth=0.018, per=5, minlen=0.15, rows=1, shape=None, bend=0.0, jit=0.0):
        """Corrugated sheets side by side along x from xa to xb, from z0 up to top(x); returns the
        places left bare (x, width, length)."""
        topf = top if callable(top) else const(top)
        upright = abs(self.M[2, 2]) > 0.9
        gone = []
        x, k = xa, 0
        while x < xb - 0.03:
            w = min(cover, xb - x)
            ws = min(w + lap, xb - x)
            j = self.rng.uniform(-jit, 0.0)
            h0, h1 = topf(x) - z0 + j, topf(x + ws) - z0 + j
            k += 1
            if max(h0, h1) < minlen:
                x += w
                continue
            h0, h1 = max(h0, 0.02), max(h1, 0.02)
            if self.rng.random() < missing:
                gone.append((x, ws, max(h0, h1)))
                x += w
                continue
            yo = -0.012 - 0.004 * (k % 2)
            cuts = [0.5 - z0] if upright and z0 < 0.2 and min(h0, h1) > 0.9 else []
            kw = dict(pitch=pitch, depth=depth, per=per, cuts=cuts, rows=rows, shape=shape, tint=self.tint(0.2, 0.06))
            m = self.rng.choice(mat) if isinstance(mat, (list, tuple)) else mat
            if self.rng.random() < loose:
                hm = max(h0, h1)
                with self.at(x, yo, z0 + hm, rx=-math.radians(self.rng.uniform(2, 7))):
                    with self.at(0, 0, -hm):
                        self.sheet(m, ws, h0, h1, bend=0.06, **dict(kw, rows=max(rows, 4), cuts=[]))
            else:
                with self.at(x, yo, z0 + self.rng.uniform(-0.015, 0.015)):
                    self.sheet(m, ws, h0, h1, bend=bend, **kw)
            x += w
        return gone

    def boards(self, mat, xa, xb, top, z0=0.03, bw=0.15, th=0.022, gap=(0.004, 0.02), missing=0.05,
               broken=0.06, loose=0.04, jit=0.0):
        """Upright boards along x from xa to xb, from z0 to top(x), their outside at -y."""
        topf = top if callable(top) else const(top)
        r = self.rng
        x = xa
        while x < xb - 0.03:
            w = min(bw * r.uniform(0.85, 1.15), xb - x)
            j = r.uniform(-jit, jit)
            h0, h1 = topf(x) + j, topf(x + w) + j
            za = z0 + r.uniform(-0.015, 0.03)
            q = r.random()
            if min(h0, h1) - za > 0.08 and q >= missing:
                if q < missing + broken:
                    f = r.uniform(0.3, 0.75)
                    if r.random() < 0.5:
                        h0 = za + f * (min(h0, h1) - za)
                        h1 = h0 + r.uniform(-0.1, 0.1)
                    else:
                        za = za + f * (min(h0, h1) - za)
                tint = self.tint(0.25, 0.07)
                m = r.choice(mat) if isinstance(mat, (list, tuple)) else mat
                if r.random() < loose:
                    pz = max(h0, h1) - 0.06
                    with self.at(x + w / 2, 0, pz, ry=r.uniform(-0.22, 0.22)):
                        self.box(m, (-w / 2, -th, za - pz), (w / 2, 0.0, 0.0), top=(h0 - pz, h1 - pz), grain=2, tint=tint)
                else:
                    self.box(m, (x, -th, za), (x + w, 0.0, 0.0), top=(h0, h1), grain=2, tint=tint)
            x += w + r.uniform(*gap)

    # ---- masonry
    def wall(self, L, top, t, out, inn=None, cut=None, openings=(), base=-1.0, step=None, ends=(True, True),
             breaks=(), tints=None, uvo=None):
        """A solid wall along x, its outer face at y = 0 and its thickness inwards, with openings
        (x0, x1, z0, z1) cut through it. `top` is a height or a function of x; with `step` the top
        is cut in columns that wide, each level, as a broken wall is."""
        inn = inn or out
        cut = cut or out
        topf = top if callable(top) else const(top)
        ops = [(max(0.0, a), min(L, b), c, d) for a, b, c, d in openings]
        xs = {0.0, float(L)}
        for a, b, c, d in ops:
            xs.update((a, b))
        xs.update(breaks)
        if step:
            n = max(1, int(round(L / step)))
            xs.update(L * i / n for i in range(1, n))
        xs = sorted(xs)
        xs = [x for i, x in enumerate(xs) if i == 0 or x - xs[i - 1] > 1e-5]
        cols = []
        for x0, x1 in zip(xs[:-1], xs[1:]):
            if step:
                h0 = h1 = topf(0.5 * (x0 + x1))
            else:
                h0, h1 = topf(x0), topf(x1)
            ivs, cur = [], base
            for a, b, c, d in sorted(ops, key=lambda o: o[2]):
                if a <= x0 + 1e-6 and b >= x1 - 1e-6:
                    if c >= min(h0, h1):
                        continue
                    if c > cur:
                        ivs.append((cur, c, c))
                    cur = max(cur, d)
            if cur < min(h0, h1) - 1e-6:
                ivs.append((cur, h0, h1))
            cols.append((x0, x1, ivs))

        def bare(a, b, others):
            segs = [(a, b)]
            for lo, hi in others:
                nxt = []
                for s0, s1 in segs:
                    if hi <= s0 or lo >= s1:
                        nxt.append((s0, s1))
                    else:
                        if lo > s0:
                            nxt.append((s0, lo))
                        if hi < s1:
                            nxt.append((hi, s1))
                segs = nxt
            return [(p, q) for p, q in segs if q - p > 1e-4]

        so, si, sc = SCALE[out], SCALE[inn], SCALE[cut]
        uo, ui, uc = self.uvo(), self.uvo(), self.uvo()
        to, ti, tc = self.tint(0.1, 0.03), self.tint(0.1, 0.03, 0.92), self.tint(0.1, 0.03, 0.9)
        if tints is not None:
            to = to if tints[0] is None else np.asarray(tints[0], float)
            ti = ti if tints[1] is None else np.asarray(tints[1], float)
        if uvo is not None:
            uo = np.asarray(uvo, float)
        for i, (x0, x1, ivs) in enumerate(cols):
            for za, zb0, zb1 in ivs:
                spans = [(za, 0.5, 0.5), (0.5, zb0, zb1)] if za < 0.2 and min(zb0, zb1) > 0.9 else [(za, zb0, zb1)]
                for a, b0, b1 in spans:
                    self.quad(out, [(x0, 0, a), (x1, 0, a), (x1, 0, b1), (x0, 0, b0)],
                              np.array([(x0, -a), (x1, -a), (x1, -b1), (x0, -b0)]) / so + uo, to)
                    self.quad(inn, [(x1, t, a), (x0, t, a), (x0, t, b0), (x1, t, b1)],
                              np.array([(L - x1, -a), (L - x0, -a), (L - x0, -b0), (L - x1, -b1)]) / si + ui, ti)
                self.quad(cut, [(x0, 0, zb0), (x1, 0, zb1), (x1, t, zb1), (x0, t, zb0)],
                          np.array([(x0, 0), (x1, 0), (x1, t), (x0, t)]) / sc + uc, tc)
                if za > base + 1e-6:
                    self.quad(cut, [(x0, t, za), (x1, t, za), (x1, 0, za), (x0, 0, za)],
                              np.array([(x0, t), (x1, t), (x1, 0), (x0, 0)]) / sc + uc, tc)
                for side in (0, 1):
                    j = i - 1 if side == 0 else i + 1
                    if 0 <= j < len(cols):
                        others = [(a_, b0_ if side == 1 else b1_) for a_, b0_, b1_ in cols[j][2]]
                        fm, fs, fu, ft = cut, sc, uc, tc
                    elif ends[side]:
                        others = []
                        fm, fs, fu, ft = out, so, uo, to
                    else:
                        continue
                    x = x0 if side == 0 else x1
                    for a, b in bare(za, zb0 if side == 0 else zb1, others):
                        ys = (t, 0.0) if side == 0 else (0.0, t)
                        self.quad(fm, [(x, ys[0], a), (x, ys[1], a), (x, ys[1], b), (x, ys[0], b)],
                                  np.array([(ys[0], -a), (ys[1], -a), (ys[1], -b), (ys[0], -b)]) / fs + fu, ft)

    # ---- fittings
    def pane(self, w, h, hole=False):
        """Glass in x-z: whole, or broken round a hole with shards left at the frame."""
        r = self.rng
        if not hole:
            self.quad("glass", [(0, 0, 0), (w, 0, 0), (w, 0, h), (0, 0, h)], np.zeros((4, 2)))
            return
        cx, cz = w * r.uniform(0.3, 0.7), h * r.uniform(0.3, 0.7)
        angs = [2 * math.pi * (i + r.uniform(-0.3, 0.3)) / 11 for i in range(11)]
        angs += [math.atan2(z - cz, x - cx) % (2 * math.pi) for x in (0, w) for z in (0, h)]
        ring = []
        for a in sorted(a % (2 * math.pi) for a in angs):
            dx, dz = math.cos(a), math.sin(a)
            tx = ((w - cx) / dx if dx > 0 else -cx / dx) if abs(dx) > 1e-9 else 1e9
            tz = ((h - cz) / dz if dz > 0 else -cz / dz) if abs(dz) > 1e-9 else 1e9
            tt = min(tx, tz)
            keep = r.uniform(0.12, 0.7)
            ring.append(((cx + dx * tt, cz + dz * tt), (cx + dx * tt * (1 - keep), cz + dz * tt * (1 - keep))))
        for (o0, i0), (o1, i1) in zip(ring, ring[1:] + ring[:1]):
            self.quad("glass", [(o0[0], 0, o0[1]), (o1[0], 0, o1[1]), (i1[0], 0, i1[1]), (i0[0], 0, i0[1])], np.zeros((4, 2)))

    def window(self, w, h, nx=2, nz=3, mat="rust", bar=0.035, broken=0.6, gone=0.25, d=0.025):
        """A glazed frame filling x 0..w, z 0..h about y = 0, its panes whole, broken or gone."""
        g = 2 if mat in ("planks", "boards", "timber") else None
        t = self.tint(0.15)
        self.box(mat, (0, -d, 0), (bar, d, h), grain=g, tint=t)
        self.box(mat, (w - bar, -d, 0), (w, d, h), grain=g, tint=t)
        self.box(mat, (bar, -d, 0), (w - bar, d, bar), grain=0 if g else None, tint=t)
        self.box(mat, (bar, -d, h - bar), (w - bar, d, h), grain=0 if g else None, tint=t)
        m = bar * 0.6
        cw, ch = (w - 2 * bar) / nx, (h - 2 * bar) / nz
        for i in range(1, nx):
            self.box(mat, (bar + i * cw - m / 2, -d * 0.7, bar), (bar + i * cw + m / 2, d * 0.7, h - bar), grain=g, tint=t)
        for j in range(1, nz):
            self.box(mat, (bar, -d * 0.7, bar + j * ch - m / 2), (w - bar, d * 0.7, bar + j * ch + m / 2), grain=0 if g else None, tint=t)
        for i in range(nx):
            for j in range(nz):
                q = self.rng.random()
                if q < gone:
                    continue
                with self.at(bar + i * cw + m / 2, 0, bar + j * ch + m / 2):
                    self.pane(cw - m, ch - m, q < gone + broken)

    def ladder(self, p0, p1, width=0.42, mat="rust", side=(1, 0, 0), spacing=0.3, timber=False):
        p0, p1 = np.asarray(p0, float), np.asarray(p1, float)
        d = p1 - p0
        L = float(np.linalg.norm(d))
        sd = np.asarray(side, float)
        sd = unit(sd - d * float(np.dot(sd, d)) / (L * L)) * width / 2
        t = self.tint(0.15)
        for sg in (-1, 1):
            if timber:
                self.beam(mat, p0 + sg * sd, p1 + sg * sd, 0.09, 0.045, up=sd, tint=t)
            else:
                self.tube(mat, p0 + sg * sd, p1 + sg * sd, 0.02, 6, tint=t)
        n = int(L / spacing)
        for i in range(1, n + 1):
            c = p0 + d * (i / (n + 1))
            if timber:
                self.beam(mat, c - sd, c + sd, 0.06, 0.03, up=d, tint=self.tint(0.2))
            else:
                self.tube(mat, c - sd, c + sd, 0.012, 6, False, tint=t)

    def plank_door(self, w, h, mat="timber", th=0.022):
        """A ledged and braced door from its hinge edge (x = 0) to x = w, its face at -y."""
        n = max(3, int(round(w / 0.16)))
        for i in range(n):
            self.box(mat, (i * w / n + 0.002, -th, 0.0), ((i + 1) * w / n - 0.002, 0.0, h + self.rng.uniform(-0.01, 0.01)),
                     grain=2, tint=self.tint(0.25, 0.07))
        t = self.tint(0.2, 0.05, 0.85)
        for z in (0.18 * h / 2, h / 2, h - 0.18 * h / 2):
            self.box(mat, (0.03, 0.0, z - 0.06), (w - 0.03, th, z + 0.06), grain=0, tint=t)
        for za, zb in ((0.09 * h + 0.06, h / 2 - 0.06), (h / 2 + 0.06, h - 0.09 * h - 0.06)):
            self.beam(mat, (0.06, th / 2, za), (w - 0.06, th / 2, zb), 0.1, th, up=(0, 1, 0), tint=t)


# ------------------------------------------------------------------ the structures
UP = (0, 0, 1)
TIN = ["tin"] * 7 + ["rust"]
WOOD = ["boards"] * 5 + ["planks"]


def door(x, y, width, height, fx, fy):
    """A way in for the manifest: the middle of its threshold, its size, and the way out of it."""
    return {"at": [x, y, 0.0], "width": width, "height": height, "facing": [fx, fy]}


def tin_shed(b):
    W, D, HF, HB = 3.2, 4.4, 2.55, 2.15
    x0, x1, y0, y1 = -W / 2, W / 2, -D / 2, D / 2
    P = 0.09

    def roofz(y):
        return HF + (HB - HF) * (y - y0) / D

    DX, DW, DH = -0.35, 0.9, 2.0
    posts = [(px, py) for px in (x0 + P / 2, x1 - P / 2) for py in (y0 + P / 2, 0.0, y1 - P / 2)]
    posts += [(DX - P / 2, y0 + P / 2), (DX + DW + P / 2, y0 + P / 2)]
    for px, py in posts:
        b.beam("planks", (px, py, -0.8), (px, py, roofz(py) - 0.03), P, P)
    b.beam("planks", (x0, y0 + P / 2, HF - P / 2 - 0.03), (x1, y0 + P / 2, HF - P / 2 - 0.03), P, P)
    b.beam("planks", (x0, y1 - P / 2, HB - P / 2 - 0.03), (x1, y1 - P / 2, HB - P / 2 - 0.03), P, P)
    for px in (x0 + P / 2, x1 - P / 2):
        b.beam("planks", (px, y0, roofz(y0) - P / 2 - 0.03), (px, y1, roofz(y1) - P / 2 - 0.03), P, P)
        b.beam("planks", (px, y0 + P, 1.15), (px, y1 - P, 1.15), 0.05, 0.09)
    b.beam("planks", (x0 + P, y1 - P / 2, 1.15), (x1 - P, y1 - P / 2, 1.15), 0.05, 0.09)
    b.beam("planks", (x0 + P, y0 + P / 2, 1.15), (DX - P, y0 + P / 2, 1.15), 0.05, 0.09)
    b.beam("planks", (DX + DW + P, y0 + P / 2, 1.15), (x1 - P, y0 + P / 2, 1.15), 0.05, 0.09)
    b.beam("planks", (DX - P, y0 + P / 2, DH + 0.05), (DX + DW + P, y0 + P / 2, DH + 0.05), P, 0.07)
    for px in np.linspace(x0 + 0.04, x1 - 0.04, 5):
        b.beam("planks", (px, y0 - 0.25, roofz(y0 - 0.25) + 0.035), (px, y1 + 0.2, roofz(y1 + 0.2) + 0.035), 0.045, 0.07)
    for py in (y0 - 0.18, y0 + D * 0.33, y0 + D * 0.67, y1 + 0.14):
        b.beam("planks", (x0 - 0.2, py, roofz(py) + 0.095), (x1 + 0.2, py, roofz(py) + 0.095), 0.045, 0.05)

    F = faces(x0, y0, x1, y1)
    M, L = F["front"]
    with b.at(M=M):
        b.clad(TIN, 0, DX - x0, HF - 0.02, loose=0.1)
        b.clad(TIN, DX - x0 + DW, L, HF - 0.02)
        b.clad(TIN, DX - x0, DX - x0 + DW, HF - 0.02, z0=DH + 0.1)
    M, L = F["right"]
    with b.at(M=M):
        b.clad(TIN, 0, L, lambda x: roofz(y0 + x) - 0.02, missing=0.25, loose=0.1)
    M, L = F["back"]
    with b.at(M=M):
        b.clad(TIN, 0, L, HB - 0.02, loose=0.1)
    M, L = F["left"]
    with b.at(M=M):
        b.clad(TIN, 0, L, lambda x: roofz(y1 - x) - 0.02, missing=0.08)
    dz = (HF - HB) / D
    sl = (D + 0.55) * math.hypot(1.0, dz)
    with b.at(M=frame((x1 + 0.28, y1 + 0.27, roofz(y1 + 0.27) + 0.13), (-1, 0, 0), (0, -1, dz))):
        b.clad(TIN, 0, W + 0.56, sl, z0=0.0, missing=0.12)
    with b.at(DX, y0 - 0.03, 0.06, rz=-math.radians(70)):
        b.plank_door(DW - 0.02, DH - 0.06)
    with b.at(x1 + 1.3, 0.3, 0.03, rz=0.5, rx=-math.radians(87)):
        b.sheet("tin", 0.83, 2.1, bend=0.05, rows=4)
    b.sprout_round(x0, y0, x1, y1)
    b.sprout_area("floor", x0 + 0.3, y0 + 0.3, x1 - 0.3, y1 - 0.3, 0.0, 0.25)
    b.meta = dict(kind="shed", enterable=True, doors=[door(DX + DW / 2, y0, DW, DH, 0, -1)],
                  note="lean-to of corrugated sheet on a timber frame, earth floor")


def plank_barn(b):
    W, D, HE, HR = 7.2, 10.0, 3.3, 5.7
    x0, x1, y0, y1 = -W / 2, W / 2, -D / 2, D / 2
    P = 0.16
    th = math.atan2(HR - HE, W / 2)
    c, s = math.cos(th), math.sin(th)
    S = (W / 2) / c

    def gable(x):
        return HE + (HR - HE) * (1 - abs(x) / (W / 2))

    for y in np.linspace(y0 + P / 2, y1 - P / 2, 5):
        for px in (x0 + P / 2, x1 - P / 2):
            b.beam("planks", (px, y, -0.9), (px, y, HE), P, P)
        b.beam("planks", (x0, y, HE - 0.09), (x1, y, HE - 0.09), 0.12, 0.18)
        b.beam("planks", (0, y, HE), (0, y, HR - 0.12), 0.1, 0.1)
    for y in np.linspace(y0 + 0.05, y1 - 0.05, 9):
        for sg in (-1, 1):
            b.beam("planks", (sg * (W / 2 + 0.3), y, HE - 0.3 * s / c), (0, y, HR), 0.07, 0.16)
    for sg in (-1, 1):
        b.beam("planks", (sg * (W / 2 - P / 2), y0, HE + 0.02), (sg * (W / 2 - P / 2), y1, HE + 0.02), 0.14, 0.12)
        for dd in (0.25, S * 0.36, S * 0.68, S - 0.2):
            px, pz = sg * (W / 2 - dd * c) + sg * s * 0.11, HE + dd * s + c * 0.11
            b.beam("planks", (px, y0 - 0.3, pz), (px, y1 + 0.3, pz), 0.05, 0.06)
        for z in (0.4, 1.5, 2.6):
            b.beam("planks", (sg * (W / 2 - 0.03), y0 + P, z), (sg * (W / 2 - 0.03), y1 - P, z), 0.05, 0.1)
    b.beam("planks", (0, y0 - 0.3, HR - 0.02), (0, y1 + 0.3, HR - 0.02), 0.06, 0.16)

    DW, DH = 3.2, 3.1
    xg = (W / 2) * (1 - 1.1 / (HR - HE))
    for sg in (-1, 1):
        b.beam("planks", (sg * (DW / 2 + 0.07), y0 + 0.08, -0.9), (sg * (DW / 2 + 0.07), y0 + 0.08, gable(DW / 2 + 0.07) - 0.12), 0.14, 0.14)
        for z in (0.4, 1.5, 2.6):
            b.beam("planks", (sg * (W / 2 - P), y0 + 0.03, z), (sg * (DW / 2 + 0.14), y0 + 0.03, z), 0.05, 0.1)
    b.beam("planks", (-DW / 2 - 0.14, y0 + 0.08, DH + 0.07), (DW / 2 + 0.14, y0 + 0.08, DH + 0.07), 0.14, 0.14)
    b.beam("planks", (0, y1 - 0.08, -0.9), (0, y1 - 0.08, HR - 0.2), 0.14, 0.14)
    for z in (0.4, 1.5, 2.6):
        b.beam("planks", (x0 + P, y1 - 0.03, z), (x1 - P, y1 - 0.03, z), 0.05, 0.1)
    for y in (y0 + 0.03, y1 - 0.03):
        b.beam("planks", (-xg, y, HE + 1.1), (xg, y, HE + 1.1), 0.05, 0.1)

    F = faces(x0, y0, x1, y1)
    for side in ("right", "left"):
        M, L = F[side]
        with b.at(M=M):
            b.boards(WOOD, 0, L, HE + 0.02, missing=0.05, broken=0.05, loose=0.05)
    M, L = F["front"]
    a, e = W / 2 - DW / 2, W / 2 + DW / 2
    with b.at(M=M):
        g = lambda x: gable(x0 + x) - 0.03
        b.boards(WOOD, 0, a, g)
        b.boards(WOOD, e, L, g)
        b.boards(WOOD, a, e, g, z0=DH + 0.15, missing=0.1)
    M, L = F["back"]
    with b.at(M=M):
        b.boards(WOOD, 0, L, lambda x: gable(x1 - x) - 0.03, missing=0.09, broken=0.08)
    with b.at(-DW / 2, y0 - 0.04, 0.05, rz=-math.radians(112)):
        b.plank_door(DW / 2 - 0.02, DH - 0.05, "boards", 0.025)
    with b.at(DW / 2, y0 - 0.04, -0.02, rz=math.pi + math.radians(24), ry=0.045):
        b.plank_door(DW / 2 - 0.02, DH - 0.05, "boards", 0.025)

    SL = S + 0.37
    lift = 0.175
    for sg in (1, -1):
        ex, ez = sg * (W / 2 + 0.35 * c) + sg * s * lift, HE - 0.35 * s + c * lift
        if sg == 1:
            fr = frame((ex, y0 - 0.32, ez), (0, 1, 0), (-c, 0, s))
        else:
            fr = frame((ex, y1 + 0.32, ez), (0, -1, 0), (c, 0, s))
        with b.at(M=fr):
            b.clad(TIN, 0, D + 0.64, SL * 0.54, z0=0.0, missing=0.07)
            with b.at(0, -0.02, 0):
                b.clad(TIN, 0.3, D + 0.64, SL, z0=SL * 0.5, missing=0.1)
    zr = HR + lift / c + 0.03
    t = b.tint(0.1)
    for sg in (1, -1):
        pts = [(0, y0 - 0.3, zr), (sg * 0.3 * c, y0 - 0.3, zr - 0.3 * s), (sg * 0.3 * c, y1 + 0.3, zr - 0.3 * s), (0, y1 + 0.3, zr)]
        uv = np.array([(0, 0), (0.3, 0), (0.3, D + 0.6), (0, D + 0.6)]) / SCALE["tin"]
        if sg == -1:
            pts, uv = pts[::-1], uv[::-1]
        b.quad("tin", pts, uv, t)
    b.sprout_round(x0, y0, x1, y1)
    b.sprout_area("floor", x0 + 0.4, y0 + 0.4, x1 - 0.4, y1 - 0.4, 0.0, 0.12)
    b.meta = dict(kind="barn", enterable=True, doors=[door(0, y0, DW, DH, 0, -1)],
                  note="timber barn, boards missing, tin roof with holes, earth floor")


def garage(b):
    W, D, H, t = 7.0, 9.0, 3.2, 0.25
    x0, x1, y0, y1 = -W / 2, W / 2, -D / 2, D / 2
    F = faces(x0, y0, x1, y1, t=t)
    ops = {
        "front": [(0.7, 3.9, 0.05, 2.75), (5.2, 6.15, 0.05, 2.1)],
        "right": [(1.4, 2.8, 1.15, 2.3), (5.3, 6.7, 1.15, 2.3)],
        "back": [(2.8, 4.2, 2.0, 2.6)],
        "left": [(3.4, 4.8, 1.15, 2.3)],
    }
    for side, (M, L) in F.items():
        with b.at(M=M):
            b.wall(L, H, t, "render", "grey", "brick", ops[side])
            for a, e, za, zb in ops[side]:
                if za > 0.5:
                    with b.at(a, t * 0.45, za):
                        b.window(e - a, zb - za, nx=3, nz=2 if zb - za > 0.8 else 1)
    b.box("stained", (x0 - 0.3, y0 - 0.3, H), (x1 + 0.3, y1 + 0.3, H + 0.22))
    b.box("floor", (x0 + 0.01, y0 - 2.2, -1.0), (x1 - 0.01, y1 - 0.01, 0.06))
    sx0, sx1, ys = x0 + 0.72, x0 + 3.88, y0 + t * 0.5
    b.hexa("shutter", [(sx0, ys - 0.012, 1.25), (sx1, ys - 0.012, 1.6), (sx1, ys + 0.012, 1.6), (sx0, ys + 0.012, 1.25),
                       (sx0, ys - 0.012, 2.75), (sx1, ys - 0.012, 2.75), (sx1, ys + 0.012, 2.75), (sx0, ys + 0.012, 2.75)])
    b.beam("rust", (sx0, ys, 1.22), (sx1, ys, 1.57), 0.035, 0.07, grain=False)
    for x in (sx0 + 0.01, sx1 - 0.01):
        b.box("rust", (x - 0.035, ys - 0.035, 0.06), (x + 0.035, ys + 0.035, 2.75))
    b.box("rust", (sx0 - 0.05, y0 + t, 2.5), (sx1 + 0.05, y0 + t + 0.32, 2.86))
    with b.at(x0 + 5.22, y0 + t * 0.5, 0.07, rz=math.radians(38)):
        b.box("green", (0, -0.02, 0), (0.9, 0.02, 2.0))
        b.box("rust", (0.76, -0.06, 0.98), (0.86, 0.06, 1.02))
    bx0, bx1, by1 = x1 - t - 0.75, x1 - t - 0.03, y1 - t - 0.05
    b.box("planks", (bx0, by1 - 2.6, 0.86), (bx1, by1, 0.91), grain=1)
    b.box("planks", (bx0 + 0.05, by1 - 2.55, 0.25), (bx1 - 0.05, by1 - 0.05, 0.28), grain=1)
    for px in (bx0 + 0.04, bx1 - 0.04):
        for py in (by1 - 2.56, by1 - 1.3, by1 - 0.04):
            b.box("rust", (px - 0.025, py - 0.025, 0.06), (px + 0.025, py + 0.025, 0.86))
    b.sprout_round(x0, y0, x1, y1)
    b.sprout_area("roof", x0, y0, x1, y1, H + 0.22, 0.06)
    b.meta = dict(kind="garage", enterable=True,
                  doors=[door(x0 + 2.3, y0, 3.2, 1.25, 0, -1), door(x0 + 5.675, y0, 0.95, 2.05, 0, -1)],
                  note="plastered brick workshop, flat concrete roof, roller door jammed half open")


def scatter_bricks(b, n, rx, ry, h, mat="brick"):
    r = b.rng
    for _ in range(n):
        a, q = r.uniform(0, 2 * math.pi), r.random() ** 0.6
        with b.at(rx * 1.25 * q * math.cos(a), ry * 1.25 * q * math.sin(a), 0.03 + 0.8 * h * (1 - q * q) ** 1.3,
                  rz=r.uniform(0, math.pi), rx=r.uniform(-0.5, 0.5), ry=r.uniform(-0.4, 0.4)):
            b.box(mat, (-0.105, -0.05, -0.032), (0.105, 0.05, 0.032), tint=b.tint(0.3, 0.1))


def brick_ruin(b):
    W, D, t, HI = 9.0, 6.6, 0.32, 3.0
    x0, x1, y0, y1 = -W / 2, W / 2, -D / 2, D / 2
    F = faces(x0, y0, x1, y1, t=t)

    ops = {
        "front": [(4.0, 5.0, 0.05, 2.15), (1.2, 2.3, 0.9, 2.2), (6.6, 7.7, 0.9, 2.2)],
        "right": [(2.4, 3.5, 0.9, 2.2)],
        "back": [(1.5, 2.6, 0.9, 2.2), (6.2, 7.3, 0.9, 2.2)],
        "left": [(2.4, 3.5, 0.9, 2.2)],
    }
    tops = {}
    for k, (side, (M, L)) in enumerate(F.items()):
        hi = (lambda x, L=L: HI + 1.9 * (1 - abs(x - L / 2) / (L / 2))) if side == "left" else HI
        top = tops[side] = ragged(11 + k * 7, hi)
        with b.at(M=M):
            b.wall(L, top, t, "brick", "plaster", "brick", ops[side], step=0.24)
            for n_, (a, e, za, zb) in enumerate(ops[side]):
                if za > 0.5 and min(top(a + 0.1), top(e - 0.1)) >= zb and (k + n_) % 2 == 0:
                    with b.at(a, t * 0.5, za):
                        b.window(e - a, zb - za, nx=2, nz=2, mat="timber", bar=0.05, broken=0.5, gone=0.45)
            xs = np.linspace(0.8, L - 0.8, 24)
            lx = float(min(xs, key=top))
            if top(lx) < 1.7:
                with b.at(lx, t / 2, 0):
                    b.mound("rubble", 1.6, 1.15, 0.55)
                    scatter_bricks(b, 45, 1.6, 1.15, 0.55)
    with b.at(M=frame((0.9, y0 + t, 0), (0, 1, 0), UP)):
        b.wall(D - 2 * t, ragged(43, 2.8, 0.3), 0.2, "plaster", "plaster", "brick", [(2.2, 3.15, 0.05, 2.1)], step=0.24)
    b.box("brick", (0.4, y1 - t - 0.75, -1.0), (1.6, y1 - t, 4.4))
    b.box("brick", (0.65, y1 - t - 0.62, 4.4), (1.35, y1 - t - 0.1, 5.9))
    b.box("stained", (0.58, y1 - t - 0.69, 5.9), (1.42, y1 - t - 0.03, 5.98))
    b.box("floor", (x0 + t * 0.5, y0 + t * 0.5, -1.0), (x1 - t * 0.5, y1 - t * 0.5, 0.06))
    char = lambda: b.tint(0.1, 0.02, 0.38)
    zf = min(tops["front"](1.3 - 0.0), 2.6)
    if zf > 0.9:
        b.beam("planks", (-3.2, y0 + t * 0.5, zf + 0.05), (-1.5, 1.5, 0.15), 0.12, 0.18, tint=char())
    zk = min(tops["back"](x1 - 3.4), 2.6)
    if zk > 0.9:
        b.beam("planks", (3.4, y1 - t * 0.5, zk + 0.05), (2.3, 0.2, 0.15), 0.12, 0.18, tint=char())
    b.beam("planks", (2.2, -2.1, 0.13), (4.0, 1.3, 0.13), 0.18, 0.12, tint=char())
    b.beam("planks", (-3.9, 1.9, 0.13), (-1.1, 2.4, 0.2), 0.16, 0.12, tint=char())
    with b.at(-2.3, 0.3, 0):
        b.mound("rubble", 1.3, 1.0, 0.35)
        scatter_bricks(b, 30, 1.3, 1.0, 0.35)
    b.sprout_round(x0, y0, x1, y1, every=0.8)
    b.sprout_area("floor", x0 + 0.5, y0 + 0.5, x1 - 0.5, y1 - 0.5, 0.06, 0.2)
    b.meta = dict(kind="ruin", enterable=True, doors=[door(x0 + 4.5, y0, 1.0, 2.1, 0, -1)],
                  note="burnt-out brick house: no roof, broken walls, a chimney left standing")


def pillbox(b):
    Rv, H, t = 3.3, 2.35, 0.55
    V = [np.array((Rv * math.cos(math.radians(60 * k)), Rv * math.sin(math.radians(60 * k)))) for k in range(6)]
    for k in range(6):
        A, B = V[k], V[(k + 1) % 6]
        L = float(np.linalg.norm(B - A))
        ops = [(L / 2 - 0.45, L / 2 + 0.45, 0.05, 1.9)] if k == 1 else [(L / 2 - 0.5, L / 2 + 0.5, 1.3, 1.6)]
        with b.at(M=frame((A[0], A[1], 0), (B[0] - A[0], B[1] - A[1], 0), UP)):
            b.wall(L, H, t, "concrete", "stained", "concrete", ops, ends=(False, False))
    b.prism("concrete", [1.045 * v for v in V], H, H + 0.45, top="stained")
    b.prism("floor", [0.97 * v for v in V], -1.0, 0.06)
    yd = Rv * math.sin(math.radians(60))
    with b.at(0.45, yd + 0.03, 0.07, rz=math.pi - math.radians(55)):
        b.box("rust", (0, -0.02, 0), (0.88, 0.02, 1.8))
        b.box("rust", (0.7, -0.07, 0.9), (0.8, 0.07, 0.94))
    for x, y in ((1.0, 0.6), (-1.2, -0.5)):
        b.tube("rust", (x, y, H + 0.4), (x, y, H + 1.0), 0.07, 10)
        with b.at(x, y, H + 1.0):
            b.lathe("rust", [(0.16, 0.0), (0.02, 0.11)], 10)
    with b.at(M=frame((0.9, 1.15, 0), (-1, 0, 0), UP)):
        b.wall(1.8, H, 0.3, "stained", "stained", "stained")
    for i in range(18):
        b.sprout("foot", [(3.45 * math.cos(i * 0.349), 3.45 * math.sin(i * 0.349), 0.0)])
    b.sprout_area("roof", -2.2, -2.2, 2.2, 2.2, H + 0.45, 0.08)
    b.meta = dict(kind="bunker", enterable=True, doors=[door(0, yd, 0.9, 1.85, 0, 1)],
                  note="six-sided concrete pillbox, a firing slit in five walls, the door in the sixth (the back)")


CORNERS = ((1, 1), (-1, 1), (-1, -1), (1, -1))


def water_tower(b):
    HT, B0, B1 = 11.0, 2.3, 1.5

    def hw(z):
        return B0 + (B1 - B0) * z / HT

    for sx, sy in CORNERS:
        b.tube("rust", (sx * B0, sy * B0, 0.0), (sx * B1, sy * B1, HT), 0.085, 10)
        b.box("stained", (sx * B0 - 0.38, sy * B0 - 0.38, -1.0), (sx * B0 + 0.38, sy * B0 + 0.38, 0.22))
    levels = [0.45, 3.9, 7.4, HT - 0.05]
    for z in levels:
        for i in range(4):
            a, e = CORNERS[i], CORNERS[(i + 1) % 4]
            b.tube("rust", (a[0] * hw(z), a[1] * hw(z), z), (e[0] * hw(z), e[1] * hw(z), z), 0.045, 8)
    for za, zb in zip(levels[:-1], levels[1:]):
        for i in range(4):
            a, e = CORNERS[i], CORNERS[(i + 1) % 4]
            b.tube("rust", (a[0] * hw(za), a[1] * hw(za), za), (e[0] * hw(zb), e[1] * hw(zb), zb), 0.022, 6)
            b.tube("rust", (e[0] * hw(za), e[1] * hw(za), za), (a[0] * hw(zb), a[1] * hw(zb), zb), 0.022, 6)
    zd = HT + 0.12
    for q in (-1.3, 1.3):
        b.beam("rust", (-3.0, q, HT), (3.0, q, HT), 0.12, 0.22, grain=False)
        b.beam("rust", (q, -3.0, HT), (q, 3.0, HT), 0.12, 0.22, grain=False)
    with b.at(0, 0, zd):
        b.lathe("rust", [(3.0, 0.0), (1.2, 0.0)], 28)
        b.lathe("rust", [(3.0, -0.08), (3.0, 0.0)], 28)
    for i in range(14):
        a = 2 * math.pi * (i + 0.5) / 14
        b.tube("rust", (2.95 * math.cos(a), 2.95 * math.sin(a), zd), (2.95 * math.cos(a), 2.95 * math.sin(a), zd + 1.0), 0.018, 6)
    b.ring("rust", 2.95, zd + 1.0, 0.02, 28)
    b.ring("rust", 2.95, zd + 0.5, 0.014, 28)
    Rt, zb, zt = 2.1, zd + 0.02, zd + 3.3
    h = (zt - zb) / 3
    for i in range(3):
        b.lathe("redtin", [(Rt, zb + i * h), (Rt, zb + (i + 1) * h)], 32, tint=b.tint(0.12))
    for i in range(4):
        b.lathe("rust", [(Rt + 0.025, zb + i * h - 0.04), (Rt + 0.025, zb + i * h + 0.04)], 32)
    b.lathe("redtin", [(0.25, zb - 0.45), (Rt, zb)], 32)
    b.lathe("tin", [(Rt + 0.12, zt - 0.03), (0.05, zt + 0.95)], 32)
    b.tube("rust", (0, 0, zt + 0.9), (0, 0, zt + 1.4), 0.03, 6)
    b.tube("rust", (0, 0, -0.5), (0, 0, zb - 0.4), 0.16, 12)
    b.ladder((0, -3.06, 0.0), (0, -3.04, zd + 1.05))
    for sx, sy in CORNERS:
        b.sprout_about(sx * B0, sy * B0)
    b.meta = dict(kind="tower", enterable=False, note="steel water tower, a landmark; its ladder is not climbed")


def watch_tower(b):
    B0, B1, HP, HR = 1.7, 1.35, 5.2, 7.3

    def hw(z):
        return B0 + (B1 - B0) * z / HP

    for sx, sy in CORNERS:
        b.beam("planks", (sx * hw(-0.9), sy * hw(-0.9), -0.9), (sx * B1, sy * B1, HP), 0.17, 0.17)
        b.beam("planks", (sx * B1, sy * B1, HP), (sx * B1, sy * B1, HR - (0.0 if sy < 0 else 0.4)), 0.11, 0.11)
    tiers = [0.35, 2.75, 5.05]
    for z in tiers:
        for i in range(4):
            a, e = CORNERS[i], CORNERS[(i + 1) % 4]
            b.beam("planks", (a[0] * hw(z), a[1] * hw(z), z), (e[0] * hw(z), e[1] * hw(z), z), 0.05, 0.14)
    for za, zb in zip(tiers[:-1], tiers[1:]):
        for i in range(4):
            a, e = CORNERS[i], CORNERS[(i + 1) % 4]
            o = 0.07 * np.array([a[0] + e[0], a[1] + e[1], 0.0])
            b.beam("boards", np.array((a[0] * hw(za), a[1] * hw(za), za + 0.1)) + o, np.array((e[0] * hw(zb), e[1] * hw(zb), zb - 0.1)) + o, 0.04, 0.13)
            b.beam("boards", np.array((e[0] * hw(za), e[1] * hw(za), za + 0.1)) + 1.6 * o, np.array((a[0] * hw(zb), a[1] * hw(zb), zb - 0.1)) + 1.6 * o, 0.04, 0.13)
    for y in np.linspace(-1.5, 1.5, 5):
        b.beam("planks", (-1.6, y, HP + 0.06), (1.6, y, HP + 0.06), 0.06, 0.12)
    y = -1.62
    while y < 1.6:
        w = 0.14 * b.rng.uniform(0.9, 1.1)
        if b.rng.random() > 0.06:
            b.box("boards", (-1.62, y, HP + 0.12), (0.55 if y < -0.85 else 1.62, y + w, HP + 0.15), grain=0, tint=b.tint(0.25, 0.07))
        y += w + 0.012
    F = faces(-1.42, -1.42, 1.42, 1.42, z=HP + 0.15)
    for side, (M, L) in F.items():
        with b.at(M=M):
            b.boards("boards", 0, 1.9 if side == "front" else L, 1.05, z0=0.0, bw=0.14, missing=0.14, broken=0.1)
            b.beam("planks", (0, 0.03, 1.0), (1.9 if side == "front" else L, 0.03, 1.0), 0.05, 0.09)
    dz = 0.4 / (2 * B1)

    def roofz(y):
        return HR - dz * (y + B1)

    for x in np.linspace(-1.5, 1.5, 4):
        b.beam("planks", (x, -1.85, roofz(-1.85) + 0.04), (x, 1.85, roofz(1.85) + 0.04), 0.05, 0.08)
    for y in (-B1, B1):
        b.beam("planks", (-1.6, y, roofz(y) - 0.05), (1.6, y, roofz(y) - 0.05), 0.09, 0.09)
    with b.at(M=frame((1.9, 1.9, roofz(1.9) + 0.1), (-1, 0, 0), (0, -1, dz))):
        b.clad(TIN, 0, 3.8, 3.8 * math.hypot(1.0, dz), z0=0.0, missing=0.1)
    b.ladder((1.05, -2.75, 0.0), (1.05, -1.5, HP + 0.9), width=0.5, mat="planks", timber=True, spacing=0.33)
    for sx, sy in CORNERS:
        b.sprout_about(sx * B0, sy * B0)
    b.meta = dict(kind="tower", enterable=False, note="timber guard tower with a boarded lookout under a tin roof")


def container(b, paint="redtin", opened=True):
    W, L, H = 2.438, 6.058, 2.591
    x0, x1, y0, y1 = -W / 2, W / 2, -L / 2, L / 2
    t = b.tint(0.08)
    for px in (x0, x1 - 0.14):
        for py in (y0, y1 - 0.14):
            b.box(paint, (px, py, 0.0), (px + 0.14, py + 0.14, H), tint=t)
        b.box(paint, (px, y0 + 0.14, 0.0), (px + 0.14, y1 - 0.14, 0.16), tint=t)
        b.box(paint, (px + 0.02, y0 + 0.14, H - 0.1), (px + 0.12, y1 - 0.14, H), tint=t)
    for py, hh in ((y0, 0.12), (y1 - 0.14, 0.1)):
        b.box(paint, (x0 + 0.14, py, 0.0), (x1 - 0.14, py + 0.14, 0.16), tint=t)
        b.box(paint, (x0 + 0.14, py + 0.02, H - hh), (x1 - 0.14, py + 0.12, H), tint=t)
    prof = [(0.0, 0.0), (0.07, 0.0), (0.104, 0.036), (0.176, 0.036), (0.21, 0.0)]
    F = faces(x0, y0, x1, y1)
    for side in ("right", "back", "left"):
        M, Ls = F[side]
        with b.at(M=M @ T(0.14, 0.03, 0.16)):
            b.ribbed(paint, Ls - 0.28, H - 0.26, prof, 0.278, tint=b.tint(0.1))
    with b.at(M=frame((x1 - 0.05, y0 + 0.08, H - 0.012), (0, 1, 0), (-1, 0, 0))):
        b.ribbed(paint, L - 0.16, W - 0.1, [(0.0, 0.0), (0.09, 0.0), (0.11, 0.018), (0.19, 0.018), (0.21, 0.0)], 0.21, tint=b.tint(0.1, 0.03, 0.9))
    b.box("planks", (x0 + 0.1, y0 + 0.05, 0.13), (x1 - 0.1, y1 - 0.1, 0.17), grain=1)
    for y in np.linspace(y0 + 0.4, y1 - 0.4, 8):
        b.box(paint, (x0 + 0.1, y - 0.03, 0.02), (x1 - 0.1, y + 0.03, 0.13), tint=t)
    for px in (x0 - 0.004, x1 - 0.158):
        for py in (y0 - 0.004, y1 - 0.174):
            for pz in (-0.002, H - 0.116):
                b.box("rust", (px, py, pz), (px + 0.162, py + 0.178, pz + 0.118))
    lw, lh = (W - 0.28) / 2 - 0.008, H - 0.16 - 0.12 - 0.02

    def leaf(sg):
        tt = b.tint(0.1)

        def yb(a, e):
            return (min(sg * a, sg * e), max(sg * a, sg * e))

        ya, ye = yb(-0.035, 0.0)
        b.box(paint, (0, ya, 0), (lw, ye, lh), tint=tt)
        ya, ye = yb(-0.05, -0.035)
        for z in (lh * 0.2, lh * 0.5, lh * 0.8):
            b.box(paint, (0.06, ya, z - 0.05), (lw - 0.06, ye, z + 0.05), tint=tt)
        for xb in (lw * 0.3, lw * 0.72):
            b.tube("rust", (xb, sg * -0.07, 0.02), (xb, sg * -0.07, lh - 0.02), 0.017, 8)
            ya, ye = yb(-0.085, -0.05)
            for z in (0.25, lh / 2 + 0.3, lh - 0.25):
                b.box("rust", (xb - 0.04, ya, z - 0.03), (xb + 0.04, ye, z + 0.03))
            b.beam("rust", (xb, sg * -0.09, lh * 0.45), (xb + 0.28, sg * -0.09, lh * 0.45), 0.02, 0.03, grain=False)

    with b.at(x0 + 0.14, y0 + 0.035, 0.17, rz=-math.radians(104 if opened else 0)):
        leaf(1)
    with b.at(x1 - 0.14, y0 + 0.035, 0.17, rz=math.pi + math.radians(7 if opened else 0)):
        leaf(-1)
    b.sprout_round(x0, y0, x1, y1, 0.2, 1.2)
    b.meta = dict(kind="container", enterable=opened, stacks=True,
                  doors=[door(0, y0, W - 0.3, lh, 0, -1)] if opened else [],
                  note="20 ft shipping container" + (", one door swung open" if opened else ", shut"))


def fuel_tank(b):
    Rt, L, zc = 1.25, 6.4, 1.95
    with b.at(0, 0, zc, ry=math.pi / 2):
        A = np.linspace(0, math.pi / 2, 7)
        b.lathe("tin", [(Rt * math.sin(a), -L / 2 - 0.42 * Rt * math.cos(a)) for a in A], 28)
        for i in range(4):
            b.lathe("tin", [(Rt, -L / 2 + i * L / 4), (Rt, -L / 2 + (i + 1) * L / 4)], 28, tint=b.tint(0.14))
        for i in range(5):
            z = -L / 2 + i * L / 4
            b.lathe("rust", [(Rt + 0.015, z - 0.03), (Rt + 0.015, z + 0.03)], 28)
        b.lathe("tin", [(Rt * math.cos(a), L / 2 + 0.42 * Rt * math.sin(a)) for a in A], 28)
    for sx in (-2.0, 2.0):
        b.box("stained", (sx - 0.28, -1.1, -1.0), (sx + 0.28, 1.1, zc - 0.62))
    with b.at(0.8, 0, zc + Rt - 0.06):
        b.lathe("rust", [(0.36, 0.0), (0.36, 0.26)], 16)
        b.lathe("rust", [(0.41, 0.24), (0.41, 0.28)], 16)
        b.disc("rust", 0.41, 0.28, True, 16)
    b.tube("rust", (-1.6, 0, zc + Rt - 0.03), (-1.6, 0, zc + Rt + 0.7), 0.04, 8)
    b.tube("rust", (-1.6, 0, zc + Rt + 0.7), (-1.6, 0.26, zc + Rt + 0.62), 0.04, 8)
    xo = L / 2 - 0.5
    b.tube("rust", (xo, 0, zc - Rt + 0.05), (xo, 0, 0.35), 0.06, 10)
    b.tube("rust", (xo, 0, 0.35), (xo + 2.1, 0, 0.35), 0.06, 10)
    b.box("rust", (xo + 1.0, -0.1, 0.25), (xo + 1.22, 0.1, 0.45))
    b.tube("rust", (xo + 1.11, 0, 0.45), (xo + 1.11, 0, 0.7), 0.015, 6)
    with b.at(xo + 1.11, 0, 0.7):
        b.lathe("redtin", [(0.13, 0.0), (0.13, 0.025)], 14)
        b.disc("redtin", 0.13, 0.025, True, 14)
    b.ladder((-0.6, -1.42, 0.0), (-0.6, -1.42, zc + 0.15))
    b.ladder((-0.6, -1.42, zc + 0.15), (-0.6, -0.72, zc + 1.22))
    F = faces(-4.7, -2.7, 4.7, 2.7, t=0.2)
    for side, (M, Ls) in F.items():
        with b.at(M=M):
            if side == "front":
                b.wall(Ls, lambda x: 0.15 if 5.6 < x < 6.9 else 0.55, 0.2, "stained", step=0.3133)
            else:
                b.wall(Ls, 0.55, 0.2, "stained")
    b.box("floor", (-4.6, -2.6, -1.0), (4.6, 2.6, 0.04))
    with b.at(1.55, -2.95, 0):
        b.mound("rubble", 0.9, 0.55, 0.22)
    b.sprout_round(-4.7, -2.7, 4.7, 2.7)
    b.sprout_area("floor", -4.4, -2.4, 4.4, 2.4, 0.04, 0.1)
    b.meta = dict(kind="tank", enterable=False, note="fuel tank on concrete saddles inside a low spill wall, breached at the front")


def hangar(b):
    Rr, L = 7.6, 21.0
    y0, y1 = -L / 2, L / 2
    b.box("floor", (-Rr - 0.5, y0 - 6.0, -1.0), (Rr + 0.5, y1 + 0.5, 0.06))
    nseg = 16
    for y in np.linspace(y0 + 0.12, y1 - 0.12, 9):
        t = b.tint(0.12)
        r = Rr - 0.16
        for i in range(nseg):
            a, e = math.pi * i / nseg, math.pi * (i + 1) / nseg
            b.beam("rust", (r * math.cos(a), y, r * math.sin(a)), (r * math.cos(e), y, r * math.sin(e)), 0.2, 0.1, up=(0, 1, 0), grain=False, tint=t)
    for ang in (14, 38, 64, 90, 116, 142, 166):
        r = Rr - 0.04
        px, pz = r * math.cos(math.radians(ang)), r * math.sin(math.radians(ang))
        b.beam("rust", (px, y0, pz), (px, y1, pz), 0.06, 0.06, grain=False)
    ncourse = 10
    cl = math.pi * Rr / ncourse
    y, k = y0 - 0.05, 0
    while y < y1 - 0.05:
        for cidx in range(ncourse):
            mid = (cidx + 0.5) / ncourse * math.pi
            if b.rng.random() < 0.02 + 0.09 * math.sin(mid) ** 3:
                continue
            s0 = max(cidx * cl - 0.06, 0.0)
            ln = min(cl + 0.12, math.pi * Rr - s0)
            lift = 0.022 + 0.008 * ((k + cidx) % 2)

            def shape(P, s0=s0, y=y, lift=lift):
                r = Rr + lift - P[..., 1]
                th = (s0 + P[..., 2]) / Rr
                return np.stack([r * np.cos(th), y + P[..., 0], r * np.sin(th)], -1)

            b.sheet("rust" if b.rng.random() < 0.05 else "tin", min(0.9, y1 + 0.05 - y), ln, pitch=0.15, depth=0.035, per=4, rows=5, shape=shape, tint=b.tint(0.22, 0.06))
        y += 0.82
        k += 1
    Ra = Rr - 0.02

    def arch(x):
        return math.sqrt(max(Ra * Ra - (Ra - x) ** 2, 0.0))

    def low(x):
        return min(arch(x), 3.9)

    with b.at(M=frame((Ra, y1, 0), (-1, 0, 0), UP)):
        cx = Ra
        b.clad(TIN, 0.05, cx - 0.5, low, missing=0.04, loose=0.05)
        b.clad(TIN, cx + 0.5, 2 * Ra - 0.05, low, missing=0.04, loose=0.05)
        b.clad(TIN, cx - 0.5, cx + 0.5, low, z0=2.1)
        with b.at(0, -0.02, 0):
            b.clad(TIN, 0.05, 2 * Ra - 0.05, arch, z0=3.8, missing=0.07)
        for x in (2.5, 5.0, cx - 0.56, cx + 0.56, 2 * Ra - 5.0, 2 * Ra - 2.5):
            b.box("rust", (x - 0.04, 0.01, 0.0), (x + 0.04, 0.09, arch(x) - 0.05))
        for z in (2.15, 3.85, 6.2):
            half = math.sqrt(Ra * Ra - z * z) - 0.1
            b.box("rust", (Ra - half, 0.01, z - 0.04), (Ra + half, 0.09, z + 0.04))
    OW, OH = 10.4, 5.6
    a, e = Ra - OW / 2, Ra + OW / 2
    with b.at(M=frame((-Ra, y0, 0), (1, 0, 0), UP)):
        for xa, xb in ((0.05, a), (e, 2 * Ra - 0.05)):
            b.clad(TIN, xa, xb, low, missing=0.05, loose=0.08)
            with b.at(0, -0.02, 0):
                b.clad(TIN, xa, xb, arch, z0=3.8, missing=0.08)
        b.clad(TIN, a, e, arch, z0=OH + 0.12, missing=0.1)
        for x in (a, e):
            b.box("rust", (x - 0.08, 0.0, 0.0), (x + 0.08, 0.16, arch(x) - 0.05))
        for x in (a / 2, e + a / 2):
            b.box("rust", (x - 0.04, 0.01, 0.0), (x + 0.04, 0.09, arch(x) - 0.05))
        b.box("rust", (a, 0.0, OH), (e, 0.16, OH + 0.2))
        b.box("rust", (0.3, -0.34, OH + 0.04), (2 * Ra - 0.3, -0.26, OH + 0.18))
        for x in np.linspace(0.6, 2 * Ra - 0.6, 7):
            b.box("rust", (x - 0.03, -0.26, OH + 0.06), (x + 0.03, 0.0, OH + 0.12))
        lw, lh = 5.0, OH - 0.1
        with b.at(0.4, -0.3, 0.08, rx=math.radians(-1.5)):
            for x in (0.0, lw / 2 - 0.04, lw - 0.08):
                b.box("rust", (x, -0.04, 0.0), (x + 0.08, 0.04, lh))
            for z in (0.0, lh / 2 - 0.04, lh - 0.08):
                b.box("rust", (0.08, -0.04, z), (lw - 0.08, 0.04, z + 0.08))
            with b.at(0, -0.045, 0):
                b.clad("redtin", 0, lw, lh, z0=0.05, missing=0.12, loose=0.12)
    for sx in (-1, 1):
        b.sprout_line("foot", (sx * (Rr + 0.35), y0), (sx * (Rr + 0.35), y1))
    b.sprout_line("foot", (-Rr, y1 + 0.35), (Rr, y1 + 0.35))
    b.sprout_area("floor", -Rr, y0 - 6.0, Rr, y0 - 0.5, 0.06, 0.03)
    b.sprout_area("floor", -Rr + 1, y0 + 1, Rr - 1, y1 - 1, 0.06, 0.01)
    b.meta = dict(kind="hangar", enterable=True, doors=[door(1.3, y0, OW - 2.6, OH, 0, -1), door(0, y1, 1.0, 2.1, 0, 1)],
                  note="arched hangar of corrugated sheet on steel ribs, sheets gone near the crown, one sliding door left")


def fence_tin(b, gap=False):
    b.beam("planks", (-1.5, 0.05, -0.7), (-1.5, 0.05, 2.0), 0.1, 0.1)
    for z in (0.5, 1.6):
        b.beam("planks", (-1.45, 0.045, z), (1.5, 0.045, z), 0.045, 0.09)
    with b.at(-1.5, 0, 0):
        b.clad(TIN, 0, 3.0, 1.95, z0=0.04, cover=0.75, lap=0.05, jit=0.14,
               missing=0.3 if gap else 0.0, loose=0.3 if gap else 0.08)
    b.sprout_line("foot", (-1.5, -0.25), (1.5, -0.25), 0.7)
    b.sprout_line("foot", (-1.5, 0.3), (1.5, 0.3), 0.7)
    b.meta = dict(kind="fence", module=3.0, post="left", note="3 m of sheet fence along x, its post at the left end")


def fence_planks(b):
    b.beam("planks", (-1.5, 0.05, -0.7), (-1.5, 0.05, 1.55), 0.1, 0.1)
    for z in (0.4, 1.2):
        b.beam("planks", (-1.45, 0.045, z), (1.5, 0.045, z), 0.045, 0.09)
    with b.at(-1.5, 0, 0):
        b.boards(WOOD, 0.0, 3.0, 1.5, z0=0.06, bw=0.11, gap=(0.025, 0.05), missing=0.12, broken=0.12, loose=0.1, jit=0.05)
    b.sprout_line("foot", (-1.5, -0.25), (1.5, -0.25), 0.7)
    b.sprout_line("foot", (-1.5, 0.3), (1.5, 0.3), 0.7)
    b.meta = dict(kind="fence", module=3.0, post="left", note="3 m of picket fence along x, its post at the left end")


def fence_post(b):
    b.beam("planks", (0, 0.05, -0.7), (0, 0.05, 2.0), 0.1, 0.1)
    b.meta = dict(kind="fence", note="the post that ends a run of fence_tin or fence_planks")


def wall_post(b):
    b.box("concrete", (-0.09, -0.09, -0.8), (0.09, 0.09, 2.45))
    b.box("concrete", (-0.11, -0.11, 2.45), (0.11, 0.11, 2.5))
    b.meta = dict(kind="fence", note="the post that ends a run of wall_panel")


def wall_panel(b, broken=False):
    with b.at(-1.5, 0, 0):
        wall_post(b)
    for i in range(4):
        z0 = 0.02 + i * 0.6
        if broken and i == 3:
            continue
        if broken and i == 2:
            b.hexa("concrete", [(-1.41, -0.03, z0), (0.25, -0.03, z0), (0.25, 0.03, z0), (-1.41, 0.03, z0),
                                (-1.41, -0.03, z0 + 0.59), (-0.2, -0.03, z0 + 0.59), (-0.2, 0.03, z0 + 0.59), (-1.41, 0.03, z0 + 0.59)])
            continue
        b.box("concrete", (-1.41, -0.03, z0), (1.41, 0.03, z0 + 0.59), tint=b.tint(0.15, 0.04))
    if broken:
        with b.at(0.1, -0.33, 0.0, rx=-0.42):
            b.box("concrete", (0, -0.03, 0), (1.3, 0.03, 0.59))
        with b.at(0.9, -0.5, 0):
            b.mound("rubble", 0.7, 0.45, 0.16)
    b.sprout_line("foot", (-1.5, -0.25), (1.5, -0.25), 0.7)
    b.sprout_line("foot", (-1.5, 0.3), (1.5, 0.3), 0.7)
    b.meta = dict(kind="fence", module=3.0, post="left", note="3 m of precast concrete wall along x, its post at the left end")


def radio_mast(b):
    H, B0, B1, n = 30.0, 1.7, 0.32, 12
    zs = [H * (1 - (1 - i / n) ** 1.3) for i in range(n + 1)]

    def hw(z):
        return B0 + (B1 - B0) * z / H

    for i in range(n):
        za, zb = zs[i], zs[i + 1]
        mat = "redtin" if i % 2 == 0 else "tin"
        t = b.tint(0.1)
        for j in range(4):
            a, e = CORNERS[j], CORNERS[(j + 1) % 4]
            b.tube(mat, (a[0] * hw(za), a[1] * hw(za), za), (a[0] * hw(zb), a[1] * hw(zb), zb), 0.05 if i < 6 else 0.035, 8, False, tint=t)
            b.tube(mat, (a[0] * hw(zb), a[1] * hw(zb), zb), (e[0] * hw(zb), e[1] * hw(zb), zb), 0.022, 6, False, tint=t)
            b.tube(mat, (a[0] * hw(za), a[1] * hw(za), za), (e[0] * hw(zb), e[1] * hw(zb), zb), 0.016, 5, False, tint=t)
            b.tube(mat, (e[0] * hw(za), e[1] * hw(za), za), (a[0] * hw(zb), a[1] * hw(zb), zb), 0.016, 5, False, tint=t)
    for sx, sy in CORNERS:
        b.box("stained", (sx * B0 - 0.45, sy * B0 - 0.45, -1.0), (sx * B0 + 0.45, sy * B0 + 0.45, 0.3))
    zp = zs[10]
    w = hw(zp) + 0.45
    b.box("rust", (-w, -w, zp), (w, w, zp + 0.04))
    for sx, sy in CORNERS:
        b.tube("rust", (sx * w, sy * w, zp), (sx * w, sy * w, zp + 1.0), 0.018, 6)
    for i in range(4):
        a, e = CORNERS[i], CORNERS[(i + 1) % 4]
        for dz in (0.5, 1.0):
            b.tube("rust", (a[0] * w, a[1] * w, zp + dz), (e[0] * w, e[1] * w, zp + dz), 0.015, 6)
    for z, ang in ((zs[9] + 0.6, 0.6), (zs[8] + 0.4, 3.9), (zs[10] + 1.6, 2.2)):
        q = hw(z) + 0.25
        with b.at(q * math.cos(ang), q * math.sin(ang), z, rz=ang, ry=math.pi / 2):
            b.lathe("tin", [(0.55, 0.0), (0.55, 0.3)], 20)
            b.disc("tin", 0.55, 0.3, True, 20)
            b.disc("rust", 0.55, 0.0, False, 20)
        b.tube("rust", (0, 0, z), (q * math.cos(ang), q * math.sin(ang), z), 0.03, 6)
    for sx, sy in CORNERS[:3]:
        b.tube("rust", (sx * B1, sy * B1, H), (sx * B1 * 1.25, sy * B1 * 1.25, H + 3.0), 0.012, 5)
    b.box("redtin", (-0.1, -0.1, H), (0.1, 0.1, H + 0.25))
    b.ladder((0, -hw(0.3) - 0.03, 0.3), (0, -hw(zp) - 0.03, zp), width=0.4, spacing=0.35)
    b.box("stained", (0.3, 0.2, -1.0), (1.4, 1.1, 0.12))
    b.box("green", (0.4, 0.3, 0.12), (1.3, 1.0, 1.7))
    for sx, sy in CORNERS:
        b.sprout_about(sx * B0, sy * B0)
    b.meta = dict(kind="tower", enterable=False, note="30 m lattice mast in faded red and bare bands, dishes and a platform near the top")


def ragged(seed, hi, lo=0.45, f=0.38):
    """The top of a broken or half-built wall: full height in places, down to `lo` in others, in
    steps of two courses."""
    hif = hi if callable(hi) else const(hi)

    def top(x):
        n = fbm(x * f + seed * 3.1, seed * 1.7, seed)
        h = lo + (hif(x) - lo) * float(smooth((n - 0.28) / 0.34))
        return round(h / 0.15) * 0.15
    return top


def slab(b, mat, x0, y0, x1, y1, z0, z1, hole=None):
    """A floor slab, with a rectangular hole (x0, y0, x1, y1) for a stair."""
    if hole is None:
        b.box(mat, (x0, y0, z0), (x1, y1, z1))
        return
    hx0, hy0, hx1, hy1 = hole
    for lo, hi in (((x0, y0), (hx0, y1)), ((hx1, y0), (x1, y1)), ((hx0, y0), (hx1, hy0)), ((hx0, hy1), (hx1, y1))):
        if hi[0] - lo[0] > 1e-6 and hi[1] - lo[1] > 1e-6:
            b.box(mat, (lo[0], lo[1], z0), (hi[0], hi[1], z1))


def concrete_shell(b):
    XS, YS = (-6.0, -2.0, 2.0, 6.0), (-4.5, 0.0, 4.5)
    SH, ST, C = 3.0, 0.22, 0.35
    hole = (2.36, 1.0, 5.8, 3.5)
    slab(b, "floor", -6.3, -4.8, 6.3, 4.8, -1.0, 0.06)
    for k in (1, 2):
        slab(b, "stained", -6.2, -4.7, 6.2, 4.7, k * SH - ST, k * SH, hole)
    slab(b, "stained", -6.2, -4.7, 2.36, 4.7, 3 * SH - ST, 3 * SH)
    for x in XS:
        for y in YS:
            top = 3 * SH - ST if x < 2.3 else 2 * SH + b.rng.uniform(2.2, 2.7)
            b.box("concrete", (x - C / 2, y - C / 2, -1.0), (x + C / 2, y + C / 2, top), tint=b.tint(0.12))
            if x > 2.3:
                for sx, sy in CORNERS:
                    b.tube("rust", (x + sx * 0.11, y + sy * 0.11, top - 0.05),
                           (x + sx * 0.11 + b.rng.uniform(-0.08, 0.08), y + sy * 0.11 + b.rng.uniform(-0.08, 0.08), top + b.rng.uniform(0.35, 0.7)), 0.008, 5)
    r = SH / 18
    for k in range(3):
        z = k * SH
        t = b.tint(0.1)
        for i in range(8):
            b.box("concrete", (2.36 + 0.28 * i, 1.0, z + max(i - 1, 0) * r), (2.36 + 0.28 * (i + 1), 2.2, z + (i + 1) * r), tint=t)
            xh = 4.6 - 0.28 * i
            b.box("concrete", (xh - 0.28, 2.3, z + (8 + i) * r), (xh, 3.5, z + (10 + i) * r), tint=t)
        b.box("concrete", (4.6, 1.0, z + 9 * r - 0.18), (5.8, 3.5, z + 9 * r), tint=t)
        b.box("concrete", (5.6, 1.0, z), (5.8, 3.5, z + 9 * r - 0.18), tint=t)

    def infill(side, bay, k, top=None, ops=(), step=None):
        z = k * SH + (0.06 if k == 0 else 0.0)
        h = SH - ST - (0.06 if k == 0 else 0.0)
        if side in ("back", "front"):
            xa, xb = XS[bay], XS[bay + 1]
            L = xb - xa - C
            M = frame((xb - C / 2, 4.625, z), (-1, 0, 0), UP) if side == "back" else frame((xa + C / 2, -4.625, z), (1, 0, 0), UP)
        else:
            ya, yb = YS[bay], YS[bay + 1]
            L = yb - ya - C
            M = frame((-6.125, yb - C / 2, z), (0, -1, 0), UP) if side == "left" else frame((6.125, ya + C / 2, z), (0, 1, 0), UP)
        with b.at(M=M):
            b.wall(L, top(h) if top else h, 0.25, "brick", "brick", "brick", ops, base=0.0, step=step, ends=(False, False))

    win = [(1.0, 2.5, 0.9, 2.1)]
    rag = lambda seed, lo=0.3, cap=9.0: (lambda h: ragged(seed, min(h, cap), lo))
    infill("back", 0, 0, ops=win)
    infill("back", 1, 0, ops=win)
    infill("back", 2, 0, rag(5), step=0.24)
    infill("left", 0, 0, rag(9), step=0.24)
    infill("left", 1, 0, ops=[(1.2, 2.8, 0.9, 2.1)])
    infill("front", 2, 0, rag(13, 0.3, 1.5), step=0.24)
    infill("right", 0, 0, ops=[(1.4, 2.4, 0.0, 2.1)])
    infill("back", 0, 1, rag(17), step=0.24)
    infill("back", 1, 1, ops=win)
    infill("left", 1, 1, rag(23), step=0.24)
    infill("right", 1, 1)
    infill("back", 0, 2, rag(29, 0.3, 1.2), step=0.24)
    for (x, y, z) in ((-4.2, -1.2, 0.06), (-3.0, -1.4, 0.06), (-0.8, 2.6, SH)):
        b.box("brick", (x, y, z), (x + 1.0, y + 0.8, z + b.rng.uniform(0.35, 0.7)), tint=b.tint(0.2, 0.06))
    with b.at(3.6, -3.2, 0.06):
        b.mound("rubble", 1.3, 1.0, 0.4)
        scatter_bricks(b, 25, 1.3, 1.0, 0.4)
    b.sprout_round(-6.3, -4.8, 6.3, 4.8)
    b.sprout_area("floor", -6.0, -4.5, 6.0, 4.5, 0.06, 0.03)
    for k in (1, 2):
        b.sprout_area("roof", -6.0, -4.5, 2.2, 4.5, k * SH, 0.03)
    b.sprout_area("roof", -6.1, -4.6, 2.3, 4.6, 3 * SH, 0.05)
    b.meta = dict(kind="building", enterable=True, floors=3,
                  doors=[door(-4.0, -4.5, 3.6, 2.7, 0, -1), door(0.0, -4.5, 3.6, 2.7, 0, -1)],
                  note="unfinished three-storey concrete frame: open floors, half-built brick infill, stairs up to the roof slab, no railings")


def cabin(b):
    W, D, t, FZ, HW, sl = 5.4, 4.2, 0.12, 0.36, 2.4, 0.62
    x0, x1, y0, y1 = -W / 2, W / 2, -D / 2, D / 2
    th = math.atan(sl)
    c, s = math.cos(th), math.sin(th)
    HR = FZ + HW + sl * D / 2
    for px in (x0 + 0.2, 0.0, x1 - 0.2):
        for py in (y0 - 1.5, y0 + 0.2, 0.0, y1 - 0.2):
            b.box("stained", (px - 0.18, py - 0.18, -1.0), (px + 0.18, py + 0.18, 0.2))
    b.box("planks", (x0, y0, 0.2), (x1, y1, FZ), grain=0)
    b.box("planks", (x0, y0 - 1.7, 0.2), (x1, y0, FZ - 0.02), grain=0)
    b.box("planks", (-0.7, y0 - 2.0, -0.2), (0.7, y0 - 1.7, 0.17), grain=0)
    F = faces(x0, y0, x1, y1, z=FZ, t=t)
    ops = {"front": [(2.25, 3.15, 0.0, 2.0), (0.6, 1.5, 0.9, 1.9), (3.9, 4.8, 0.9, 1.9)],
           "right": [(1.5, 2.4, 0.9, 1.9)], "back": [(2.2, 3.2, 0.9, 1.9)], "left": []}
    n_ = 0
    for side, (M, L) in F.items():
        gable = side in ("left", "right")
        with b.at(M=M):
            top = (lambda x, L=L: HW + sl * (t + L / 2 - abs(x - L / 2))) if gable else HW
            b.wall(L, top, t, "boards", "planks", "planks", ops[side], base=-0.16, breaks=(L / 2,) if gable else ())
            for a, e, za, zb in ops[side]:
                if za < 0.5:
                    continue
                n_ += 1
                with b.at(a, t * 0.5, za):
                    b.window(e - a, zb - za, nx=2, nz=2, mat="timber", bar=0.05, broken=0.6, gone=0.3)
                if n_ % 2 == 1:
                    for q in range(3):
                        zq = za + 0.16 + q * 0.34
                        b.beam("planks", (a - 0.13, -0.012, zq + b.rng.uniform(-0.09, 0.09)), (e + 0.13, -0.012, zq + b.rng.uniform(-0.09, 0.09)), 0.022, 0.13)
    with b.at(x0 + 2.27, y0 + t * 0.6, FZ + 0.01, rz=math.radians(62)):
        b.plank_door(0.86, 1.97)
    for x in np.linspace(x0 + 0.05, x1 - 0.05, 7):
        for sg in (-1, 1):
            b.beam("planks", (x, sg * (D / 2 + 0.3), FZ + HW - 0.3 * sl + 0.07), (x, 0, HR + 0.07), 0.05, 0.12)
    S = (D / 2) / c
    for sg in (-1, 1):
        for dd in (0.12, S * 0.36, S * 0.68, S - 0.12):
            py, pz = sg * (D / 2 - dd * c) + sg * s * 0.085, FZ + HW + dd * s + 0.07 + c * 0.085
            b.beam("planks", (x0 - 0.3, py, pz), (x1 + 0.3, py, pz), 0.05, 0.05)
    SL = S + 0.38
    lift = 0.125
    ez = FZ + HW - 0.35 * s + 0.07 + c * lift
    with b.at(M=frame((x0 - 0.3, y0 - 0.35 * c - s * lift, ez), (1, 0, 0), (0, c, s))):
        b.clad(TIN, 0, W + 0.6, SL, z0=0.0, missing=0.06)
    with b.at(M=frame((x1 + 0.3, y1 + 0.35 * c + s * lift, ez), (-1, 0, 0), (0, -c, s))):
        b.clad(TIN, 0, W + 0.6, SL, z0=0.0, missing=0.08)
    zr = HR + 0.07 + lift / c + 0.03
    tt = b.tint(0.1)
    for sg in (-1, 1):
        pts = [(x0 - 0.3, 0, zr), (x0 - 0.3, sg * 0.3 * c, zr - 0.3 * s), (x1 + 0.3, sg * 0.3 * c, zr - 0.3 * s), (x1 + 0.3, 0, zr)]
        uv = np.array([(0, 0), (0.3, 0), (0.3, W + 0.6), (0, W + 0.6)]) / SCALE["tin"]
        if sg == 1:
            pts, uv = pts[::-1], uv[::-1]
        b.quad("tin", pts, uv, tt)

    def zp(y):
        return 2.47 + 0.17 * (y - (y0 - 1.6))

    for px in (x0 + 0.1, 0.9, x1 - 0.1):
        b.beam("planks", (px, y0 - 1.6, FZ - 0.02), (px, y0 - 1.6, zp(y0 - 1.6) - 0.1), 0.1, 0.1)
    b.beam("planks", (x0, y0 - 1.6, zp(y0 - 1.6) - 0.05), (x1, y0 - 1.6, zp(y0 - 1.6) - 0.05), 0.1, 0.1)
    for x in np.linspace(x0 + 0.1, x1 - 0.1, 5):
        b.beam("planks", (x, y0 - 1.85, zp(y0 - 1.85) + 0.035), (x, y0 + 0.02, zp(y0 + 0.02) + 0.035), 0.045, 0.07)
    with b.at(M=frame((x0 - 0.2, y0 - 1.95, zp(y0 - 1.95) + 0.09), (1, 0, 0), (0, 1, 0.17))):
        b.clad(TIN, 0, W + 0.4, 1.93 * math.hypot(1, 0.17), z0=0.0, missing=0.14)
    b.box("brick", (x0 - 0.55, -0.45, -1.0), (x0, 0.45, 3.0))
    b.box("brick", (x0 - 0.42, -0.3, 3.0), (x0 - 0.02, 0.3, HR + 0.9))
    b.box("stained", (x0 - 0.48, -0.36, HR + 0.9), (x0 + 0.04, 0.36, HR + 0.97))
    b.sprout_round(x0, y0 - 1.7, x1, y1)
    b.meta = dict(kind="house", enterable=True, floor=FZ, doors=[door(0.0, y0, 0.9, 2.0, 0, -1)],
                  note="one-room timber cabin on piers, a porch at the front, windows boarded or broken, a brick chimney; its floor stands 0.36 m up")


PASTEL = ((1.0, 0.95, 0.8), (0.8, 0.95, 0.84), (0.8, 0.9, 1.0), (1.0, 0.86, 0.82), (0.95, 0.95, 0.92), (0.92, 0.85, 0.68))


def panel_block(b, floors=5, sections=3, decay=0.5, style="panel"):
    """A walk-up block of flats of the 1960s (a khrushchyovka), made from its numbers: `floors`
    storeys, `sections` stairwells of four flats a floor, and `decay` from 0 (lived in, shabby)
    through 0.5 (abandoned: glass broken, frames gone, a fire or two) to 1 (an end fallen in, the
    rooms open to the air). `style` is "panel" (precast panels, their joints open) or "brick".
    Every flat can be walked: the stairs climb, doors lead off the landings, rooms join."""
    r, d = b.rng, float(decay)
    BW, SW, SH, D, PL, TW, TC = 3.2, 2.6, 2.8, 11.6, 0.9, 0.3, 0.16
    brick = style == "brick"
    GAP = 0.0 if brick else 0.02
    skin = "yellowbrick" if brick else "panel"
    ssc = SCALE[skin]
    whole = b.tint(0.12, 0.04)

    def face():
        return whole if brick else b.tint(0.22, 0.05)

    info = [(s_, q) for s_ in range(sections) for q in range(5)]   # each bay: its section, its place in it (2 = the stair)
    nb = len(info)
    xs = [0.0]
    for s_, q in info:
        xs.append(xs[-1] + (SW if q == 2 else BW))
    xs = [x - xs[-1] / 2 for x in xs]
    x0, x1, y0, y1 = xs[0], xs[-1], -D / 2, D / 2
    yf = y0 + TW                      # the inside of the front wall
    yr, ye = yf + 3.09, yf + 4.29     # where the flights end and the landing at each floor begins, and its far side

    def F(k):
        return PL + k * SH

    # how many storeys of each bay still stand, and where fires have been
    hb = [floors] * nb
    if d >= 0.7:
        nc = min(nb - 2, max(2, int(round((d - 0.6) * 16))))
        h = max(0, min(floors - 1, int(round(floors * (1 - (d - 0.6) * 2.6)))))
        order = list(range(nc)) if r.random() < 0.5 else list(range(nb - 1, nb - 1 - nc, -1))
        for j in order:
            hb[j] = min(floors, h)
            h += r.choice((0, 0, 1, 1, 1))
    bites = []
    if d > 0.35:
        for _ in range(int(d * 3.2 + 0.5) * max(1, sections // 2)):
            bites.append((r.randrange(2), r.randrange(nb), r.randrange(floors), 0.5 + 1.3 * d * r.random()))

    def bitten(side, j, k):
        return any(sd == side and math.hypot(j - cj, (k - ck) * 1.2) < rad for sd, cj, ck, rad in bites)

    def soot(side, j, k):
        return any(sd == side and abs(j - cj) <= rad and 0 <= k - ck <= 2 for sd, cj, ck, rad in bites)

    def room(j, k):
        if not 0 <= j < nb:
            return np.ones(3)
        s_, q = info[j]
        if q == 2:
            return np.array((0.82, 0.9, 0.8))
        return np.array(PASTEL[int(_hash(s_ * 2 + (q > 2), k, b.seed) * 5.999)])

    def glazing(a, e, za, zb, k):
        u = r.random()
        b.box("tin", (a - 0.04, -0.06, za - 0.03), (e + 0.04, 0.03, za), tint=b.tint(0.2))
        if k == 0 and 0.3 < d < 0.85 and u < 0.3:
            with b.at(a, 0.06, za):
                b.wall(e - a, zb - za, 0.18, "brick", base=0.0, ends=(False, False))
            return
        if u < d * 0.8 - 0.15:
            return
        with b.at(a, 0.12, za):
            b.window(e - a, zb - za, nx=2 if e - a < 1.3 else 3, nz=2, mat="timber", bar=0.05,
                     broken=min(0.95, max(0.0, d * 1.6 - 0.2)), gone=min(0.9, max(0.0, d * 1.1 - 0.15)))
        if 0.25 < d < 0.8 and k < 2 and r.random() < 0.18:
            for q in range(3):
                zq = za + 0.2 + q * (zb - za - 0.4) / 2
                b.beam("planks", (a - 0.12, -0.012, zq + r.uniform(-0.1, 0.1)), (e + 0.12, -0.012, zq + r.uniform(-0.1, 0.1)), 0.022, 0.14)

    def balcony(L):
        u = r.random()
        if u < d * 0.5 - 0.12:
            return
        b.box("stained", (0.1, -0.95, -0.14), (L - 0.1, 0.0, -0.02))
        if u < d * 0.95 - 0.2:
            return
        t = b.tint(0.2)
        pts = [(0.13, -0.02), (0.13, -0.92), (L / 2, -0.92), (L - 0.13, -0.92), (L - 0.13, -0.02)]
        for px, py in pts:
            b.tube("rust", (px, py, -0.02), (px, py, 1.0), 0.014, 6, tint=t)
        for (ax, ay), (ex, ey) in zip(pts[:-1], pts[1:]):
            b.tube("rust", (ax, ay, 1.0), (ex, ey, 1.0), 0.016, 6, tint=t)
            b.tube("rust", (ax, ay, 0.1), (ex, ey, 0.1), 0.012, 6, False, tint=t)
        if r.random() > d * 0.85:
            m = r.choice(("tin", "tin", "redtin", "green"))
            tt = b.tint(0.25)
            b.box(m, (0.14, -0.935, 0.12), (L - 0.14, -0.925, 0.92), tint=tt)
            b.box(m, (0.125, -0.92, 0.12), (0.135, -0.03, 0.92), tint=tt)
            b.box(m, (L - 0.135, -0.92, 0.12), (L - 0.125, -0.03, 0.92), tint=tt)

    def cell(side, j, k):
        """One storey of one bay of the front (side 0) or the back: its panel, windows, balcony."""
        xa, xb = xs[j], xs[j + 1]
        q = info[j][1]
        L = xb - xa - GAP
        if side == 0:
            M, u0 = frame((xa + GAP / 2, y0, F(k)), (1, 0, 0), UP), xa - x0
        else:
            M, u0 = frame((xb - GAP / 2, y1, F(k)), (-1, 0, 0), UP), x1 - xb
        top = SH - (0.05 if k == floors - 1 else 0.1 + GAP)
        tint = face() * (0.4 if soot(side, j, k) else 1.0)
        kw = dict(base=-0.1, tints=(tint, room(j, k)), uvo=(u0 / ssc, -F(k) / ssc) if brick else None)
        with b.at(M=M):
            if bitten(side, j, k):
                if r.random() < 0.65:
                    b.wall(L, ragged(r.randrange(999), 1.3, -0.1, 0.9), TW, skin, "grey", "stained", step=0.32, **kw)
                return
            hung = k >= 1 and ((side == 0 and q in (0, 4)) or (side == 1 and q in (1, 3)))
            if hung:
                ops = [(0.55, 1.3, 0.02, 2.2), (1.3, 2.5, 0.85, 2.2)]
            else:
                ops = [(0.7, 1.9, 0.85, 2.3)] if q == 2 else [(0.85, 2.35, 0.85, 2.3)]
            b.wall(L, top, TW, skin, "grey", "stained" if not brick else skin, ops, **kw)
            for a, e, za, zb in ops:
                if za > 0.5:
                    glazing(a, e, za, zb, k)
                elif r.random() > d:
                    with b.at(a + 0.02, 0.14, za, rz=r.uniform(0.0, 1.2) if r.random() < 0.4 else 0.0):
                        b.box("timber", (0, -0.02, 0), (e - a - 0.04, 0.02, zb - za - 0.02), grain=2)
            if hung:
                balcony(L)

    for j in range(nb):
        xa, xb = xs[j], xs[j + 1]
        s_, q = info[j]
        n = hb[j]
        stair = q == 2
        xc = 0.5 * (xa + xb)
        # the plinth, the floors, the roof
        if not stair:
            b.box("concrete", (xa, y0 - 0.04, -1.0), (xb, y0 + TW, PL - 0.1))
        b.box("concrete", (xa, y1 - TW, -1.0), (xb, y1 + 0.04, PL - 0.1))
        for k in range(min(n + 1, floors)):
            if k == n and n == 0:
                break
            b.box("stained", (xa, yr if stair else y0 + 0.05, F(k) - 0.2), (xb, y1 - 0.05, F(k)), tint=b.tint(0.1))
        if n == floors:
            b.box("stained", (xa, y0 + 0.05, F(n) - 0.2), (xb, y1 - 0.05, F(n) - 0.05))
            b.box("tar", (xa - (0.35 if j == 0 else 0), y0 - 0.35, F(n) - 0.05), (xb + (0.35 if j == nb - 1 else 0), y1 + 0.35, F(n) + 0.09), tint=b.tint(0.1))
        else:
            with b.at(xc, r.uniform(-0.8, 0.8), F(n) if n else 0.0):
                hm = 0.35 + 0.22 * (floors - n)
                b.mound("rubble", (xb - xa) * 0.62, D * 0.3, hm, rings=9, segs=24)
                for _ in range(7):
                    with b.at(r.uniform(-1.2, 1.2), r.uniform(-3.4, 3.4), hm * r.uniform(0.3, 0.8), rz=r.uniform(0, 3.1), rx=r.uniform(-0.7, 0.7), ry=r.uniform(-0.5, 0.5)):
                        b.box(r.choice(("stained", skin)), (-r.uniform(0.4, 1.4), -r.uniform(0.3, 0.9), -0.1), (r.uniform(0.4, 1.4), r.uniform(0.3, 0.9), 0.1), tint=b.tint(0.25))
            for yy, sg in ((y0 - 1.8, -1), (y1 + 1.8, 1)):
                with b.at(xc + r.uniform(-0.6, 0.6), yy + r.uniform(-0.8, 0.8), 0):
                    b.mound("rubble", 1.9, 1.5, 0.4 + 0.22 * (floors - n))
                with b.at(xc + r.uniform(-1.2, 0.2), yy + sg * r.uniform(0.2, 1.6), 0.15, rz=r.uniform(-0.5, 0.5), rx=sg * math.radians(r.uniform(58, 84))):
                    b.box(skin, (0, 0, 0), (3.0, 0.26, 2.5), tint=b.tint(0.2))
        # the two faces
        for k in range(n):
            cell(1, j, k)
            if not stair:
                cell(0, j, k)
        if n < floors and n > 0:
            for side in (0, 1):
                if stair and side == 0:
                    continue
                if r.random() < 0.6:
                    M = frame((xa, y0, F(n)), (1, 0, 0), UP) if side == 0 else frame((xb, y1, F(n)), (-1, 0, 0), UP)
                    with b.at(M=M):
                        b.wall(xb - xa - GAP, ragged(r.randrange(999), 1.5, -0.1, 0.8), TW, skin, "grey", "stained", step=0.32,
                               base=-0.1, tints=(face(), room(j, n)))
        # rooms: the wall down the middle of a flat, the wall behind a landing
        for k in range(n):
            top = SH - 0.2
            if stair:
                with b.at(M=frame((xa + TC / 2, ye, F(k)), (1, 0, 0), UP)):
                    b.wall(xb - xa - TC, top, TC, "grey", "grey", "stained", [(0.75, 1.65, 0.0, 2.05)], base=0.0, tints=(room(j, k), room(j - 1, k)))
            else:
                with b.at(M=frame((xa + TC / 2, 0.3, F(k)), (1, 0, 0), UP)):
                    b.wall(xb - xa - TC, top, TC, "grey", "grey", "stained", [(0.5, 1.4, 0.0, 2.05)], base=0.0, tints=(room(j, k), room(j, k)))
        if not stair or n == 0:
            continue
        # the stair bay: its front, the way in, the flights
        xi = xa + TC / 2
        la, lb = (xi, xi + 1.12), (xi + 1.32, xi + 2.44)
        dx = lb[0] - xa + 0.06
        with b.at(M=frame((xa + GAP / 2, y0, 0.0), (1, 0, 0), UP)):
            L = xb - xa - GAP
            tint = face()
            uv = lambda z: ((xa - x0) / ssc, -z / ssc) if brick else None
            b.wall(L, F(0) + 1.2 - GAP, TW, skin, "grey", "stained" if not brick else skin, [(dx, dx + 1.0, 0.06, 2.1)],
                   tints=(tint, room(j, 0)), uvo=uv(0.0))
            if r.random() > d * 0.8:
                with b.at(dx + 0.02, 0.1, 0.07, rz=r.uniform(0.2, 1.3)):
                    b.box("green", (0, -0.02, 0), (0.96, 0.02, 2.0))
            b.box("stained", (dx - 0.6, -1.3, 2.3), (dx + 1.6, 0.0, 2.42))
            for px in (dx - 0.5, dx + 1.5):
                b.tube("rust", (px, -1.2, -0.3), (px, -1.2, 2.3), 0.03, 8)
            for k in range(n):
                last = k == n - 1
                with b.at(0, 0, F(k) + 1.2):
                    tint = face() * (0.4 if soot(0, j, k) else 1.0)
                    hgt = (SH - 1.2 - (0.05 if n == floors else 0.0)) if last else SH - GAP
                    ops = [] if last else [(0.7, 1.9, 1.0, 2.1)]
                    b.wall(L, hgt, TW, skin, "grey", "stained" if not brick else skin, ops, base=0.0,
                           tints=(tint, room(j, k)), uvo=uv(F(k) + 1.2))
                    for a, e, za, zb in ops:
                        glazing(a, e, za, zb, 9)
        b.box("floor", (xi, yf, -1.0), (xb - TC / 2, yr, 0.06))
        rs = (PL - 0.06) / 5
        t = b.tint(0.1)
        for i in range(4):
            b.box("concrete", (lb[0], yr - 0.27 * (4 - i), -0.2), (lb[1], yr - 0.27 * (3 - i), 0.06 + (i + 1) * rs), tint=t)
        rr = SH / 16
        for k in range(n - 1):
            z = F(k)
            for i in range(7):
                b.box("concrete", (la[0], yr - 0.27 * (i + 1), z + (i - 1) * rr), (la[1], yr - 0.27 * i, z + (i + 1) * rr), tint=t)
                b.box("concrete", (lb[0], yf + 1.2 + 0.27 * i, z + 8 * rr + (i - 1) * rr), (lb[1], yf + 1.2 + 0.27 * (i + 1), z + 8 * rr + (i + 1) * rr), tint=t)
            b.box("concrete", (xi, yf, z + 8 * rr - 0.16), (xb - TC / 2, yf + 1.2, z + 8 * rr), tint=t)
        if n == floors:
            b.box("concrete", (xa + 0.5, 0.8, F(n) + 0.09), (xa + 1.5, 1.5, F(n) + 0.95), tint=b.tint(0.2))
            b.box("stained", (xa + 0.42, 0.72, F(n) + 0.95), (xa + 1.58, 1.58, F(n) + 1.02))
            if d < 0.5:
                b.tube("rust", (xa + 2.0, -1.0, F(n) + 0.09), (xa + 2.0, -1.0, F(n) + 3.2), 0.014, 5)
                for zz in (2.6, 2.9, 3.15):
                    b.tube("rust", (xa + 1.5, -1.0, F(n) + zz), (xa + 2.5, -1.0, F(n) + zz), 0.008, 4)

    # the walls across: between bays, and the two ends
    Lc = D - 2 * TW
    for i in range(1, nb):
        na, ne = hb[i - 1], hb[i]
        tk = max(na, ne)
        (sa, qa), (se, qe) = info[i - 1], info[i]
        by_stair = qa == 2 or qe == 2
        for k in range(tk + (1 if 0 < tk < floors else 0)):
            stub = k == tk
            if by_stair:
                ops = [(yr + 0.15 - yf, yr + 1.05 - yf, 0.0, 2.05)]
            elif sa == se:
                ops = [(6.1, 7.0, 0.0, 2.05)]
            else:
                ops = []
            base = -(PL + 1.0) if k == 0 and by_stair else 0.0
            top = ragged(r.randrange(999), 1.8, 0.0, 0.5) if stub else SH - (0.2 if k == floors - 1 else 0.0)
            with b.at(M=frame((xs[i] + TC / 2, yf, F(k)), (0, 1, 0), UP)):
                b.wall(Lc, top, TC, "grey", "grey", "stained", [] if stub else ops, base=base, step=0.3 if stub else None,
                       tints=(room(i, k), room(i - 1, k)))
    Dp = Lc / 3
    for end, n in ((0, hb[0]), (1, hb[-1])):
        if n == 0:
            continue
        if end == 0:
            b.box("concrete", (x0 - 0.04, y0 + TW, -1.0), (x0 + TW, y1 - TW, PL - 0.1))
        else:
            b.box("concrete", (x1 - TW, y0 + TW, -1.0), (x1 + 0.04, y1 - TW, PL - 0.1))
        for k in range(n):
            top = SH - (0.05 if k == floors - 1 else 0.1 + GAP)
            for m in range(3):
                if end == 0:
                    M = frame((x0, y1 - TW - m * Dp - GAP / 2, F(k)), (0, -1, 0), UP)
                else:
                    M = frame((x1, y0 + TW + m * Dp + GAP / 2, F(k)), (0, 1, 0), UP)
                with b.at(M=M):
                    b.wall(Dp - GAP, top, TW, skin, "grey", "stained" if not brick else skin, base=-0.1, ends=(False, False),
                           tints=(face(), room(0 if end == 0 else nb - 1, k)),
                           uvo=((m * Dp) / ssc, -F(k) / ssc) if brick else None)
    b.sprout_round(x0, y0, x1, y1, 0.35, 0.9)
    for j in range(nb):
        if hb[j] == floors:
            b.sprout_area("roof", xs[j], y0 + 0.3, xs[j + 1], y1 - 0.3, F(floors) + 0.09, 0.04)
    doors = [door(xs[j] + 1.96, y0, 1.0, 2.0, 0, -1) for j in range(nb) if info[j][1] == 2 and hb[j] > 0]
    state = "lived in, shabby" if d < 0.3 else "abandoned" if d < 0.7 else "an end fallen in"
    b.meta = dict(kind="apartments", enterable=True, generator="panel_block", floors=floors, sections=sections, decay=d, style=style,
                  doors=doors, note="%d-storey block of flats, %d stairwells, %s (%s); stairs and flats can be walked, the ground floor stands 0.9 m up"
                  % (floors, sections, "brick" if brick else "precast panels", state))


def fence_diamond(b, state="whole"):
    """3 m of the precast concrete fence with a field of raised diamonds, standing in two concrete
    feet: whole, leaning, or fallen on its face (its feet left standing)."""
    r = b.rng
    W, H = 2.94, 2.0
    for fx in (-1.15, 1.15):
        b.box("stained", (fx - 0.22, -0.32, -0.5), (fx + 0.22, 0.32, 0.3), tint=b.tint(0.15))
    sg = r.choice((-1, 1))
    if state == "fallen":
        frame_ = dict(x=r.uniform(-0.2, 0.2), y=sg * 0.45, z=0.09, rx=sg * (math.pi / 2 - r.uniform(0.0, 0.06)), rz=r.uniform(-0.12, 0.12))
    else:
        frame_ = dict(z=0.24, rx=sg * r.uniform(0.1, 0.3) if state == "leaning" else r.uniform(-0.02, 0.02))
    with b.at(**frame_):
        t = b.tint(0.16, 0.04)
        sc = SCALE["concrete"]
        uo = b.uvo()
        b.box("concrete", (-W / 2, -0.06, 0.0), (W / 2, 0.06, 0.1), tint=t)
        b.box("concrete", (-W / 2, -0.06, H - 0.1), (W / 2, 0.06, H), tint=t)
        b.box("concrete", (-W / 2, -0.06, 0.1), (-W / 2 + 0.1, 0.06, H - 0.1), tint=t)
        b.box("concrete", (W / 2 - 0.1, -0.06, 0.1), (W / 2, 0.06, H - 0.1), tint=t)
        xa, za = -W / 2 + 0.1, 0.1
        rows, cols = 6, 8
        a, c = (W - 0.2) / cols / 2, (H - 0.2) / rows / 2
        for side in (-1, 1):
            yb, yt = side * 0.02, side * 0.058

            def tri(p0, p1, p2):
                pts = [p0, p1, p2] if side == -1 else [p0, p2, p1]
                b.tri("concrete", pts, np.array([(q[0], -q[2]) for q in pts]) / sc + uo, t)

            for j in range(rows):
                for i in range(cols):
                    cx, cz = xa + a * (2 * i + 1), za + c * (2 * j + 1)
                    rim = [(cx - a, yb, cz), (cx, yb, cz - c), (cx + a, yb, cz), (cx, yb, cz + c)]
                    corner = [(cx - a, yb, cz - c), (cx + a, yb, cz - c), (cx + a, yb, cz + c), (cx - a, yb, cz + c)]
                    for k in range(4):
                        tri((cx, yt, cz), rim[k], rim[(k + 1) % 4])
                        tri(corner[k], rim[(k + 1) % 4], rim[k])
    b.sprout_line("foot", (-1.5, -0.3), (1.5, -0.3), 0.7)
    b.sprout_line("foot", (-1.5, 0.3), (1.5, 0.3), 0.7)
    b.meta = dict(kind="fence", module=3.0, note="3 m of precast concrete fence with raised diamonds, in its two feet (%s)" % state)


def garage_row(b, units=6, decay=0.5, style="brick"):
    """A row of lock-up garages under one roof falling to the back, each with its steel doors:
    `units` of them, `decay` from 0 (doors shut, paint faded) to 1 (doors hanging or gone, roofs
    fallen in, rubble inside)."""
    r, d = b.rng, float(decay)
    UW, UD, HF, HB, T = 3.5, 6.2, 2.75, 2.4, 0.25
    skin = "yellowbrick" if style == "brick" else "render"
    ssc = SCALE[skin]
    L = units * UW
    x0, y0, y1 = -L / 2, -UD / 2, UD / 2
    whole = b.tint(0.12, 0.04)
    gone = [r.random() < max(0.0, d - 0.45) * 0.9 for _ in range(units)]
    if d >= 0.7 and not any(gone):
        gone[r.randrange(units)] = True

    def roofz(y):
        return HF + (HB - HF) * (y - y0) / UD

    b.box("floor", (x0, y0 - 2.5, -1.0), (x0 + L, y1, 0.05))

    def back_top(x):
        i = min(units - 1, int((L - x) / UW))
        return ragged(b.seed + i, HB, 0.75, 0.6)(x) if gone[i] else HB

    with b.at(M=frame((x0 + L, y1, 0), (-1, 0, 0), UP)):
        b.wall(L, back_top, T, skin, "grey", skin, step=0.3 if any(gone) else None, tints=(whole, None), uvo=(0.0, 0.0))
    for i in range(units + 1):
        open_ = (i > 0 and gone[i - 1]) or (i < units and gone[i])
        Lw = UD - 2 * T

        def top(x, i=i):
            h = roofz(y0 + T + x)
            return min(h, ragged(b.seed + 40 + i, HF, 1.2, 0.5)(x)) if open_ else h

        if i == 0:
            M = frame((x0, y1 - T, 0), (0, -1, 0), UP)
            with b.at(M=M):
                b.wall(Lw, (lambda x: top(Lw - x)), T, skin, "grey", skin, step=0.3 if open_ else None, tints=(whole, None), uvo=(0.3, 0.0))
        elif i == units:
            with b.at(M=frame((x0 + L, y0 + T, 0), (0, 1, 0), UP)):
                b.wall(Lw, top, T, skin, "grey", skin, step=0.3 if open_ else None, tints=(whole, None), uvo=(0.6, 0.0))
        else:
            with b.at(M=frame((x0 + i * UW + 0.07, y0 + T, 0), (0, 1, 0), UP)):
                b.wall(Lw, top, 0.14, "grey", "grey", skin, step=0.3 if open_ else None)
    opened = []
    for i in range(units):
        xa, xb = x0 + i * UW, x0 + (i + 1) * UW
        with b.at(M=frame((xa, y0, 0), (1, 0, 0), UP)):
            b.wall(UW, HF, T, skin, "grey", skin, [(0.35, UW - 0.35, 0.05, 2.25)], ends=(i == 0, i == units - 1),
                   tints=(whole, None), uvo=((xa - x0) / ssc, 0.0))
        if gone[i]:
            with b.at(0.5 * (xa + xb) + r.uniform(-0.3, 0.3), r.uniform(-0.8, 0.8), 0.05):
                b.mound("rubble", 1.25, 2.3, r.uniform(0.35, 0.6))
                for _ in range(3):
                    with b.at(r.uniform(-0.7, 0.7), r.uniform(-1.8, 1.8), r.uniform(0.15, 0.4), rz=r.uniform(0, 3.1), rx=r.uniform(-0.6, 0.6), ry=r.uniform(-0.4, 0.4)):
                        b.box("tar", (-r.uniform(0.4, 1.0), -r.uniform(0.3, 0.7), -0.07), (r.uniform(0.4, 1.0), r.uniform(0.3, 0.7), 0.07), tint=b.tint(0.2))
        else:
            ya, yb = y0 - 0.35, y1 + 0.2
            xl, xr = xa - (0.2 if i == 0 else 0.0), xb + (0.2 if i == units - 1 else 0.0)
            b.hexa("tar", [(xl, ya, roofz(ya)), (xr, ya, roofz(ya)), (xr, yb, roofz(yb)), (xl, yb, roofz(yb)),
                           (xl, ya, roofz(ya) + 0.14), (xr, ya, roofz(ya) + 0.14), (xr, yb, roofz(yb) + 0.14), (xl, yb, roofz(yb) + 0.14)], tint=b.tint(0.12))
            b.sprout_area("roof", xa, y0, xb, y1, HB + 0.3, 0.05)
        paint = r.choice(("green", "rust", "redtin", "green", "rust"))
        tt = b.tint(0.25, 0.06)
        u = r.random()
        if u < d * 0.45:
            angles = [None, None] if r.random() < 0.5 else [None, r.uniform(1.2, 2.0)]
        elif u < d * 0.45 + 0.2 + 0.35 * d:
            angles = [r.choice((0.0, r.uniform(0.1, 0.5), r.uniform(1.2, 2.0))), r.uniform(0.15, 1.9)]
        else:
            angles = [0.0, 0.0]
        r.shuffle(angles)
        if any(a is None or a > 0.6 for a in angles):
            opened.append(door(0.5 * (xa + xb), y0, 2.8, 2.2, 0, -1))
        for leaf, ang in enumerate(angles):
            if ang is None:
                continue
            hx, rz = (xa + 0.36, -ang) if leaf == 0 else (xb - 0.36, math.pi + ang)
            sgn = 1 if leaf == 0 else -1
            with b.at(hx, y0 + 0.1, 0.07, rz=rz):
                b.box(paint, (0, -0.02, 0), (1.39, 0.02, 2.16), tint=tt)
                for z in (0.25, 1.08, 1.9):
                    b.box(paint, (0.03, sgn * 0.02 if sgn > 0 else -0.045, z - 0.03), (1.36, 0.045 if sgn > 0 else -0.02, z + 0.03), tint=tt)
    b.sprout_round(x0, y0, x0 + L, y1)
    b.meta = dict(kind="garage", enterable=bool(opened), generator="garage_row", units=units, decay=d, style=style, doors=opened,
                  note="a row of %d lock-up garages, %s" % (units, "doors shut" if d < 0.3 else "some open, some gone" if d < 0.7 else "roofs fallen in"))


def pipes(b, pts, r=0.2, gap=0.56, decay=0.5, every=5.0):
    """Two lagged heating pipes side by side along a line of points (the pipes' middle: x, y and
    their height), on trestles: low concrete ones, steel frames where the line climbs to cross a
    road. Where the lagging has gone the bare pipe shows, thinner and rusted."""
    rng, d = b.rng, float(decay)
    pts = [np.array(p, float) for p in pts]
    n = len(pts)
    # the level direction at each point (a riser takes its neighbours')
    dirs, last = [], np.array((1.0, 0.0))
    for i in range(n):
        v = (pts[min(i + 1, n - 1)] - pts[max(i - 1, 0)])[:2]
        if np.linalg.norm(v) > 1e-6:
            last = v / np.linalg.norm(v)
        dirs.append(last)
    for i in range(n):
        if np.linalg.norm((pts[min(i + 1, n - 1)] - pts[max(i - 1, 0)])[:2]) <= 1e-6:
            dirs[i] = dirs[i - 1] if i else dirs[i]
    side = [np.array((-v[1], v[0], 0.0)) for v in dirs]
    for sg in (-1, 1):
        line = [p + sg * gap / 2 * s for p, s in zip(pts, side)]
        for a, e in zip(line[:-1], line[1:]):
            L = float(np.linalg.norm(e - a))
            k = max(1, int(round(L / 3.0)))
            for j in range(k):
                p0, p1 = a + (e - a) * j / k, a + (e - a) * (j + 1) / k
                if rng.random() < 0.08 + 0.45 * d:
                    u = (p1 - p0) / np.linalg.norm(p1 - p0)
                    b.tube("rust", p0, p1, r * 0.6, 10, False)
                    b.tube("tin", p0, p0 + u * 0.05, r, 10, True)
                    b.tube("tin", p1 - u * 0.05, p1, r, 10, True)
                else:
                    t = b.tint(0.25, 0.06)
                    b.tube("tin", p0, p1, r, 10, False, tint=t)
                    u = (p1 - p0) / np.linalg.norm(p1 - p0)
                    m = max(1, int(np.linalg.norm(p1 - p0) / 1.1))
                    for h in range(m):
                        c = p0 + (p1 - p0) * (h + 0.5) / m
                        b.tube("rust", c - u * 0.02, c + u * 0.02, r + 0.008, 10, False)
        for q in line:
            with b.at(q[0], q[1], q[2]):
                prof = [(r * 1.03 * math.sin(a), -r * 1.03 * math.cos(a)) for a in np.linspace(0, math.pi, 7)]
                b.lathe("tin", prof, 10)
    # the trestles
    run = every / 2
    for a, e in zip(pts[:-1], pts[1:]):
        plan = float(np.linalg.norm((e - a)[:2]))
        if plan < 1e-6:
            continue
        u = (e - a) / plan
        cross = np.array((-u[1], u[0], 0.0))
        half = gap / 2 + r + 0.12
        if a[2] >= 1.7 and e[2] >= 1.7:
            # a span raised over a road: a steel frame at each end of it, and none in the road (every
            # six metres along a longer one)
            k = max(1, int(math.ceil((plan - 0.9) / 6.0)))
            for j in range(k + 1):
                c = a + u * (0.45 + (plan - 0.9) * j / k)
                for q in (-1, 1):
                    b.tube("rust", c + q * cross * (half + 0.25) + (0, 0, -c[2] - 0.5), c + q * cross * half + (0, 0, -r - 0.1), 0.05, 8)
                b.beam("rust", c - cross * (half + 0.1) + (0, 0, -r - 0.07), c + cross * (half + 0.1) + (0, 0, -r - 0.07), 0.1, 0.12, grain=False)
                b.sprout_about(c[0], c[1], 0.8, 2)
            run = every / 2
            continue
        while run < plan:
            c = a + u * run
            if c[2] < 1.7:
                b.beam("stained", c - cross * half + (0, 0, -c[2] - 0.8), c - cross * half + (0, 0, -r - 0.02), 0.22, 0.22, grain=False)
                b.beam("stained", c + cross * half + (0, 0, -c[2] - 0.8), c + cross * half + (0, 0, -r - 0.02), 0.22, 0.22, grain=False)
                b.beam("stained", c - cross * (half + 0.15) + (0, 0, -r - 0.1), c + cross * (half + 0.15) + (0, 0, -r - 0.1), 0.24, 0.16, grain=False)
            else:
                for q in (-1, 1):
                    b.tube("rust", c + q * cross * (half + 0.25) + (0, 0, -c[2] - 0.5), c + q * cross * half + (0, 0, -r - 0.1), 0.05, 8)
                b.beam("rust", c - cross * (half + 0.1) + (0, 0, -r - 0.07), c + cross * (half + 0.1) + (0, 0, -r - 0.07), 0.1, 0.12, grain=False)
            b.sprout_about(c[0], c[1], 0.8, 2)
            run += every
        run -= plan
    b.meta = dict(kind="pipes", note="two lagged heating pipes on trestles")


# ------------------------------------------------------------------ what stands about a yard
# The small things of a place: a playground's frames, a rack to beat carpets on, washing lines, a lamp
# post, a bus shelter, a transformer hut; a farm's well, woodpile and cart; a depot's cable drum,
# foundation blocks and pallets. (Drums, tyres, bins, benches, crates and a car are Poly Haven's: FOUND.)
PAINT = {"blue": (0.36, 0.52, 0.8), "yellow": (0.95, 0.78, 0.25), "green": (0.45, 0.72, 0.42), "red": (0.9, 0.32, 0.26), "white": (0.93, 0.93, 0.9)}


def painted(b, colour, flaked=0.3):
    """The material and tint of painted steel: its colour over sheet, or rust where the paint has gone."""
    if b.rng.random() < flaked:
        return "rust", b.tint(0.2)
    return "tin", np.array(PAINT[colour]) * (1.0 - 0.15 * b.rng.random())


def rail(b, pts, r, colour=None, mat="rust", flaked=0.3, segs=6):
    """Tube through a run of points, each length painted or rusted of its own."""
    for p0, p1 in zip(pts, pts[1:]):
        m, t = painted(b, colour, flaked) if colour else (mat, b.tint(0.2))
        b.tube(m, p0, p1, r, segs, True, tint=t)


def arc(cx, cz, r, a0, a1, n, y=0.0):
    """Points of an arc in x-z about (cx, cz), from a0 to a1 (0 along +x, anticlockwise seen from -y)."""
    return [(cx + r * math.cos(a0 + (a1 - a0) * i / n), y, cz + r * math.sin(a0 + (a1 - a0) * i / n)) for i in range(n + 1)]


def swing(b):
    """A swing frame for two: an A at each end under a bar, a seat on its chains, the other hanging by one."""
    r = b.rng
    W, H, S = 1.6, 2.25, 0.75
    for sx in (-W, W):
        for sy in (-S, S):
            rail(b, [(sx, sy, -0.5), (sx, 0, H)], 0.03, "blue")
        rail(b, [(sx, -S * 0.45, H * 0.55), (sx, S * 0.45, H * 0.55)], 0.02, "blue")
        b.sprout_about(sx, 0, 0.6, 2)
    rail(b, [(-W, 0, H), (0, 0, H), (W, 0, H)], 0.035, "blue")
    whole = r.choice((0, 1))
    for k, x in enumerate((-0.7, 0.7)):
        if k == whole:
            swing_a = r.uniform(-0.12, 0.12)
            z = H - 1.75 * math.cos(swing_a)
            y = 1.75 * math.sin(swing_a)
            for dx in (-0.22, 0.22):
                b.tube("rust", (x + dx, 0, H), (x + dx, y, z), 0.008, 5)
            b.box("boards", (x - 0.26, y - 0.09, z - 0.025), (x + 0.26, y + 0.09, z))
        elif r.random() < 0.7:
            # one chain gone: the seat hangs on end from the other
            b.tube("rust", (x - 0.22, 0, H), (x - 0.22, 0, H - 1.45), 0.008, 5)
            b.box("boards", (x - 0.31, -0.09, H - 1.95), (x - 0.285, 0.09, H - 1.43))
            b.tube("rust", (x + 0.22, 0, H), (x + 0.22, 0, H - 0.3), 0.008, 5)
    b.meta = dict(kind="yard", note="a swing frame for two")


def slide(b):
    """A steel slide: a ladder up to a railed step, a chute down from it."""
    H, L = 1.7, 3.0
    # the ladder, leaning, and the step at its head
    b.ladder((-0.9, 0, 0.0), (-0.3, 0, H), width=0.5, mat="rust", side=(0, 1, 0), spacing=0.28)
    m, t = painted(b, "red")
    b.box(m, (-0.3, -0.3, H - 0.03), (0.2, 0.3, H), tint=t)
    for sy in (-0.3, 0.3):
        rail(b, [(-0.75, sy, 0.45), (-0.3, sy, H + 0.6), (0.2, sy, H + 0.6), (0.2, sy, H)], 0.018, "red")
        rail(b, [(0.2, sy, -0.5), (0.2, sy, H)], 0.025, "red")
    # the chute: a trough of sheet between two rails, a bend at its foot
    n = 10
    path = [(0.2 + L * i / n, H * (1 - i / n) ** 1.35 + 0.32 * (i / n)) for i in range(n + 1)] + [(0.2 + L + 0.45, 0.32)]
    mc, tc = painted(b, "white", 0.55)
    for (xa, za), (xb, zb) in zip(path, path[1:]):
        b.quad(mc, [(xa, -0.24, za), (xb, -0.24, zb), (xb, 0.24, zb), (xa, 0.24, za)], [(xa / 2, 0), (xb / 2, 0), (xb / 2, 0.25), (xa / 2, 0.25)], tint=tc)
        for sy in (-0.24, 0.24):
            b.quad(mc, [(xa, sy, za), (xb, sy, zb), (xb, sy, zb + 0.13), (xa, sy, za + 0.13)], [(xa / 2, 0), (xb / 2, 0), (xb / 2, 0.07), (xa / 2, 0.07)], tint=tc)
            rail(b, [(xa, sy, za + 0.13), (xb, sy, zb + 0.13)], 0.014, "red")
    for x in (0.2 + L * 0.45, 0.2 + L):
        i = min(range(len(path)), key=lambda k: abs(path[k][0] - x))
        for sy in (-0.24, 0.24):
            rail(b, [(path[i][0], sy, -0.5), (path[i][0], sy, path[i][1])], 0.02, "red")
    b.sprout_round(-0.9, -0.3, 0.2 + L, 0.3, 0.2, 1.2)
    b.meta = dict(kind="yard", note="a slide")


def climbing_arch(b):
    """A ladder bent into an arch, to climb over."""
    R, w = 1.55, 0.3
    for sy in (-w, w):
        rail(b, [(x, sy, z) for x, _, z in arc(0, -0.25, R, 0.0, math.pi, 14)], 0.024, "yellow")
    for x, _, z in arc(0, -0.25, R, 0.0, math.pi, 14)[1:-1]:
        if z > 0.15 and b.rng.random() > 0.08:
            rail(b, [(x, -w, z), (x, w, z)], 0.015, "green")
    b.sprout_about(-R, 0, 0.5, 2)
    b.sprout_about(R, 0, 0.5, 2)
    b.meta = dict(kind="yard", note="an arch of ladder to climb over")


def merry_go_round(b):
    """A turning platform on a post, six-sided, with a hoop of rail to hold; it sits askew."""
    r = b.rng
    b.tube("rust", (0, 0, -0.5), (0, 0, 0.5), 0.07, 10)
    with b.at(0, 0, 0.36, rz=r.uniform(0, 1.0), rx=r.uniform(-0.05, 0.05), ry=r.uniform(-0.05, 0.05)):
        ring = [(1.2 * math.cos(math.pi / 3 * i), 1.2 * math.sin(math.pi / 3 * i)) for i in range(6)]
        for i in range(6):
            a, e = ring[i], ring[(i + 1) % 6]
            if r.random() < 0.15:
                continue  # a board gone
            b.prism("boards", [(0, 0), a, e], 0.0, 0.035, tint=b.tint(0.25) * np.array(PAINT[r.choice(("red", "yellow", "blue", "white"))]))
            rail(b, [(a[0], a[1], -0.04), (e[0], e[1], -0.04)], 0.02, mat="rust")
        for i in range(0, 6, 2):
            a = ring[i]
            rail(b, [(0.12 * a[0], 0.12 * a[1], 0.03), (0.12 * a[0], 0.12 * a[1], 0.75), (0.55 * a[0], 0.55 * a[1], 0.75), (0.55 * a[0], 0.55 * a[1], 0.03)], 0.016, "green")
        b.ring("rust", 0.66, 0.75, 0.014, 18)
    b.sprout_about(0, 0, 1.3, 4)
    b.meta = dict(kind="yard", note="a merry-go-round")


def sandbox(b):
    """A sandpit's frame of boards with a seat at each corner, and a toadstool of a shade over it."""
    r = b.rng
    S = 1.5
    for i, rz in enumerate((0, math.pi / 2, math.pi, -math.pi / 2)):
        with b.at(rz=rz):
            if r.random() > 0.12:
                b.box("boards", (-S, -S, -0.3), (S, -S + 0.04, 0.24 if r.random() > 0.2 else 0.12), grain=0)
            b.prism("boards", [(S - 0.5, -S), (S, -S), (S, -S + 0.5)], 0.24, 0.27)
    # the shade: a post and a cone of sheet, red with what spots are left
    b.tube("rust", (0.9, 0.9, -0.5), (0.9, 0.9, 2.1), 0.035, 8)
    with b.at(0.9, 0.9, 1.95, rx=r.uniform(-0.06, 0.06), ry=r.uniform(-0.06, 0.06)):
        b.lathe("redtin", [(1.15, 0.0), (0.6, 0.28), (0.04, 0.46)], 16)
        b.lathe("rust", [(0.04, 0.44), (0.6, 0.26), (1.15, -0.02)], 16)
    b.sprout_area("floor", -S + 0.2, -S + 0.2, S - 0.2, S - 0.2, per=0.9)
    b.sprout_round(-S, -S, S, S, 0.25, 0.8)
    b.meta = dict(kind="yard", note="a sandpit and its toadstool shade")


def carpet_rack(b):
    """Two posts and two bars: where carpets are hung and beaten."""
    W = 1.3
    for sx in (-W, W):
        rail(b, [(sx, 0, -0.6), (sx, 0, 2.2)], 0.032, "green", flaked=0.5)
        b.sprout_about(sx, 0, 0.4, 2)
    rail(b, [(-W, 0, 2.17), (W, 0, 2.17)], 0.028, "green", flaked=0.5)
    rail(b, [(-W, 0, 1.6), (W, 0, 1.6)], 0.022, "green", flaked=0.5)
    b.meta = dict(kind="yard", note="a rack for beating carpets")


def clothes_posts(b):
    """Two T posts and the washing lines between them, one or two broken and hanging."""
    r = b.rng
    L = 3.2
    for sx in (-L, L):
        with b.at(sx, 0, 0, ry=r.uniform(-0.05, 0.05), rx=r.uniform(-0.04, 0.04)):
            b.tube("rust", (0, 0, -0.6), (0, 0, 2.0), 0.03, 8)
            b.tube("rust", (0, -0.7, 1.97), (0, 0.7, 1.97), 0.022, 6)
        b.sprout_about(sx, 0, 0.4, 2)
    for y in (-0.6, -0.2, 0.2, 0.6):
        if r.random() < 0.3:
            # broken: an end hangs from each post
            for sx in (-L, L):
                end = r.uniform(0.5, 1.4)
                b.tube("tin", (sx, y, 1.97), (sx - math.copysign(0.15, sx), y, 1.97 - end), 0.004, 4)
            continue
        sag, n = r.uniform(0.08, 0.2), 8
        pts = [(-L + 2 * L * i / n, y, 1.97 - sag * 4 * (i / n) * (1 - i / n)) for i in range(n + 1)]
        for p0, p1 in zip(pts, pts[1:]):
            b.tube("tin", p0, p1, 0.004, 4, False)
    b.meta = dict(kind="yard", note="washing lines on two posts")


def lamp_post(b, lean=None):
    """A precast concrete lamp post, its steel arm and a lamp's hood at the end of it; some lean."""
    r = b.rng
    lean = r.choice((0.0, 0.0, 0.02, 0.05, -0.04)) if lean is None else lean
    with b.at(ry=lean, rx=r.uniform(-0.01, 0.01)):
        b.hexa("concrete", [(-0.13, -0.13, -1.0), (0.13, -0.13, -1.0), (0.13, 0.13, -1.0), (-0.13, 0.13, -1.0),
                            (-0.075, -0.075, 7.6), (0.075, -0.075, 7.6), (0.075, 0.075, 7.6), (-0.075, 0.075, 7.6)])
        pts = [(0, 0, 7.3), (0, 0, 7.9)] + arc(0.5, 7.9, 0.5, math.pi, math.pi / 2 - 0.25, 6)[1:] + [(1.75, 0, 8.52)]
        rail(b, pts, 0.03, mat="tin", segs=8)
        b.tube("rust", (0, 0, 7.25), (0, 0, 7.45), 0.11, 8)
        # the hood, a shell over where the lamp was
        with b.at(1.95, 0, 8.5, ry=-0.15):
            b.box("tin", (-0.3, -0.13, 0.0), (0.3, 0.13, 0.11), top=(0.07, 0.11))
            if r.random() < 0.5:
                b.box("glass", (-0.24, -0.1, -0.035), (0.26, 0.1, 0.0))
    b.sprout_about(0, 0, 0.5, 3)
    b.meta = dict(kind="yard", note="a concrete lamp post", lamp=[round(1.95, 2), 0.0, 8.45])


def bus_shelter(b):
    """A bus shelter of precast slabs: a back, two ends, a roof that oversails, a bench along the back."""
    r = b.rng
    W, D, H = 2.2, 1.5, 2.35
    b.box("panel", (-W, 0.0, -0.6), (W, 0.14, H))
    for sx in (-1, 1):
        if r.random() > 0.15:
            b.box("panel", (sx * W - 0.07, -D, -0.6), (sx * W + 0.07, 0.0, H), tint=b.tint(0.2))
        else:
            # an end slab down: it lies where it fell
            with b.at(sx * (W + 1.3), -D / 2, 0.08, rz=r.uniform(-0.3, 0.3)):
                b.box("panel", (-1.2, -0.75, 0.0), (1.2, 0.75, 0.14), tint=b.tint(0.2))
            b.sprout_about(sx * (W + 1.3), -D / 2, 1.3, 4)
    b.box("concrete", (-W - 0.35, -D - 0.45, H), (W + 0.35, 0.3, H + 0.14), top=(H + 0.14, H + 0.14))
    b.box("tar", (-W - 0.33, -D - 0.43, H + 0.14), (W + 0.33, 0.28, H + 0.16))
    # the bench: two concrete feet, what boards are left
    for x in (-1.3, 1.3):
        b.box("concrete", (x - 0.06, -0.5, -0.3), (x + 0.06, -0.08, 0.42))
    for k in range(4):
        if r.random() > 0.3:
            b.box("boards", (-1.6, -0.5 + 0.105 * k, 0.42), (1.6, -0.5 + 0.105 * k + 0.09, 0.46), grain=0)
    b.sprout_round(-W, -D, W, 0.14, 0.3, 0.9)
    b.sprout_area("roof", -W, -D, W, 0.0, z=H + 0.16, per=0.25)
    b.meta = dict(kind="yard", note="a bus shelter", doors=[dict(at=[0.0, -D, 0.0], facing=[0, -1, 0], width=2 * W, height=H)])


def transformer_hut(b):
    """A substation: a brick box under a concrete lid, steel doors on its front, louvres in its ends."""
    r = b.rng
    W, D, H = 1.9, 1.5, 3.0
    b.box("yellowbrick", (-W, -D, -1.0), (W, D, H))
    b.box("concrete", (-W - 0.25, -D - 0.25, H), (W + 0.25, D + 0.25, H + 0.16))
    b.box("tar", (-W - 0.23, -D - 0.23, H + 0.16), (W + 0.23, D + 0.23, H + 0.18))
    b.box("concrete", (-W - 0.05, -D - 0.05, -1.0), (W + 0.05, D + 0.05, 0.25))
    for k, x in enumerate((-1.25, -0.05, 1.15)):
        if k == 2 and r.random() < 0.5:
            continue
        m, t = ("green", b.tint(0.2)) if r.random() > 0.35 else ("rust", b.tint(0.2))
        ajar = r.uniform(0.1, 0.5) if (k == 1 and r.random() < 0.3) else 0.0
        with b.at(x - 0.5, -D - 0.005, 0.25, rz=-ajar):
            b.box(m, (0.0, -0.03, 0.0), (1.0, 0.0, 2.05), tint=t)
            b.box("rust", (0.04, -0.045, 0.9), (0.96, -0.03, 0.96))
            b.box("rust", (0.82, -0.06, 1.0), (0.9, -0.03, 1.12))
    for sx in (-1, 1):
        for k in range(7):
            b.box("rust", (sx * W - 0.02, -0.5, 2.0 + 0.09 * k), (sx * W + 0.02, 0.5, 2.05 + 0.09 * k))
    # the lines came in to a bracket on its back
    for x in (-0.6, 0.0, 0.6):
        b.tube("rust", (x, D, H - 0.4), (x, D + 0.35, H - 0.4), 0.015, 6)
        with b.at(x, D + 0.35, H - 0.4):
            b.lathe("grey", [(0.05, 0.0), (0.035, 0.05), (0.06, 0.07), (0.03, 0.12), (0.001, 0.13)], 8)
    b.sprout_round(-W, -D, W, D, 0.3, 0.7)
    b.sprout_area("roof", -W, -D, W, D, z=H + 0.18, per=0.3)
    b.meta = dict(kind="yard", note="a transformer hut", doors=[dict(at=[0.0, -D, 0.25], facing=[0, -1, 0], width=3.4, height=2.05)])


def well(b):
    """A well: a crib of squared logs, two posts with a windlass between them, a little roof of boards."""
    r = b.rng
    S = 0.65
    for k in range(6):
        z, o = 0.13 * k - 0.2, 0.08 if k % 2 else 0.0
        for rz in (0, math.pi / 2, math.pi, -math.pi / 2):
            with b.at(rz=rz):
                b.box("planks", (-S - 0.1 - o, -S - 0.07, z), (S + 0.1 + o, -S + 0.07, z + 0.13), grain=0, tint=b.tint(0.25))
    b.box("boards", (-S - 0.14, -S - 0.14, 0.58), (S + 0.14, -S + 0.12, 0.62), grain=0)
    b.box("stained", (-S + 0.06, -S + 0.06, 0.0), (S - 0.06, S - 0.06, 0.03), tint=np.full(3, 0.12))  # the dark down it
    for sx in (-1, 1):
        b.beam("planks", (sx * (S + 0.02), 0, 0.2), (sx * (S + 0.02), 0, 2.0), 0.12, 0.12)
        for sy in (-1, 1):
            b.beam("boards", (sx * (S + 0.02), 0, 2.0), (sx * (S + 0.02), sy * 0.75, 1.62), 0.1, 0.03)
    b.tube("planks", (-S, 0, 1.25), (S, 0, 1.25), 0.085, 10)
    rail(b, [(S, 0, 1.25), (S + 0.2, 0, 1.25), (S + 0.2, 0, 1.0), (S + 0.42, 0, 1.0)], 0.014, mat="rust")
    b.tube("rust", (0.1, 0, 1.2), (0.1, 0.02, 0.75), 0.006, 4)
    for sy in (-1, 1):
        for k in range(6):
            if r.random() < 0.12:
                continue
            ya, yb = sy * 0.02 + sy * 0.135 * k, sy * 0.02 + sy * 0.135 * (k + 1)
            za, zb = 2.06 - 0.51 * abs(ya), 2.06 - 0.51 * abs(yb)
            b.hexa("boards", [(-S - 0.25, min(ya, yb), (za if ya < yb else zb) - 0.0), (S + 0.25, min(ya, yb), (za if ya < yb else zb)),
                              (S + 0.25, max(ya, yb), (zb if ya < yb else za)), (-S - 0.25, max(ya, yb), (zb if ya < yb else za)),
                              (-S - 0.25, min(ya, yb), (za if ya < yb else zb) + 0.02), (S + 0.25, min(ya, yb), (za if ya < yb else zb) + 0.02),
                              (S + 0.25, max(ya, yb), (zb if ya < yb else za) + 0.02), (-S - 0.25, max(ya, yb), (zb if ya < yb else za) + 0.02)], tint=b.tint(0.3))
    b.sprout_round(-S, -S, S, S, 0.3, 0.5)
    b.meta = dict(kind="yard", note="a well under a board roof")


def woodpile(b):
    """Split logs stacked between stakes, the top rows slid off one end."""
    r = b.rng
    L, rows = 2.6, 7
    for sx in (-L / 2 - 0.06, L / 2 + 0.06):
        for sy in (-0.12, 0.12):
            b.beam("planks", (sx, sy, -0.4), (sx, sy, 1.25), 0.06, 0.06)
    z = 0.0
    for row in range(rows):
        x, top = -L / 2, 0.0
        short = L if row < rows - 2 else L * r.uniform(0.45, 0.8)
        while x < -L / 2 + short - 0.1:
            q = r.uniform(0.055, 0.1)
            if x + 2 * q > -L / 2 + short:
                break
            y0 = r.uniform(-0.04, 0.04)
            b.tube("planks", (x + q, y0 - 0.2, z + q), (x + q, y0 + 0.2, z + q), q, 7, True, tint=b.tint(0.35))
            x += 2 * q - 0.008
            top = max(top, 2 * q)
        z += top * 0.9
    # what slid off
    for _ in range(r.randint(3, 7)):
        q = r.uniform(0.06, 0.1)
        x, y, a = L / 2 + r.uniform(0.2, 0.9), r.uniform(-0.5, 0.5), r.uniform(0, math.pi)
        b.tube("planks", (x - 0.2 * math.cos(a), y - 0.2 * math.sin(a), q), (x + 0.2 * math.cos(a), y + 0.2 * math.sin(a), q), q, 7, True, tint=b.tint(0.35))
    b.sprout_round(-L / 2, -0.25, L / 2 + 0.9, 0.25, 0.25, 0.6)
    b.meta = dict(kind="yard", note="a stack of firewood")


def wheel(b, r=0.55, spokes=10):
    """A cart's wheel standing in x-z about the origin, its axle along y."""
    with b.at(rx=math.pi / 2):
        b.ring("planks", r, 0.0, 0.045, 20, 6)
        b.ring("rust", r + 0.04, 0.0, 0.012, 20, 4)
        b.tube("planks", (0, 0, -0.09), (0, 0, 0.09), 0.09, 10)
        for i in range(spokes):
            a = 2 * math.pi * i / spokes
            b.tube("planks", (0.07 * math.cos(a), 0.07 * math.sin(a), 0), ((r - 0.03) * math.cos(a), (r - 0.03) * math.sin(a), 0), 0.02, 5, False)


def cart(b):
    """A farm cart: a bed of boards between two wheels, low sides, its shafts down on the ground."""
    r = b.rng
    tip = 0.13
    with b.at(0, 0, 0.55, ry=tip):
        b.tube("rust", (0, -0.78, 0), (0, 0.78, 0), 0.025, 6)
        for sy in (-0.72, 0.72):
            if sy > 0 and r.random() < 0.3:
                continue  # a wheel gone
            with b.at(0, sy, 0, rx=r.uniform(-0.05, 0.05)):
                wheel(b)
        for y in (-0.45, 0.45):
            b.beam("planks", (-1.2, y, 0.08), (2.3, y, 0.08), 0.07, 0.09, up=(0, 1, 0))
        k = 0
        y = -0.55
        while y < 0.55 - 0.01:
            if r.random() > 0.12:
                b.box("boards", (-1.2, y, 0.125), (1.0, y + 0.14, 0.15), grain=0, tint=b.tint(0.3))
            y += 0.147
            k += 1
        for sy in (-0.57, 0.55):
            if r.random() > 0.2:
                b.box("boards", (-1.2, sy, 0.15), (1.0, sy + 0.02, 0.42), grain=0)
        b.box("boards", (-1.2, -0.57, 0.15), (-1.18, 0.57, 0.42), grain=1)
    b.sprout_round(-1.2, -0.75, 2.3, 0.75, 0.2, 0.7)
    b.meta = dict(kind="yard", note="a farm cart on its shafts")


def cable_drum(b):
    """A wooden cable drum on its rims, a few boards gone from a cheek."""
    r = b.rng
    R, w = 0.95, 0.38
    with b.at(0, 0, R * math.cos(math.pi / 14), rx=math.pi / 2, rz=0.0):   # (on a flat of its fourteen)
        b.lathe("planks", [(0.42, -w), (0.42, w)], 14)
        for sz in (-1, 1):
            n = 14
            for i in range(n):
                if r.random() < 0.1:
                    continue
                a, e = 2 * math.pi * i / n, 2 * math.pi * (i + 1) / n
                with b.at(0, 0, sz * w):
                    b.prism("boards", [(0, 0), (R * math.cos(a), R * math.sin(a)), (R * math.cos(e), R * math.sin(e))], -0.02 if sz < 0 else 0.0, 0.0 if sz < 0 else 0.02,
                            tint=b.tint(0.3))
            b.ring("rust", 0.2, sz * (w + 0.021), 0.02, 10, 4)
        b.tube("rust", (0, 0, -w - 0.05), (0, 0, w + 0.05), 0.045, 8)
    b.sprout_round(-R, -w, R, w, 0.2, 0.7)
    b.meta = dict(kind="yard", note="a cable drum")


def concrete_blocks(b):
    """Foundation blocks left in a stack, lifting loops in their tops; one off to the side."""
    r = b.rng

    def block():
        b.box("concrete", (-1.19, -0.3, 0.0), (1.19, 0.3, 0.58), tint=b.tint(0.2))
        for x in (-0.75, 0.75):
            rail(b, [(x - 0.07, 0, 0.56), (x - 0.07, 0, 0.66), (x + 0.07, 0, 0.66), (x + 0.07, 0, 0.56)], 0.01, mat="rust", segs=5)

    n = r.choice((3, 4, 5))
    for k in range(n):
        row, col = k // 2, k % 2
        with b.at(r.uniform(-0.06, 0.06), (col - 0.5) * 0.66 if (k // 2) * 2 + 1 < n or col == 0 else 0.0, row * 0.6, rz=r.uniform(-0.04, 0.04)):
            block()
    with b.at(r.uniform(1.6, 2.2), r.uniform(-1.4, 1.4), -0.06, rz=r.uniform(0.6, 2.2), rx=r.uniform(-0.1, 0.1)):
        block()
    b.sprout_round(-1.2, -0.65, 1.2, 0.65, 0.25, 0.6)
    b.meta = dict(kind="yard", note="foundation blocks in a stack")


def pallets(b):
    """Pallets in a stack, the top one askew, one stood against it."""
    r = b.rng

    def pallet():
        for y in (-0.36, 0.0, 0.36):
            b.box("planks", (-0.6, y - 0.045, 0.02), (0.6, y + 0.045, 0.12), grain=0)
        for k in range(5):
            if r.random() > 0.1:
                x = -0.6 + 0.275 * k
                b.box("boards", (x, -0.4, 0.12), (x + 0.1, 0.4, 0.142), grain=1, tint=b.tint(0.3))
        for x in (-0.6, -0.05, 0.5):
            b.box("boards", (x, -0.4, 0.0), (x + 0.1, 0.4, 0.02), grain=1)

    n = r.randint(2, 6)
    for k in range(n):
        with b.at(r.uniform(-0.03, 0.03), r.uniform(-0.03, 0.03), 0.145 * k, rz=r.uniform(-0.05, 0.05) + (r.uniform(0.2, 0.5) if k == n - 1 else 0)):
            pallet()
    with b.at(0.75, 0, 0.42, ry=-math.pi / 2 + 0.22):
        pallet()
    b.sprout_round(-0.6, -0.4, 0.9, 0.4, 0.2, 0.6)
    b.meta = dict(kind="yard", note="a stack of pallets")


GENERATORS = {"panel_block": panel_block, "garage_row": garage_row}


KIT = [
    ("tin_shed", tin_shed, 3),
    ("plank_barn", plank_barn, 5),
    ("garage", garage, 7),
    ("brick_ruin", brick_ruin, 11),
    ("cabin", cabin, 73),
    ("concrete_shell", concrete_shell, 79),
    ("pillbox", pillbox, 13),
    ("flats_5x4_worn", lambda b: panel_block(b, 5, 4, 0.15), 101),
    ("flats_5x3_abandoned", lambda b: panel_block(b, 5, 3, 0.55), 103),
    ("flats_5x4_ruin", lambda b: panel_block(b, 5, 4, 0.9), 107),
    ("flats_5x2_gutted", lambda b: panel_block(b, 5, 2, 0.72), 127),
    ("flats_4x2_brick_abandoned", lambda b: panel_block(b, 4, 2, 0.5, "brick"), 109),
    ("flats_3x2_brick_ruin", lambda b: panel_block(b, 3, 2, 0.85, "brick"), 113),
    ("flats_9x2_abandoned", lambda b: panel_block(b, 9, 2, 0.45), 131),
    ("hangar", hangar, 37),
    ("container_open", lambda b: container(b, "redtin", True), 23),
    ("container_closed", lambda b: container(b, "green", False), 29),
    ("fuel_tank", fuel_tank, 31),
    ("water_tower", water_tower, 17),
    ("watch_tower", watch_tower, 19),
    ("radio_mast", radio_mast, 41),
    ("fence_tin", fence_tin, 43),
    ("fence_tin_gap", lambda b: fence_tin(b, True), 47),
    ("fence_planks", fence_planks, 53),
    ("fence_post", fence_post, 59),
    ("wall_panel", wall_panel, 61),
    ("wall_panel_broken", lambda b: wall_panel(b, True), 67),
    ("wall_post", wall_post, 71),
    ("fence_diamond", fence_diamond, 83),
    ("fence_diamond_leaning", lambda b: fence_diamond(b, "leaning"), 89),
    ("fence_diamond_fallen", lambda b: fence_diamond(b, "fallen"), 97),
    ("garage_row_6_shut", lambda b: garage_row(b, 6, 0.15), 137),
    ("garage_row_8_derelict", lambda b: garage_row(b, 8, 0.85), 139),
    ("pipes_straight", lambda b: pipes(b, [(-6, 0, 0.9), (6, 0, 0.9)]), 149),
    ("pipes_arch", lambda b: pipes(b, [(-7.5, 0, 0.9), (-3, 0, 0.9), (-3, 0, 4.6), (3, 0, 4.6), (3, 0, 0.9), (7.5, 0, 0.9)]), 151),
    ("pipes_loop", lambda b: pipes(b, [(-6, 0, 0.9), (-1.5, 0, 0.9), (-1.5, 2.6, 0.9), (1.5, 2.6, 0.9), (1.5, 0, 0.9), (6, 0, 0.9)]), 157),
    ("swing", swing, 163),
    ("slide", slide, 167),
    ("climbing_arch", climbing_arch, 173),
    ("merry_go_round", merry_go_round, 179),
    ("sandbox", sandbox, 181),
    ("carpet_rack", carpet_rack, 191),
    ("clothes_posts", clothes_posts, 193),
    ("lamp_post", lamp_post, 197),
    ("lamp_post_leaning", lambda b: lamp_post(b, 0.09), 199),
    ("bus_shelter", bus_shelter, 211),
    ("transformer_hut", transformer_hut, 223),
    ("well", well, 227),
    ("woodpile", woodpile, 229),
    ("cart", cart, 233),
    ("cable_drum", cable_drum, 239),
    ("concrete_blocks", concrete_blocks, 241),
    ("pallets", pallets, 251),
]


# ------------------------------------------------------------------ writing
def write_gltf(b, index, out=None, tex="textures/"):
    """Writes <out>/<name>.gltf + .bin (OUT unless told), Y up, and returns its entry for the manifest.
    `tex` is the way from that folder to the textures, as the file names its images."""
    out = out or OUT
    texdir = os.path.normpath(os.path.join(out, tex))
    blob = bytearray()
    views, accs, images, textures, materials, prims = [], [], [], [], [], []

    def acc(arr, kind, comp, target, minmax=False):
        while len(blob) % 4:
            blob.append(0)
        views.append({"buffer": 0, "byteOffset": len(blob), "byteLength": arr.nbytes, "target": target})
        blob.extend(arr.tobytes())
        a = {"bufferView": len(views) - 1, "componentType": comp, "count": len(arr), "type": kind}
        if minmax:
            a["min"], a["max"] = arr.min(0).tolist(), arr.max(0).tolist()
        accs.append(a)
        return len(accs) - 1

    def image(fname):
        images.append({"uri": tex + fname})
        textures.append({"sampler": 0, "source": len(images) - 1})
        return len(textures) - 1

    lo, hi, tris = np.full(3, 1e9), np.full(3, -1e9), 0
    for mat, part in b.parts.items():
        # what is over the ground line (BELOW), cut along it
        (P, N, UV0, C0), I0 = above([np.concatenate(part[k]) for k in ("P", "N", "UV", "C")], np.concatenate(part["I"]), np.concatenate(part["P"])[:, 2] + BELOW)
        if not len(I0):
            continue
        P[:, 2] = np.maximum(P[:, 2], -BELOW)
        P = np.stack([P[:, 0], P[:, 2], -P[:, 1]], 1).astype(np.float32)
        N = np.stack([N[:, 0], N[:, 2], -N[:, 1]], 1)
        N = (N / np.maximum(np.linalg.norm(N, axis=1, keepdims=True), 1e-12)).astype(np.float32)
        UV = UV0.astype(np.float32)
        C = np.concatenate([np.clip(C0, 0, 1), np.ones((len(P), 1))], 1).astype(np.float32)
        I = I0.astype(np.uint32).ravel()
        lo, hi, tris = np.minimum(lo, P.min(0)), np.maximum(hi, P.max(0)), tris + len(I) // 3
        m = MATS[mat]
        if "tex" in m:
            e = index[m["tex"]]
            arm = image(e["arm"])
            mj = {"name": mat, "doubleSided": True,
                  "pbrMetallicRoughness": {"baseColorTexture": {"index": image(colour_map(m, e, texdir))},
                                           "metallicRoughnessTexture": {"index": arm},
                                           "metallicFactor": 1.0 if e["metal"] else 0.0, "roughnessFactor": 1.0},
                  "normalTexture": {"index": image(e["normal"])}, "occlusionTexture": {"index": arm}}
        else:
            mj = {"name": mat, "doubleSided": True,
                  "pbrMetallicRoughness": {"baseColorFactor": list(m["color"]) + [1.0], "metallicFactor": 0.0, "roughnessFactor": m["rough"]},
                  "extensions": {"KHR_materials_transmission": {"transmissionFactor": m["transmission"]}}}
        materials.append(mj)
        prims.append({"attributes": {"POSITION": acc(P, "VEC3", 5126, 34962, True), "NORMAL": acc(N, "VEC3", 5126, 34962),
                                     "TEXCOORD_0": acc(UV, "VEC2", 5126, 34962), "COLOR_0": acc(C, "VEC4", 5126, 34962)},
                      "indices": acc(I, "SCALAR", 5125, 34963), "material": len(materials) - 1})
    meta = dict(b.meta)
    for d in meta.get("doors", []):
        x, y, _ = d["at"]
        d["at"] = [round(x, 3), 0.0, round(-y, 3)]
        d["facing"] = [d["facing"][0], 0, -d["facing"][1]]
    entry = {"name": b.name, "file": b.name + ".gltf", **meta,
             "size": [round(float(v), 2) for v in (hi[0] - lo[0], max(hi[1], 0.0), hi[2] - lo[2])],
             "min": [round(float(v), 2) for v in lo], "max": [round(float(v), 2) for v in hi],
             "triangles": int(tris), "materials": [m["name"] for m in materials],
             "grow": {k: [[round(x, 2), round(z, 2), round(-y, 2)] for x, y, z in v] for k, v in b.grow.items()}}
    doc = {"asset": {"version": "2.0", "generator": "derelict_kit.py", "copyright": "shapes: this project; textures: Poly Haven, CC0"},
           "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"name": b.name, "mesh": 0, "extras": meta}],
           "meshes": [{"name": b.name, "primitives": prims}], "materials": materials,
           "samplers": [{"magFilter": 9729, "minFilter": 9987, "wrapS": 10497, "wrapT": 10497}],
           "buffers": [{"uri": b.name + ".bin", "byteLength": len(blob)}], "bufferViews": views, "accessors": accs}
    if textures:
        doc["textures"], doc["images"] = textures, images
    if any("extensions" in m for m in materials):
        doc["extensionsUsed"] = ["KHR_materials_transmission"]
    with open(os.path.join(out, b.name + ".bin"), "wb") as f:
        f.write(blob)
    with open(os.path.join(out, b.name + ".gltf"), "w") as f:
        json.dump(doc, f, separators=(",", ":"))
    return entry


def made():
    """The one structure `--make generator:key=value,...` asks for, as a row of the kit."""
    spec = opt("--make")
    if not spec:
        return None
    g, _, rest = spec.partition(":")
    params = {}
    for kv in filter(None, rest.split(",")):
        k, v = kv.split("=")
        for cast in (int, float, str):
            try:
                params[k] = cast(v)
                break
            except ValueError:
                continue
    seed = int(params.pop("seed", 1))
    name = opt("--name") or "_".join([g] + ["%s%s" % (k[0], str(v).replace(".", "")) for k, v in params.items()] + ["n%d" % seed])
    return (name, lambda b: GENERATORS[g](b, **params), seed)


def build():
    os.makedirs(OUT, exist_ok=True)
    with open(os.path.join(TEXDIR, "index.json")) as f:
        tex = json.load(f)
    path = os.path.join(OUT, "structures.json")
    old = {}
    one = made()
    if (ONLY or one) and os.path.exists(path):
        with open(path) as f:
            old = {s["name"]: s for s in json.load(f)["structures"]}
    want = {one[0]} if one else set(ONLY.split(",")) if ONLY else None
    kit = KIT + ([one] if one and one[0] not in [k[0] for k in KIT] else [])
    kit += [(n, None, 0) for n in old if n not in [k[0] for k in kit]]
    entries = []
    for name, fn, seed in kit:
        if want and name not in want:
            if name in old:
                entries.append(old[name])
            continue
        b = Builder(name, seed)
        fn(b)
        e = write_gltf(b, tex["sets"])
        entries.append(e)
        log("%-18s %7d triangles  %5.1f x %4.1f x %5.1f m  %s" % (name, e["triangles"], e["size"][0], e["size"][1], e["size"][2], ",".join(e["materials"])))
    with open(path, "w") as f:
        json.dump({"version": 1,
                   "about": "metres, Y up, the front of each at +Z, the ground at y = 0 and the origin at the middle of the footprint; "
                            "each goes on to 0.7-1 m under the ground so a slope shows no gap",
                   "textures": {"source": tex["source"], "resolution": tex["resolution"], "folder": "textures",
                                "sets": {m["tex"]: {"metres": m["size"], **tex["sets"][m["tex"]]} for m in MATS.values() if "tex" in m}},
                   "found": {"source": "https://polyhaven.com (CC0) models", "models": FOUND},
                   "structures": entries}, f, indent=1)
    log("wrote", len(entries), "structures to", OUT)


# ------------------------------------------------------------------ a look at them (Blender)
def preview():
    import bpy
    from mathutils import Vector

    with open(os.path.join(OUT, "structures.json")) as f:
        man = json.load(f)
    pdir = os.path.join(OUT, "preview")
    os.makedirs(pdir, exist_ok=True)
    scene = bpy.context.scene
    for ob in list(bpy.data.objects):
        bpy.data.objects.remove(ob, do_unlink=True)
    scene.render.engine = "CYCLES"
    prefs = bpy.context.preferences.addons["cycles"].preferences
    prefs.compute_device_type = "OPTIX"
    prefs.get_devices()
    for d in prefs.devices:
        d.use = d.type == "OPTIX"
    scene.cycles.device = "GPU"
    scene.cycles.samples = int(opt("--samples", 48))
    scene.cycles.use_denoising = True
    try:
        scene.cycles.denoiser = "OPTIX"
    except TypeError:
        pass
    res = int(opt("--res", 800))
    scene.render.resolution_x, scene.render.resolution_y = res, res * 9 // 16
    scene.render.image_settings.file_format = "PNG"
    scene.view_settings.exposure = float(opt("--exposure", -1.4))
    w = bpy.data.worlds.new("sky")
    scene.world = w
    w.use_nodes = True
    bg = w.node_tree.nodes.get("Background")
    sky = w.node_tree.nodes.new("ShaderNodeTexSky")
    for t in ("NISHITA", "MULTIPLE_SCATTERING", "SINGLE_SCATTERING", "HOSEK_WILKIE"):
        try:
            sky.sky_type = t
            break
        except TypeError:
            continue
    for k, v in (("sun_elevation", math.radians(34)), ("sun_rotation", math.radians(215))):
        try:
            setattr(sky, k, v)
        except AttributeError:
            pass
    w.node_tree.links.new(sky.outputs["Color"], bg.inputs["Color"])
    bg.inputs["Strength"].default_value = 0.25

    def plain(name, rgb, rough):
        m = bpy.data.materials.new(name)
        m.use_nodes = True
        p = m.node_tree.nodes.get("Principled BSDF")
        p.inputs["Base Color"].default_value = (*rgb, 1.0)
        p.inputs["Roughness"].default_value = rough
        return m

    def mesh_object(name, verts, fcs, mat):
        me = bpy.data.meshes.new(name)
        me.from_pydata(verts, [], fcs)
        me.materials.append(mat)
        ob = bpy.data.objects.new(name, me)
        scene.collection.objects.link(ob)
        return ob

    mesh_object("ground", [(-300, -300, 0), (300, -300, 0), (300, 300, 0), (-300, 300, 0)], [(0, 1, 2, 3)], plain("ground", (0.21, 0.19, 0.13), 0.9))
    q = 0.22
    man_ob = mesh_object("man", [(-q, -q * 0.6, 0), (q, -q * 0.6, 0), (q, q * 0.6, 0), (-q, q * 0.6, 0),
                                 (-q, -q * 0.6, 1.75), (q, -q * 0.6, 1.75), (q, q * 0.6, 1.75), (-q, q * 0.6, 1.75)],
                         [(0, 3, 2, 1), (4, 5, 6, 7), (0, 1, 5, 4), (1, 2, 6, 5), (2, 3, 7, 6), (3, 0, 4, 7)], plain("man", (0.8, 0.35, 0.1), 0.6))
    cd = bpy.data.cameras.new("cam")
    cd.clip_start = 0.05
    cd.clip_end = 2000
    cam = bpy.data.objects.new("cam", cd)
    scene.collection.objects.link(cam)
    scene.camera = cam
    want = set(ONLY.split(",")) if ONLY else None
    rows = []
    for s in man["structures"]:
        if want and s["name"] not in want:
            continue
        before = set(bpy.data.objects)
        bpy.ops.import_scene.gltf(filepath=os.path.join(OUT, s["file"]))
        new = [o for o in bpy.data.objects if o not in before]
        lo, hi = s["min"], s["max"]
        cx, cy = 0.5 * (lo[0] + hi[0]), -0.5 * (lo[2] + hi[2])
        wx, wy, h = hi[0] - lo[0], hi[2] - lo[2], hi[1]
        r = 0.5 * math.sqrt(wx * wx + wy * wy + h * h)
        man_ob.location = (cx + wx / 2 + 0.7, cy - wy / 2 - 0.7, 0)
        views = [("a", (0.8, -1.0, 0.32), 38, None), ("b", (-0.9, 0.75, 0.55), 38, None)]
        if opt("--cam"):
            q = [float(v) for v in opt("--cam").split(",")]
            views = [("x", None, q[6], (q[0:3], q[3:6]))]
        elif s.get("enterable"):
            views.append(("c", None, 78, ((cx - 0.22 * wx, cy - 0.3 * wy, 1.6), (cx + 0.3 * wx, cy + 0.45 * wy, 1.7))))
        files = []
        for tag, d, fov, inside in views:
            cd.lens_unit = "FOV"
            cd.angle = math.radians(fov)
            if inside:
                loc, tgt = Vector(inside[0]), Vector(inside[1])
            else:
                tgt = Vector((cx, cy, h * 0.45))
                loc = tgt + Vector(d).normalized() * (r / math.tan(math.atan(math.tan(math.radians(fov) / 2) * 9 / 16)) * 0.7)
                loc.z = max(loc.z, 1.2)
            cam.location = loc
            cam.rotation_euler = (tgt - loc).to_track_quat("-Z", "Y").to_euler()
            fpath = os.path.join(pdir, "%s_%s.png" % (s["name"], tag))
            scene.render.filepath = fpath
            bpy.ops.render.render(write_still=True)
            files.append(fpath)
        rows.append(files)
        log("rendered", s["name"])
        for o in new:
            me = o.data
            bpy.data.objects.remove(o, do_unlink=True)
            if me is not None and me.users == 0:
                bpy.data.meshes.remove(me)
    per = 4
    for n in range(0, len(rows), per):
        chunk = rows[n:n + per]
        ims = []
        for files in chunk:
            row = []
            for fpath in files:
                im = bpy.data.images.load(fpath)
                row.append(np.array(im.pixels[:], dtype=np.float32).reshape(im.size[1], im.size[0], 4))
                bpy.data.images.remove(im)
            ims.append(row)
        hh, ww = ims[0][0].shape[:2]
        out = np.ones((len(ims) * hh, 3 * ww, 4), dtype=np.float32)
        for ri, row in enumerate(ims):
            for ci, a in enumerate(row):
                out[(len(ims) - 1 - ri) * hh:(len(ims) - ri) * hh, ci * ww:(ci + 1) * ww] = a
        img = bpy.data.images.new("sheet", 3 * ww, len(ims) * hh, alpha=True)
        img.pixels.foreach_set(out.ravel())
        img.filepath_raw = os.path.join(pdir, "sheet_%d.png" % (n // per + 1))
        img.file_format = "PNG"
        img.save()
        bpy.data.images.remove(img)
        log("sheet", n // per + 1)


if __name__ == "__main__":
    if opt("--recolour"):
        recolour(OUT if opt("--recolour") is True else os.path.abspath(opt("--recolour")))
        sys.exit(0)
    if opt("--fetch"):
        fetch()
    if opt("--preview"):
        preview()
    elif not opt("--fetch") or opt("--build"):
        build()
