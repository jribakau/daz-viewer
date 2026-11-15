"""Little places laid out from the structures kit: a housing estate, a farm, a depot, an outpost, a
hamlet, a camp, a service yard, an airstrip, the works, a checkpoint on a road. Each is written
as a scene file (.fvscene) the app opens, its buildings props of their own, with what is made for
that place alone beside it: its blocks of flats (derelict_kit's panel_block, new ones every time)
and one model of all its fence and wall runs.

    python scripts/blender/derelict_place.py --place estate:seed=3,blocks=3,decay=0.5 [--name n]
    python scripts/blender/derelict_place.py --place farm:seed=2
    python scripts/blender/derelict_place.py --place depot:seed=5,decay=0.7
    python scripts/blender/derelict_place.py --all                     one of each
    python scripts/blender/derelict_place.py --packs                   the catalogue a planet settles itself from

A pack is a place as the app's world generator stands it on a planet: not a scene file but an entry
of a catalogue (resources/structures/places/places.json), which says what it is made of (each model
once, and where its copies stand, about the place's middle), how far it reaches (the ground the
planet levels for it), where a road joins it (its gates), and which ground it covers (a grid: where
no grass grows through, and where nothing of the planet's is planted). Single things are packs too
(a lamp post, a ruin), and the catalogue's rules say which kinds stand where: in which land, on what
slope, how far apart, by what road, or along one. Nothing of it is the engine's: a new kind of place
is a function here and a rule.

What was left lying about a place (a drum, a bench, a car under a sheet) is put with a `chance`: the
share of the sites of the pack it is at. A planet gives each site its own share of those, so no two
sites of a pack are alike; a scene file has all of them.

    --kit resources/structures     where the kit is (structures.json, textures/)
    --out samples/places           where places go, each in a folder of its name
    --plants assets/backdrop       the plants the app downloaded for its backdrops; a place is overgrown
                                   with them by its decay (grass and shrubs at the feet of walls, on
                                   rubble, on roofs, in drifts over its ground), unless --bare
    --land meadow                  the land the place stands in: meadow, forest, planet or none. The scene file
                                   asks the app for that backdrop, which keeps clear of what stands in
                                   a scene: level ground as far as the place reaches, no tree in a
                                   house, no grass through a floor. Its own grass then covers the open
                                   ground, and the place adds none in drifts. A planet is a small world
                                   under the place, level as far as the place reaches (up to 180 m from
                                   its middle, less on a planet under 2.6 km in radius). With none it
                                   stands on the bare floor, grown over in drifts as well.

Laid out as the kit is modelled: x to the right, y away (a building's front at -y before it is
turned), metres; written as the scene file has it, Y up. The scene names its files by their full
paths, so it opens on the machine that made it.
"""
import json
import math
import os
import random
import shutil
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import derelict_kit as kit  # noqa: E402

REPO = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
KITDIR = os.path.abspath(kit.opt("--kit", os.path.join(REPO, "resources", "structures")))
OUTROOT = os.path.abspath(kit.opt("--out", os.path.join(REPO, "samples", "places")))
PLANTS = os.path.abspath(kit.opt("--plants", os.path.join(REPO, "assets", "backdrop")))
LAND = kit.opt("--land", "meadow")
if LAND not in ("meadow", "forest", "planet", "none"):
    raise SystemExit("--land is meadow, forest, planet or none")
MODULE = 3.0  # a fence piece's length


def corners(rect, x, y, rot, margin=0.0):
    """The corners of a footprint (x0, y0, x1, y1 about its origin), grown by a margin, turned and put at x, y."""
    x0, y0, x1, y1 = rect
    c, s = math.cos(rot), math.sin(rot)
    pts = [(x0 - margin, y0 - margin), (x1 + margin, y0 - margin), (x1 + margin, y1 + margin), (x0 - margin, y1 + margin)]
    return np.array([(x + px * c - py * s, y + px * s + py * c) for px, py in pts])


def overlap(a, b):
    """Whether two convex outlines overlap: no edge of either has the other wholly beyond it."""
    for poly in (a, b):
        for i in range(len(poly)):
            e = poly[(i + 1) % len(poly)] - poly[i]
            n = np.array((-e[1], e[0]))
            pa, pb = a @ n, b @ n
            if pa.max() <= pb.min() or pb.max() <= pa.min():
                return False
    return True


def grown_by(outline, by):
    """An outline (a rectangle's corners), each side moved out by `by`."""
    mid = outline.mean(0)
    d = outline - mid
    return outline + d / np.maximum(np.linalg.norm(d, axis=1, keepdims=True), 1e-9) * by * math.sqrt(2.0)


def within(outline, X, Y):
    """Which of the points (X, Y) are in a convex outline, whichever way round it is given."""
    e = np.roll(outline, -1, 0) - outline
    side = [e[k, 0] * (Y - outline[k, 1]) - e[k, 1] * (X - outline[k, 0]) for k in range(len(outline))]
    return np.all([q >= 0 for q in side], 0) | np.all([q <= 0 for q in side], 0)


class Place:
    def __init__(self, name, seed=1, root=None):
        self.name, self.seed = name, seed
        self.rng = random.Random(seed)
        self.dir = os.path.join(root or OUTROOT, name)
        os.makedirs(self.dir, exist_ok=True)
        with open(os.path.join(KITDIR, "structures.json")) as f:
            man = json.load(f)
        self.kit = {s["name"]: dict(s, path=os.path.join(KITDIR, s["file"])) for s in man["structures"]}
        # and Poly Haven's (drums, tyres, bins, benches, crates, a car), where the kit has fetched them
        found = os.path.join(KITDIR, "found", "index.json")
        if os.path.exists(found):
            with open(found) as f:
                for q in json.load(f)["structures"]:
                    if os.path.exists(os.path.join(KITDIR, q["file"])):
                        self.kit[q["name"]] = dict(q, path=os.path.join(KITDIR, q["file"]))
        self.roads = 0      # how many roads, tracks and paths it has
        self.ways = []      # their outlines, a stretch each
        self.gates = []     # where a road of the land joins it: the place, and the way out
        self.paved = []     # outlines of hard standing
        self.fenced = []    # outlines of its fence pieces
        self.sets = man["textures"]["sets"]
        try:
            self.tex = os.path.relpath(os.path.join(KITDIR, "textures"), self.dir).replace("\\", "/") + "/"
        except ValueError:
            raise SystemExit("--out has to be on the drive the kit is on: what is made for a place names the kit's textures by the way to them")
        self.items = []     # what stands where: name, x, y, z, rot, outline
        self.clear = []     # outlines nothing is put on
        self.runs = kit.Builder(name + "_runs", seed)
        self.pieces = 0
        self.piped = 0.0    # metres of heating pipe
        self.made = 0
        self.note = ""
        self.planted = []   # what grows: plant, x, y, z, turn, size
        self.roadside = False   # a thing by a road of the land, laid about the road's middle: its pack is about the layout's origin, and nothing grows over it

    def rect(self, name):
        lo, hi = self.kit[name]["min"], self.kit[name]["max"]
        return (lo[0], -hi[2], hi[0], -lo[2])

    def free(self, rect, x, y, rot, margin=1.0):
        mine = corners(rect, x, y, rot, margin)
        return not any(overlap(mine, o) for o in [i["outline"] for i in self.items] + self.clear)

    def put(self, name, x, y, rot=0.0, z=0.0, margin=1.0, force=False, chance=1.0):
        """Stands a structure of the kit at x, y, turned `rot` anticlockwise; False where it would
        stand on another (unless forced). `chance`: of the sites a planet stands the place at, the
        share this is at (what was left lying about; what the place is has 1)."""
        if name not in self.kit:
            return False   # (one of Poly Haven's, not fetched)
        rect = self.rect(name)
        if not force and not self.free(rect, x, y, rot, margin):
            return False
        self.items.append(dict(name=name, x=x, y=y, z=z, rot=rot, outline=corners(rect, x, y, rot), forced=force, chance=chance))
        return True

    def near(self, names, x, y, r0, r1, n=1, margin=1.5, rots=None, tries=80, chance=0.6):
        """Stands n of `names` between r0 and r1 from a point, wherever there is room; how many it
        stood. What is strewn like this was left there: a site has it by `chance` (see put)."""
        done = 0
        names = [q for q in names if q in self.kit]
        for _ in range(tries if names else 0):
            if done == n:
                break
            a, q = self.rng.uniform(0, 2 * math.pi), self.rng.uniform(r0, r1)
            rot = self.rng.choice(rots) if rots else self.rng.uniform(0, 2 * math.pi)
            done += self.put(self.rng.choice(names), x + q * math.cos(a), y + q * math.sin(a), rot, margin=margin, chance=chance)
        return done

    def keep(self, x0, y0, x1, y1):
        """Keeps a rectangle of ground clear of whatever is put after."""
        self.clear.append(corners((x0, y0, x1, y1), 0, 0, 0))

    def gate(self, at, heading):
        """Where a road of the land round the place joins it, and the way it leaves."""
        h = np.array(heading, float)
        self.gates.append((np.array(at, float), h / np.linalg.norm(h)))

    def door(self, item, k=0, out=0.0):
        """Where a door of something that stands is, `out` metres before it, and the way it faces."""
        d = self.kit[item["name"]]["doors"][k]
        c, s = math.cos(item["rot"]), math.sin(item["rot"])
        px, py, fx, fy = d["at"][0], -d["at"][2], d["facing"][0], -d["facing"][2]
        f = np.array((fx * c - fy * s, fx * s + fy * c))
        return np.array((item["x"] + px * c - py * s, item["y"] + px * s + py * c)) + f * out, f

    def way(self, pts, step, round_by=5.0):
        """A line of points, its corners rounded, as places `step` apart at the most: each with the
        way it runs there and how far along it is."""
        line = [np.array(pts[0], float)]
        for a, b, c in zip(pts, pts[1:], pts[2:]):
            a, b, c = (np.array(q, float) for q in (a, b, c))
            u, v = a - b, c - b
            lu, lv = float(np.linalg.norm(u)), float(np.linalg.norm(v))
            ang = math.acos(max(-1.0, min(1.0, float(u @ v) / (lu * lv))))
            if ang > math.pi - 0.05:
                line.append(b)
                continue
            t = min(round_by / math.tan(ang / 2), 0.45 * lu, 0.45 * lv)
            p0, p1 = b + u / lu * t, b + v / lv * t
            line += [(1 - q) ** 2 * p0 + 2 * q * (1 - q) * b + q * q * p1 for q in np.linspace(0, 1, 6)]
        line.append(np.array(pts[-1], float))
        out = [line[0]]
        for a, b in zip(line, line[1:]):
            n = max(1, int(math.ceil(float(np.linalg.norm(b - a)) / step)))
            out += [a + (b - a) * (i + 1) / n for i in range(n)]
        along = np.concatenate([[0.0], np.cumsum([float(np.linalg.norm(b - a)) for a, b in zip(out, out[1:])])])
        runs = [kit.unit(np.append(out[min(i + 1, len(out) - 1)] - out[max(i - 1, 0)], 0.0))[:2] for i in range(len(out))]
        return out, runs, along, line

    def road(self, pts, width=4.5, decay=0.5, mat="tar", kerb=True, h=0.05, gaps=()):
        """A road along a line of points: asphalt (or a track's earth, `mat` "dirt") in patches,
        its edges broken away and holes in it where it has decayed, grass in the holes and the cracks;
        kerbstones along it, but within reach of `gaps` (x, y, reach), where another road joins.
        Nothing is put on it afterwards, and a fence run leaves a gate where it crosses."""
        b, r = self.runs, random.Random(self.seed * 131 + self.roads * 17 + 3)
        self.roads += 1
        line, runs, along, coarse = self.way(pts, 2.4)
        sc = kit.SCALE[mat]
        b.grime = False
        earth = mat == "dirt"
        rows = [[q + np.array((-t[1], t[0])) * o for o in (-width / 2, -width / 6, width / 6, width / 2)] for q, t in zip(line, runs)]
        patch = 1.0
        for i in range(len(line) - 1):
            if r.random() < 0.3:
                patch = 1.0 - 0.3 * r.random()   # another day's asphalt
            for j in range(3):
                mid = (rows[i][j] + rows[i][j + 1] + rows[i + 1][j] + rows[i + 1][j + 1]) / 4
                if r.random() < ((0.45 if earth else 0.22) if j != 1 else 0.03) * (0.3 + decay):
                    b.sprout("floor", [(mid[0], mid[1], 0.0)])
                    continue
                quad = [rows[i][j], rows[i + 1][j], rows[i + 1][j + 1], rows[i][j + 1]]
                uv = [(along[i + k] / sc, (j + m) * width / 3 / sc) for k, m in ((0, 0), (1, 0), (1, 1), (0, 1))]
                b.quad(mat, [(q[0], q[1], h) for q in quad], uv, tint=np.full(3, patch * (1.0 - 0.08 * r.random())))
                # its edge, down to the ground
                for a, e in ((quad[0], quad[1]), (quad[2], quad[3])) if j != 1 else ():
                    b.quad(mat, [(e[0], e[1], h), (a[0], a[1], h), (a[0], a[1], 0.0), (e[0], e[1], 0.0)], [(0, 0), (1, 0), (1, 0.02), (0, 0.02)], tint=np.full(3, 0.6))
            if r.random() < 0.3 * decay:
                b.sprout_line("floor", rows[i][0], rows[i][3], every=0.9)   # a crack across
            if earth and r.random() < 0.5 + 0.4 * decay:
                b.sprout("floor", [(line[i][0], line[i][1], 0.0)])           # the grass between the ruts
            if kerb:
                for side in (0, 3):
                    a, e = rows[i][side], rows[i + 1][side]
                    if any(np.linalg.norm((a + e) / 2 - np.array(g[:2])) < g[2] for g in gaps) or r.random() < 0.04 + 0.2 * decay:
                        continue
                    out = (a - line[i]) / np.linalg.norm(a - line[i]) * 0.09
                    lean = r.uniform(-0.03, 0.03)
                    b.beam("concrete", (a[0] + out[0], a[1] + out[1], 0.07 + lean), (e[0] + out[0] - 0.02 * runs[i][0], e[1] + out[1] - 0.02 * runs[i][1], 0.07 - lean), 0.15, 0.16,
                           tint=np.full(3, 1.0 - 0.2 * r.random()))
        b.grime = True
        # nothing stands on it
        for a, e in zip(coarse, coarse[1:]):
            d = e - a
            L = float(np.linalg.norm(d))
            if L > 1e-6:
                self.ways.append(corners((0.0, -width / 2, L, width / 2), a[0], a[1], math.atan2(d[1], d[0])))
                self.clear.append(corners((0.0, -width / 2 - 0.4, L, width / 2 + 0.4), a[0], a[1], math.atan2(d[1], d[0])))

    def path(self, pts, width=1.2, decay=0.5, slab=0.6):
        """A footpath of square concrete slabs along a line of points, some lifted, some gone."""
        b, r = self.runs, random.Random(self.seed * 137 + self.roads * 19 + 5)
        self.roads += 1
        line, runs, along, coarse = self.way(pts, slab, round_by=1.5)
        n = max(1, int(round(width / slab)))
        for q, t in zip(line[:-1], runs):
            ang = math.atan2(t[1], t[0])
            for k in range(n):
                o = (k - (n - 1) / 2) * slab
                x, y = q[0] - t[1] * o + t[0] * slab / 2, q[1] + t[0] * o + t[1] * slab / 2
                if r.random() < 0.05 + 0.25 * decay:
                    if r.random() < 0.6:
                        b.sprout("floor", [(x, y, 0.0)])
                    continue
                with b.at(x, y, 0.0, rz=ang + r.uniform(-0.04, 0.04), rx=r.uniform(-0.03, 0.03) * decay, ry=r.uniform(-0.03, 0.03) * decay):
                    b.grime = False
                    b.box("stained", (-slab / 2 + 0.012, -slab / 2 + 0.012, -0.02), (slab / 2 - 0.012, slab / 2 - 0.012, 0.045), tint=np.full(3, 1.0 - 0.25 * r.random()))
                    b.grime = True
        for a, e in zip(coarse, coarse[1:]):
            d = e - a
            L = float(np.linalg.norm(d))
            if L > 1e-6:
                self.ways.append(corners((0.0, -width / 2, L, width / 2), a[0], a[1], math.atan2(d[1], d[0])))
                self.clear.append(corners((0.0, -width / 2 - 0.15, L, width / 2 + 0.15), a[0], a[1], math.atan2(d[1], d[0])))

    def pave(self, x0, y0, x1, y1, decay=0.5, slab=5.0):
        """Hard standing over a rectangle of ground: concrete slabs, a few gone where it has decayed,
        grass in their beds and along some joints. Part of the model of the runs. (And what keeps the
        land off it: the backdrop plants nothing on a slab.)"""
        b, r = self.runs, random.Random(self.seed * 77 + 5)
        nx, ny = max(1, round((x1 - x0) / slab)), max(1, round((y1 - y0) / slab))
        sx, sy = (x1 - x0) / nx, (y1 - y0) / ny
        for j in range(ny):
            for i in range(nx):
                ax, ay = x0 + i * sx, y0 + j * sy
                if r.random() < 0.12 * decay:
                    b.sprout_area("floor", ax, ay, ax + sx, ay + sy, per=0.15)
                    continue
                b.grime = False
                b.box("panel", (ax + 0.02, ay + 0.02, 0.0), (ax + sx - 0.02, ay + sy - 0.02, 0.05 + 0.03 * r.random()),
                      tint=np.full(3, 1.0 - 0.14 * r.random()))
                b.grime = True
                if r.random() < 0.5 * decay:
                    b.sprout_line("floor", (ax, ay), (ax + sx, ay), every=0.8)
                if r.random() < 0.5 * decay:
                    b.sprout_line("floor", (ax, ay), (ax, ay + sy), every=0.8)
        self.pieces += 1
        self.paved.append(corners((x0, y0, x1, y1), 0, 0, 0))

    def make(self, generator, seed, **params):
        """One of the kit's generators made for this place alone; its name, to put."""
        self.made += 1
        b = kit.Builder("%s_%s_%d" % (self.name, generator, self.made), seed)
        kit.GENERATORS[generator](b, **params)
        e = kit.write_gltf(b, self.sets, out=self.dir, tex=self.tex)
        self.kit[e["name"]] = dict(e, path=os.path.join(self.dir, e["file"]))
        return e["name"]

    def run(self, pts, pieces, gap=0.1, post=None, closed=False):
        """A fence along a line of points, in pieces 3 m long, its face to the right of the way it
        runs (outwards, round a yard anticlockwise). `gap` of its pieces are missing, as are those
        that would cross a building; `post` ends each stretch."""
        pts = [np.array(p, float) for p in pts]
        if closed:
            pts.append(pts[0])
        for a, e in zip(pts[:-1], pts[1:]):
            d = e - a
            L = float(np.linalg.norm(d))
            u, ang = d / L, math.atan2(d[1], d[0])
            n = int(L // MODULE)
            off = (L - MODULE * n) / 2
            last = None
            for i in range(n):
                c = a + u * (off + MODULE * (i + 0.5))
                if self.rng.random() < gap or not self.free((-MODULE / 2, -0.3, MODULE / 2, 0.3), c[0], c[1], ang, 0.3):
                    if last is not None and post:
                        with self.runs.at(last[0], last[1], 0.0, rz=ang):
                            post(self.runs)
                    last = None
                    continue
                with self.runs.at(c[0], c[1], 0.0, rz=ang):
                    self.rng.choice(pieces)(self.runs)
                self.pieces += 1
                self.fenced.append(corners((-MODULE / 2, -0.15, MODULE / 2, 0.15), c[0], c[1], ang))
                last = c + u * MODULE / 2
            if last is not None and post:
                with self.runs.at(last[0], last[1], 0.0, rz=ang):
                    post(self.runs)

    def inside(self, x, y, skip=None):
        """Whether a point of the ground is under a structure (but for the one numbered `skip`)."""
        q = np.array((x, y))
        for n, i in enumerate(self.items):
            if n == skip or i["z"] > 0:
                continue
            o = i["outline"]
            e, d = np.roll(o, -1, 0) - o, q - o
            if np.all(e[:, 0] * d[:, 1] - e[:, 1] * d[:, 0] >= 0):
                return True
        return False

    def grow(self, decay=0.5, drifts=None):
        """Overgrows the place: the spots each structure marks (sprout, in derelict_kit) are taken the
        more the more it has decayed, and grass comes up in drifts over the open ground (`drifts`:
        when the place has no land round it, whose own grass that is). How many plants."""
        drifts = LAND == "none" if drifts is None else drifts
        if not os.path.isdir(PLANTS):
            kit.log("no plants at %s (the app downloads them with a backdrop): %s stays bare" % (PLANTS, self.name))
            return 0
        r = random.Random(self.seed * 31 + 7)
        spots = []
        for n, i in enumerate(self.items):
            e = self.kit[i["name"]]
            d = e.get("decay", decay)
            c, s = math.cos(i["rot"]), math.sin(i["rot"])
            for kind, pts in e.get("grow", {}).items():
                for gx, gy, gz in pts:
                    x, y = i["x"] + gx * c + gz * s, i["y"] + gx * s - gz * c
                    if kind != "foot" or not self.inside(x, y, n):
                        spots.append((kind, x, y, i["z"] + gy, d))
        for kind, pts in self.runs.grow.items():
            spots += [(kind, x, y, z, decay) for x, y, z in pts if not self.inside(x, y)]
        lo, hi = self.bounds()
        lo, hi = lo - 12, hi + 12
        for _ in range(int((hi[0] - lo[0]) * (hi[1] - lo[1]) * (0.008 + 0.05 * decay)) if drifts else 0):
            x, y = r.uniform(lo[0], hi[0]), r.uniform(lo[1], hi[1])
            if kit.fbm(x * 0.05, y * 0.05, self.seed) > 0.42 + 0.2 * (1 - decay) and not self.inside(x, y):
                spots.append(("wild", x, y, 0.0, decay))
        for kind, x, y, z, d in spots:
            (c0, c1), mix = MIX[kind]
            if r.random() > c0 + (c1 - c0) * d:
                continue
            what = r.choices(list(mix), list(mix.values()))[0]
            f = FLORA[what]
            small = 0.55 if kind == "roof" and what in ("shrub", "sapling") else 1.0
            spread = f["spread"] * (0.5 if kind in ("roof", "rubble") else 1.0)
            for _ in range(r.randint(*f["bunch"])):
                self.planted.append((what, x + r.gauss(0, spread), y + r.gauss(0, spread), z, r.uniform(0, 2 * math.pi), small * r.uniform(*f["scale"])))
        return len(self.planted)

    def pipes(self, pts, decay=0.5):
        """Heating pipes along a line of points (x, y and the height of their middle), in the model of the runs."""
        kit.pipes(self.runs, pts, decay=decay)
        self.pieces += 1
        self.piped += sum(float(np.linalg.norm(np.subtract(e, a))) for a, e in zip(pts[:-1], pts[1:]))

    def bounds(self):
        pts = np.concatenate([i["outline"] for i in self.items])
        return pts.min(0), pts.max(0)

    def own(self):
        """Writes what is made for the place alone and stands at its origin: the model of its runs
        (fences, roads, pipes) and the model of what grows over it. Their files, each with what it
        is called, and a word on the growth."""
        made, grown = [], ""
        if self.pieces or self.roads:
            self.runs.meta = dict(kind="fence", note="the fence and wall runs of %s" % self.name)
            e = kit.write_gltf(self.runs, self.sets, out=self.dir, tex=self.tex)
            made.append((os.path.join(self.dir, e["file"]), "Fences, roads and pipes" if self.piped and self.roads else "Fences and pipes" if self.piped else
                         "Fences and roads" if self.roads else "Fences"))
        if self.planted:
            path, n, tris = write_growth(self.dir, self.name + "_growth", self.planted)
            made.append((path, "Growth"))
            grown = ", %d plants (%.1f M triangles drawn)" % (n, tris / 1e6)
        return made, grown

    def pack(self, kind, root):
        """The place as a planet stands it (see the head of the file): an entry of the catalogue in
        `root`, about the place's middle, as the app has it (Y up: x, up, -y)."""
        own, grown = self.own()
        outlines = [i["outline"] for i in self.items] + self.ways + self.paved + self.fenced
        pts = np.concatenate(outlines + [g[0][None, :] for g in self.gates])
        mid = np.zeros(2) if self.roadside else 0.5 * (pts.min(0) + pts.max(0))
        radius = math.ceil(float(np.linalg.norm(pts - mid, axis=1).max()) + 3.0)
        pieces = {}

        def copy(path, x=None, y=None, z=0.0, rot=0.0, growth=False, chance=1.0):
            rel = os.path.relpath(path, root).replace("\\", "/")
            e = pieces.setdefault(rel, dict(file=rel, copies=[]))
            if growth:
                e["growth"] = True
            x, y = (mid[0], mid[1]) if x is None else (x, y)
            # (x, y, z and its turn; and its chance, where it is not at every site)
            e["copies"].append([round(x - mid[0], 3), round(z, 3), round(-(y - mid[1]), 3), round(rot, 5)] + ([round(chance, 3)] if chance < 1.0 else []))

        for i in self.items:
            copy(self.kit[i["name"]]["path"], i["x"], i["y"], i["z"], i["rot"], chance=i["chance"])
        for path, label in own:
            # (they are modelled about the layout's origin, not the place's middle)
            copy(path, 0.0, 0.0, growth=label == "Growth")
        # the ground it covers, a cell a metre: 1 where something lies on it (no grass through a floor
        # or a road), 2 where nothing of the land's is to stand (no tree in a yard, through a fence,
        # against a wall). What may not be there covers nothing: grass grows where it is not, and
        # round its foot where it is.
        n = 2 * radius
        q = -radius + 0.5 + np.arange(n)
        X, Z = np.meshgrid(q, q)             # a row is one z, as the app has it
        LX, LY = X + mid[0], -Z + mid[1]
        covered, kept = np.zeros((n, n), bool), np.zeros((n, n), bool)
        for i in self.items:
            if i["z"] == 0:
                if i["chance"] >= 1.0:
                    covered |= within(grown_by(i["outline"], 0.2), LX, LY)
                kept |= within(grown_by(i["outline"], 2.5), LX, LY)
        for o in self.ways + self.paved:
            covered |= within(o, LX, LY)
        for o in self.clear:
            kept |= within(o, LX, LY)
        for o in self.fenced:
            kept |= within(grown_by(o, 1.0), LX, LY)
        kept |= covered
        rows = ["".join("3" if c else "2" if k else "0" for c, k in zip(cr, kr)) for cr, kr in zip(covered, kept)]
        entry = dict(name=self.name, kind=kind, note=self.note, radius=radius,
                     gates=[dict(at=[round(float(a[0] - mid[0]), 3), round(float(-(a[1] - mid[1])), 3)], heading=[round(float(h[0]), 5), round(float(-h[1]), 5)])
                            for a, h in self.gates],
                     pieces=list(pieces.values()), clear=dict(cell=1.0, n=n, rows=rows))
        kit.log("%s: a pack of %d models in %d copies%s, %d m about its middle" % (self.name, len(pieces), sum(len(e["copies"]) for e in pieces.values()), grown, radius))
        return entry

    def write(self):
        """The scene file: a group of the place's name, and in it each structure where it stands."""
        props = [dict(id="g:0", kind="group", name=self.name.replace("_", " ").capitalize(), parent=None, visible=True,
                      transform=dict(t=[0, 0, 0], r=[0, 0, 0, 1], s=[1, 1, 1]))]

        def prop(path, label, x=0.0, y=0.0, z=0.0, rot=0.0):
            props.append(dict(id="p:%d" % len(props), kind="model", name=label, parent="g:0", visible=True,
                              transform=dict(t=[round(x, 3), round(z, 3), round(-y, 3)],
                                             r=[0, round(math.sin(rot / 2), 6), 0, round(math.cos(rot / 2), 6)], s=[1, 1, 1]),
                              source=dict(path=path.replace("\\", "/"), rel=None, format="gltf"), model={}))

        count = {}
        for i in self.items:
            e = self.kit[i["name"]]
            base = "Flats" if e.get("kind") == "apartments" else i["name"].replace("_", " ").capitalize()
            count[base] = count.get(base, 0) + 1
            prop(e["path"], base if count[base] == 1 else "%s %d" % (base, count[base]), i["x"], i["y"], i["z"], i["rot"])
        own, grown = self.own()
        for path, label in own:
            prop(path, label)
        lo, hi = self.bounds()
        cx, cy = 0.5 * (lo + hi)
        r = 0.5 * float(np.linalg.norm(hi - lo))
        eye = [round(cx + 0.9 * r, 2), round(0.55 * r + 6, 2), round(-(cy - 1.25 * r), 2)]
        scene = dict(version=3, app="Figure Viewer", subdivision=2, props=props,
                     view=dict(active=None, free=dict(position=eye, target=[round(cx, 2), 4.0, round(-cy, 2)], up=[0, 1, 0],
                                                      lens=dict(focalLength=28, dof=False, fStop=8, focusMode="manual", focusDistance=round(r, 1),
                                                                blades=0, bladeRotation=0, flash=0))))
        if LAND != "none":
            # the land round it: the app's backdrop of that kind (what a scene leaves out is its default)
            scene["backdrop"] = dict(kind=LAND, seed=self.seed)
        path = os.path.join(self.dir, self.name + ".fvscene")
        with open(path, "w") as f:
            json.dump(scene, f, indent=1)
        kit.log("%s: %d structures, %d fence pieces%s, %.0f x %.0f m -> %s" % (self.name, len(self.items), self.pieces, grown, hi[0] - lo[0], hi[1] - lo[1], path))
        return path


# ------------------------------------------------------------------ what grows over a place
# The plants are the backdrop's own (the kit the app downloads into assets/backdrop, Poly Haven, CC0):
# a place copies the shapes it uses into one model of its own, every plant a copy of one of them
# (EXT_mesh_gpu_instancing), and names their textures where they are.
FLORA = {
    # the kit's folder, which of its shapes (by their triangles), how large, and how many stand together how far apart
    "grass": dict(file="grass_medium_01", tris=(250, 1600), scale=(1.4, 2.8), bunch=(5, 11), spread=0.32),
    "fern": dict(file="fern_02", tris=(0, 1e9), scale=(0.8, 1.5), bunch=(1, 3), spread=0.4),
    "shrub": dict(file="shrub_02", tris=(0, 1e9), scale=(0.5, 1.1), bunch=(1, 1), spread=0.0),
    "sapling": dict(file="fir_sapling", tris=(0, 152000), scale=(1.0, 2.6), bunch=(1, 1), spread=0.0),
    "flower": dict(file="dandelion_01", tris=(0, 4000), scale=(1.0, 1.6), bunch=(2, 6), spread=0.3),
    "twigs": dict(file="dry_branches_medium_01", tris=(0, 1e9), scale=(0.8, 1.4), bunch=(1, 2), spread=0.5),
}
# by the kind of spot: the chance one is taken where nothing has decayed and where everything has, and what takes it
MIX = {
    "foot": ((0.15, 0.95), dict(grass=60, fern=12, shrub=20, sapling=8)),
    "floor": ((0.0, 0.7), dict(grass=70, fern=25, twigs=5)),
    "roof": ((0.0, 0.6), dict(grass=85, shrub=10, sapling=5)),
    "rubble": ((0.4, 1.0), dict(grass=55, fern=15, shrub=20, sapling=10)),
    "wild": ((1.0, 1.0), dict(grass=78, flower=8, shrub=7, sapling=4, twigs=3)),
}
COMPONENT = {5120: np.int8, 5121: np.uint8, 5122: np.int16, 5123: np.uint16, 5125: np.uint32, 5126: np.float32}
WIDTH = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4}


class Plant:
    """One glTF of the plant kit: its shapes (a node each), read as they are needed."""

    def __init__(self, folder):
        self.dir = os.path.join(PLANTS, folder)
        with open(os.path.join(self.dir, folder + "_1k.gltf"), encoding="utf8") as f:
            self.doc = json.load(f)
        with open(os.path.join(self.dir, self.doc["buffers"][0]["uri"]), "rb") as f:
            self.blob = f.read()

    def triangles(self, node):
        mesh = self.doc["meshes"][self.doc["nodes"][node]["mesh"]]
        return sum(self.doc["accessors"][p["indices"]]["count"] // 3 for p in mesh["primitives"])

    def shapes(self, lo, hi):
        return [i for i, n in enumerate(self.doc["nodes"]) if "mesh" in n and lo <= self.triangles(i) <= hi]

    def read(self, accessor):
        a = self.doc["accessors"][accessor]
        v = self.doc["bufferViews"][a["bufferView"]]
        dt, w = np.dtype(COMPONENT[a["componentType"]]), WIDTH[a["type"]]
        stride = v.get("byteStride") or dt.itemsize * w
        arr = np.ndarray((a["count"], w), dt, self.blob, v.get("byteOffset", 0) + a.get("byteOffset", 0), (stride, dt.itemsize))
        return arr / np.iinfo(dt).max if a.get("normalized") else arr


class Model:
    """A glTF written piece by piece."""

    def __init__(self):
        self.blob = bytearray()
        self.doc = dict(asset=dict(version="2.0", generator="derelict_place.py", copyright="plants: Poly Haven, CC0"), scene=0, scenes=[dict(nodes=[])],
                        nodes=[], meshes=[], materials=[], textures=[], images=[], samplers=[], bufferViews=[], accessors=[], extensionsUsed=["EXT_mesh_gpu_instancing"])

    def accessor(self, arr, kind, comp, target=None, bounds=False):
        arr = np.ascontiguousarray(arr)
        while len(self.blob) % 4:
            self.blob.append(0)
        view = dict(buffer=0, byteOffset=len(self.blob), byteLength=arr.nbytes)
        if target:
            view["target"] = target
        self.doc["bufferViews"].append(view)
        self.blob.extend(arr.tobytes())
        a = dict(bufferView=len(self.doc["bufferViews"]) - 1, componentType=comp, count=len(arr), type=kind)
        if bounds:
            a["min"], a["max"] = arr.min(0).tolist(), arr.max(0).tolist()
        self.doc["accessors"].append(a)
        return len(self.doc["accessors"]) - 1

    def write(self, folder, name):
        self.doc["buffers"] = [dict(uri=name + ".bin", byteLength=len(self.blob))]
        with open(os.path.join(folder, name + ".bin"), "wb") as f:
            f.write(self.blob)
        path = os.path.join(folder, name + ".gltf")
        with open(path, "w") as f:
            json.dump(self.doc, f, separators=(",", ":"))
        return path


def turned(q):
    """A turn (x, y, z, w) as a matrix."""
    x, y, z, w = q
    return np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
                     [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
                     [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]])


def write_growth(folder, name, planted):
    """One model of every plant of a place: `planted` lists (plant, x, y, z, turn, size) as the place is
    laid out. Each shape of the kit that is used comes over once, with its material; every plant is a
    copy of one. Returns the file and how many plants and triangles it draws."""
    r = random.Random(len(planted))
    out = Model()
    kinds = {}
    for what, x, y, z, turn, size in planted:
        kinds.setdefault(what, []).append((x, y, z, turn, size))
    drawn = 0
    for what, spots in kinds.items():
        f = FLORA[what]
        plant = Plant(f["file"])
        doc = plant.doc
        shapes = plant.shapes(*f["tris"])
        used = sorted(set(doc.get("extensionsUsed", [])) | set(out.doc["extensionsUsed"]))
        out.doc["extensionsUsed"] = used
        # its materials, and the textures they name, where the kit keeps them
        tex0, img0, smp0, mat0 = len(out.doc["textures"]), len(out.doc["images"]), len(out.doc["samplers"]), len(out.doc["materials"])
        out.doc["samplers"] += doc.get("samplers", [])
        for image in doc.get("images", []):
            uri = os.path.relpath(os.path.join(plant.dir, image["uri"]), folder).replace("\\", "/")
            out.doc["images"].append(dict(image, uri=uri))
        for t in doc.get("textures", []):
            t = json.loads(json.dumps(t))
            if "source" in t:
                t["source"] += img0
            if "sampler" in t:
                t["sampler"] += smp0
            for ext in t.get("extensions", {}).values():
                if isinstance(ext, dict) and "source" in ext:
                    ext["source"] += img0
            out.doc["textures"].append(t)

        def retex(o):
            if isinstance(o, dict):
                return {k: (v + tex0 if k == "index" and isinstance(v, int) else retex(v)) for k, v in o.items()}
            return [retex(v) for v in o] if isinstance(o, list) else o

        out.doc["materials"] += [retex(m) for m in doc["materials"]]
        share = [[] for _ in shapes]
        for s in spots:
            share[r.randrange(len(shapes))].append(s)
        for ni, mine in zip(shapes, share):
            if not mine:
                continue
            node = doc["nodes"][ni]
            # the shape as its node turns and sizes it, and no lower than where it stands: the app
            # lays its floor at the lowest thing drawn, and a bush whose twigs droop a foot under its
            # root would take the floor down with them
            own = turned(node.get("rotation", [0, 0, 0, 1])) * np.array(node.get("scale", [1, 1, 1]), float)[None, :]
            prims = []
            for p in doc["meshes"][node["mesh"]]["primitives"]:
                keys = [k for k in ("POSITION", "NORMAL", "TEXCOORD_0", "TANGENT") if k in p["attributes"]]
                V = [plant.read(p["attributes"][k]).astype(float) for k in keys]
                V[0] = V[0] @ own.T
                for i, k in enumerate(keys):
                    if k == "NORMAL":
                        V[i] = V[i] @ np.linalg.inv(own)
                    elif k == "TANGENT":
                        V[i] = np.concatenate([V[i][:, :3] @ own.T, V[i][:, 3:]], 1)
                V, idx = kit.above(V, plant.read(p["indices"]).astype(np.int64).ravel(), V[0][:, 1])
                if not len(idx):
                    continue
                V[0][:, 1] = np.maximum(V[0][:, 1], 0.0)
                for i, k in enumerate(keys):
                    if k in ("NORMAL", "TANGENT"):
                        V[i][:, :3] /= np.maximum(np.linalg.norm(V[i][:, :3], axis=1, keepdims=True), 1e-12)
                att = dict(POSITION=out.accessor(V[0].astype(np.float32), "VEC3", 5126, 34962, True))
                for i, k in enumerate(keys[1:], 1):
                    att[k] = out.accessor(V[i].astype(np.float32), {"NORMAL": "VEC3", "TEXCOORD_0": "VEC2", "TANGENT": "VEC4"}[k], 5126, 34962)
                idx = idx.astype(np.uint32).ravel()
                prims.append(dict(attributes=att, indices=out.accessor(idx, "SCALAR", 5125, 34963), material=p.get("material", 0) + mat0))
                drawn += len(idx) // 3 * len(mine)
            out.doc["meshes"].append(dict(name=node.get("name", what), primitives=prims))
            T = np.array([(x, z, -y) for x, y, z, _, _ in mine], np.float32)
            Rq = np.array([(0.0, math.sin(t / 2), 0.0, math.cos(t / 2)) for _, _, _, t, _ in mine], np.float32)
            S = np.array([[s, s, s] for _, _, _, _, s in mine], np.float32)
            out.doc["nodes"].append(dict(name=node.get("name", what), mesh=len(out.doc["meshes"]) - 1, extensions=dict(EXT_mesh_gpu_instancing=dict(
                attributes=dict(TRANSLATION=out.accessor(T, "VEC3", 5126), ROTATION=out.accessor(Rq, "VEC4", 5126), SCALE=out.accessor(S, "VEC3", 5126))))))
            out.doc["scenes"][0]["nodes"].append(len(out.doc["nodes"]) - 1)
    return out.write(folder, name), len(planted), drawn


# ------------------------------------------------------------------ the fences a place runs
def sheet_fence(decay):
    return [kit.fence_tin] * 3 + [lambda b: kit.fence_tin(b, True)] * (1 + int(decay * 4))


def concrete_wall(decay):
    return [kit.wall_panel] * 4 + [lambda b: kit.wall_panel(b, True)] * (1 + int(decay * 4))


def diamond_fence(decay):
    return ([kit.fence_diamond] * 5 + [lambda b: kit.fence_diamond(b, "leaning")] * (1 + int(decay * 3))
            + [lambda b: kit.fence_diamond(b, "fallen")] * (1 + int(decay * 2)))


PICKETS = [kit.fence_planks]


# ------------------------------------------------------------------ the places
def estate(p, blocks=3, decay=0.5):
    """Blocks of flats of one series round a yard: two face each other across it, a third closes an
    end, a fourth stands behind. At the open end a row of garages and sheds, beyond them a fuel tank
    inside a wall and a water tower, and from there the heating pipes run on trestles to the back of
    the first block, over the lane by an arch; past the closed end a block that was never finished."""
    r = p.rng
    D, yard = 11.6, r.uniform(26, 34)
    side = r.choice((-1, 1))                                  # which end the third block closes
    floors, style = r.choice((4, 5, 5)), r.choice(("panel", "panel", "brick"))
    names, lengths = [], []
    for _ in range(blocks):
        sections = r.choice((2, 3, 3, 4))
        d = round(min(1.0, max(0.05, decay + r.uniform(-0.3, 0.3))), 2)
        names.append(p.make("panel_block", r.randrange(1 << 16), floors=floors, sections=sections, decay=d, style=style))
        lengths.append(sections * 15.4)
    half = max(lengths[:2]) / 2
    p.put(names[0], r.uniform(-3, 3), yard / 2 + D / 2, 0.0, force=True)
    if blocks > 1:
        p.put(names[1], r.uniform(-5, 5), -(yard / 2 + D / 2), math.pi, force=True)
    if blocks > 2:
        p.put(names[2], side * (half + 9 + D / 2), r.uniform(-2, 2), -side * math.pi / 2, force=True)
    if blocks > 3:
        p.put(names[3], r.uniform(-4, 4), yard / 2 + D + 24 + D / 2, 0.0, force=True)
    stood = list(p.items)
    gx = -side * (half + 16)                                   # the open end: garages, sheds, a container or two
    row = p.make("garage_row", r.randrange(1 << 16), units=r.choice((4, 5, 6, 8)), decay=round(min(1.0, max(0.05, decay + r.uniform(-0.2, 0.3))), 2),
                 style=r.choice(("brick", "render")))
    gy = r.uniform(-4, 4)
    p.put(row, gx, gy, side * math.pi / 2, margin=2)
    # the lane past the garages, from the road outside to behind the first block, and the drive off
    # it along that block's doors; slabs to every door, and along the second block's
    lane, yd = -side * (half + 8), yard / 2 - 4.6
    south = -(yard / 2 + D + 26)
    p.road([(lane, south), (lane, yard / 2 + D + 12)], 4.5, decay, gaps=[(lane + side * 2.25, yd, 3.2)])
    p.gate((lane, south), (0, -1))
    p.road([(lane + side * 2.25, yd), (side * (half - 3), yd)], 3.6, decay)
    walk = -yard / 2 + 2.6
    p.path([(lane + side * 2.25, walk), (side * (half - 2), walk)], 1.2, decay)
    for item, to in ((stood[0], yd + 1.8), (stood[1], walk + 0.6) if blocks > 1 else (None, 0)):
        for k in range(len(p.kit[item["name"]].get("doors", [])) if item else 0):
            at, f = p.door(item, k, 1.0)
            if abs(to - at[1]) > 0.7:
                p.path([at, (at[0], to)], 1.2, decay)
            # a bench by the door, its back to the wall, and a bin across the path from it
            back = at - f * 0.2
            p.put("painted_wooden_bench", back[0] + 1.9, back[1], item["rot"] + r.uniform(-0.15, 0.15), force=True, chance=0.7)
            if r.random() < 0.6:
                p.put(r.choice(("metal_trash_can_1", "metal_trash_can_2")), back[0] - 1.5, back[1] + f[1] * 0.1, r.uniform(0, 6.3), force=True, chance=0.7)
                if r.random() < 0.5:
                    p.near(["trashbag"], back[0] - 1.9, back[1], 0.5, 1.2, n=r.randint(1, 3), margin=0.05)
    if blocks > 2:
        for k in range(len(p.kit[stood[2]["name"]].get("doors", []))):
            at, f = p.door(stood[2], k, 1.0)
            p.path([at, at + f * 6.0], 1.2, decay)
    # the yard: a playground toward its closed end, washing lines and a carpet rack toward the open
    y0, y1 = walk + 2.2, yd - 3.6
    yc, x0 = (y0 + y1) / 2, side * half * 0.35
    spots = [-11.0, -5.5, 0.0, 5.5, 11.0]
    r.shuffle(spots)
    for name, dx in zip(("sandbox", "swing", "slide", "climbing_arch", "merry_go_round"), spots):
        p.put(name, x0 + dx + r.uniform(-0.6, 0.6), yc + r.uniform(-0.25, 0.25) * (y1 - y0), r.choice((0.0, math.pi / 2, math.pi, -math.pi / 2)) + r.uniform(-0.2, 0.2), margin=0.6,
              chance=0.85)
    p.put("clothes_posts", -side * half * 0.45, yc + r.uniform(-2, 2), r.uniform(-0.2, 0.2), margin=0.5, chance=0.8)
    p.put("carpet_rack", -side * half * 0.45 - side * 6, yc + r.uniform(-3, 3), math.pi / 2 + r.uniform(-0.3, 0.3), margin=0.5, chance=0.7)
    x = lane + side * 16
    while abs(x) < half - 4:
        p.put(r.choice(("lamp_post", "lamp_post", "lamp_post_leaning")), x, yd - 2.5, math.pi / 2, force=True, chance=0.85)   # (its arm over the drive)
        x += side * r.uniform(24, 30)
    p.keep(-half, -yard / 2 + 3, half, yard / 2 - 3)          # the rest of the yard stays a yard
    # along the lane: lamp posts, a shelter where the bus stopped, a substation, a car left under a sheet
    y = south + 10
    while y < yard / 2 + D + 8:
        p.put(r.choice(("lamp_post", "lamp_post_leaning")), lane + side * 3.1, y, math.pi if side > 0 else 0.0, force=True, chance=0.85)
        y += r.uniform(26, 34)
    p.put("bus_shelter", lane - side * 5.9, south + 7, side * math.pi / 2, margin=0.5, chance=0.8)
    p.put("transformer_hut", lane - side * 7.5, yard / 2 + D + 10, side * math.pi / 2, margin=1)
    p.put("covered_car", lane - side * 3.5, gy + r.uniform(-8, 8), r.choice((0.0, math.pi)) + r.uniform(-0.06, 0.06), force=True, chance=0.5)   # (by the kerb, before a garage door)
    p.near(["old_tyre", "barrel_01", "barrel_03", "rusted_wheel_rim_01", "wooden_crate_02", "metal_jerrycan"], gx, gy, 3, 11, n=r.randint(4, 7), margin=0.15)
    p.near(["tin_shed", "tin_shed", "container_closed", "container_open"], gx, 0, 9, 22, n=3, margin=1.5,
           rots=(0, math.pi / 2, math.pi, -math.pi / 2), chance=0.75)
    p.near(["concrete_blocks", "pallets", "cable_drum"], gx - side * 8, gy, 6, 20, n=r.randint(1, 3), margin=1.0, chance=0.7)
    tx, ty = -side * (half + 46), r.uniform(4, 14)             # the boiler yard: a tank inside a wall, a tower
    p.put("fuel_tank", tx, ty, r.choice((0, math.pi / 2)), margin=2)
    p.put("water_tower", tx + r.uniform(-6, 6), ty - 24, 0.0, margin=2)
    p.put("concrete_shell", side * (half + D + 34), r.uniform(-16, 16), r.choice((0, math.pi / 2)), margin=3)
    w = concrete_wall(decay)
    p.run([(tx - 12, ty - 10), (tx + 12, ty - 10), (tx + 12, ty + 10), (tx - 12, ty + 10)], w, gap=0.1 + 0.3 * decay, post=kit.wall_post, closed=True)
    north = yard / 2 + D + (24 + D if blocks > 3 else 0) + 7
    p.run([(half + 8, north), (-half - 8, north)], sheet_fence(decay), gap=0.08 + 0.3 * decay, post=kit.fence_post)   # (a gate where the lane goes through)
    ya = yard / 2 + D + 4                                      # the pipes: 4 m behind the first block
    xe = side * half * r.uniform(0.1, 0.5)
    p.pipes([(tx, ty + 11.5, 0.05), (tx, ty + 11.5, 0.9), (tx, ya, 0.9), (-side * (half + 11), ya, 0.9), (-side * (half + 11), ya, 4.6),
             (-side * (half + 5), ya, 4.6), (-side * (half + 5), ya, 0.9), (xe, ya, 0.9), (xe, ya - 4.25, 0.9)], decay)
    p.note = "estate of %d %s blocks, %d floors" % (blocks, style, floors)


def farm(p, decay=0.5):
    """A cabin in a fenced yard, a barn and a shed across from it, a paddock by the barn, and the
    older house, burnt out, a little way off."""
    r = p.rng
    side = r.choice((-1, 1))
    p.put("cabin", 0, 0, r.uniform(-0.2, 0.2), force=True)
    # the track in to the gate, and the trodden way from the gate to the porch
    p.road([(0, -11.6), (0, -21), (-side * 10, -31), (-side * 34, -38), (-side * 62, -40)], 2.8, decay, mat="dirt", kerb=False, h=0.03)
    p.gate((-side * 62, -40), (-side * 28, -2))
    p.road([(0, -10.9), (0, -4.7)], 1.3, decay * 0.5, mat="dirt", kerb=False, h=0.03)
    # in the yard: a well, firewood along the cabin's wall, a table, a bench by the porch
    p.put("well", -side * r.uniform(5.2, 6.5), r.uniform(-7.5, -4.5), r.uniform(0, 1.5), margin=0.3)
    p.near(["wooden_bucket_01"], -side * 5.8, -6, 1.2, 2.0, n=1, margin=0.05)
    p.put("woodpile", side * 4.3, r.uniform(-1, 1), math.pi / 2, margin=0.2, chance=0.8)
    p.put("wooden_picnic_table", side * r.uniform(5, 6.5), r.uniform(-8.5, -6), r.uniform(0, 3.1), margin=0.3, chance=0.7)
    p.put("painted_wooden_bench", -2.2, -4.6, r.uniform(-0.1, 0.1), margin=0.1, chance=0.7)
    p.near(["wooden_barrels_01_1", "wooden_barrels_01_2", "barrel_stove"], 0, 4.5, 0, 3.5, n=r.randint(1, 2), margin=0.15)
    bx, by = side * r.uniform(22, 27), r.uniform(4, 12)
    p.put("plank_barn", bx, by, -side * math.pi / 2 + r.uniform(-0.15, 0.15), margin=2)
    p.put("cart", bx - side * r.uniform(8, 10), by + r.uniform(-4, 4), r.uniform(0, 6.3), margin=0.4, chance=0.6)
    p.near(["wooden_ladder", "wooden_barrels_01_1", "wooden_crate_02", "old_tyre", "pallets"], bx, by, 5.5, 9, n=r.randint(2, 4), margin=0.2)
    p.near(["tin_shed"], side * 12, -16, 0, 6, n=1, margin=1.5, chance=1.0)
    a = r.uniform(0, 2 * math.pi)
    p.put("brick_ruin", -side * 34 + 6 * math.cos(a), 26 + 6 * math.sin(a), r.uniform(0, math.pi), margin=2)
    if r.random() < 0.6:
        p.near(["container_closed", "fuel_tank"], bx, by, 14, 24, n=1, margin=2, chance=1.0)
    g = 0.08 + 0.35 * decay
    p.run([(2.5, -11), (9, -11), (9, 9), (-9, 9), (-9, -11), (-2.5, -11)], PICKETS, gap=g, post=kit.fence_post)   # a gate before the porch
    p.run([(bx - side * 7, by + 9), (bx - side * 7, by + 30), (bx + side * 14, by + 30), (bx + side * 14, by + 9)], PICKETS, gap=g, post=kit.fence_post)
    p.run([(side * 5, -24), (side * 20, -24)], sheet_fence(decay), gap=g, post=kit.fence_post)
    p.note = "farm"


def depot(p, decay=0.5):
    """A hangar on an apron kept clear (room to land), a tank, a workshop, containers in a row, one
    stacked, a mast in a corner and a guard tower by the gate, inside a fence of concrete panels;
    pillboxes beyond its corners."""
    r = p.rng
    side = r.choice((-1, 1))
    p.put("hangar", 0, 20, 0.0, force=True)
    p.keep(-20, -44, 20, 4)                                    # the apron
    p.pave(-20, -44, 20, 4, decay)
    # the road in through the gate, blocks across it; lamp posts at the apron's corners
    p.road([(0, -78), (0, -44.4)], 6.0, decay, kerb=False)
    p.gate((0, -78), (0, -1))
    p.put("concrete_road_barrier", -1.7, -56.5, r.uniform(-0.3, 0.3), force=True, chance=0.8)
    p.put("concrete_road_barrier_02", 1.6, -61, r.uniform(-0.3, 0.3), force=True, chance=0.8)
    p.put("concrete_road_barrier", r.uniform(-4.5, -3.5), -59, r.uniform(1.0, 2.0), force=True, chance=0.8)
    for sx, y in ((-1, -44), (1, -44), (-1, 4), (1, 4)):
        p.put(r.choice(("lamp_post", "lamp_post", "lamp_post_leaning")), sx * 21.2, y + (1.5 if y < 0 else -1.5), 0.0 if sx < 0 else math.pi, force=True, chance=0.85)
    ty, wy = r.uniform(14, 24), r.uniform(26, 34)
    p.put("fuel_tank", side * 36, ty, math.pi / 2, margin=2)
    p.put("garage", -side * 34, wy, side * math.pi / 2, margin=2)
    # drums by the tank, tyres and tools by the workshop, crates and pallets along the hangar
    p.near(["barrel_01", "barrel_02", "barrel_03", "barrel_01", "barrel_stove"], side * 36, ty, 4.5, 8, n=r.randint(4, 8), margin=0.1)
    p.near(["old_tyre", "old_tyre", "rusted_wheel_rim_01", "rusted_wheel_rim_02", "hand_truck", "metal_jerrycan", "propane_tank"], -side * 34, wy, 5, 9, n=r.randint(4, 7), margin=0.1)
    p.near(["pallets", "concrete_blocks", "cable_drum", "wooden_military_crate", "old_military_crate_1", "old_military_crate_2", "wooden_crate_02"], -side * 13, 18, 0, 7, n=r.randint(3, 5), margin=0.4)
    p.near(["pallets", "cable_drum", "wooden_military_crate", "barrel_02"], side * 13, 12, 0, 6, n=r.randint(1, 3), margin=0.4)
    x = -side * 31
    for i in range(r.choice((3, 4, 5))):
        name = r.choice(("container_closed", "container_closed", "container_open"))
        y, rot = -6 - i * 3.3, side * math.pi / 2 + r.uniform(-0.06, 0.06)
        if p.put(name, x, y, rot, margin=0.2) and i == 1:
            p.put("container_closed", x + r.uniform(-0.3, 0.3), y, rot + r.uniform(-0.1, 0.1), z=2.591, force=True)
    p.put("radio_mast", side * 40, 44, 0.0, margin=1)
    p.put("watch_tower", side * 13, -48, 0.0 if side > 0 else math.pi, margin=0.5)
    p.near(["tin_shed"], -side * 38, 4, 0, 8, n=1, margin=1.5, chance=1.0)
    p.put("pillbox", -side * r.uniform(60, 66), -r.uniform(56, 62), r.uniform(0, 1.0), margin=2)
    p.put("pillbox", side * r.uniform(60, 66), r.uniform(58, 64), math.pi + r.uniform(0, 1.0), margin=2)
    p.run([(8, -52), (48, -52), (48, 52), (-48, 52), (-48, -52), (-8, -52)], diamond_fence(decay), gap=0.03 + 0.2 * decay)
    p.run([(-side * 20, 6), (-side * 20, 34)], sheet_fence(decay), gap=0.1 + 0.3 * decay, post=kit.fence_post)
    p.note = "depot"


def outpost(p, decay=0.5):
    """A watch tower where a track ends, a pillbox, a hut, a container and a mast inside a wire
    fence, drums and crates left about."""
    r = p.rng
    side = r.choice((-1, 1))
    p.put("watch_tower", 0, 0, r.uniform(-0.2, 0.2), force=True)
    p.road([(side * 6, -3), (side * 6, -14), (side * 2, -27), (0, -42)], 2.8, decay, mat="dirt", kerb=False, h=0.03)
    p.gate((0, -42), (-side * 2, -15))
    p.put("pillbox", -side * r.uniform(11, 14), -r.uniform(7, 11), r.uniform(0, 1.0), margin=1)
    p.put("tin_shed", side * r.uniform(12, 14.5), r.uniform(4, 9), r.choice((0, math.pi / 2, math.pi)), margin=1)
    p.put(r.choice(("container_closed", "container_open")), -side * r.uniform(8, 11), r.uniform(9, 13), r.uniform(-0.2, 0.2), margin=0.5, chance=0.8)
    p.put("radio_mast", side * r.uniform(2, 6), r.uniform(13, 16), 0.0, margin=1)
    p.near(["barrel_01", "barrel_02", "barrel_03", "wooden_military_crate", "old_military_crate_1", "metal_jerrycan", "old_tyre", "pallets"],
           0, 0, 4, 10, n=r.randint(3, 6), margin=0.15)
    p.run([(-21, -21), (21, -21), (21, 21), (-21, 21)], diamond_fence(decay), gap=0.05 + 0.25 * decay, closed=True)
    p.note = "outpost"


def hamlet(p, cabins=4, decay=0.5):
    """Cabins either side of a lane of earth, each in its own fenced yard with its woodpile and its
    bench, one of them burnt out; a well where the lane comes in, a barn and a paddock at its end."""
    r = p.rng
    step, rows = 24.0, (cabins + 1) // 2
    north = rows * step
    p.road([(0, -30), (0, north + 6)], 3.0, decay, mat="dirt", kerb=False, h=0.03)
    p.gate((0, -30), (0, -1))
    burnt, g = r.randrange(cabins), 0.08 + 0.35 * decay
    for k in range(cabins):
        side = 1 if k % 2 == 0 else -1
        x, y = side * r.uniform(13, 16), (k // 2) * step + r.uniform(-3, 3) + (0 if side > 0 else 9)   # (not door to door across the lane)
        rot = -side * math.pi / 2 + r.uniform(-0.12, 0.12)      # its front to the lane
        c, s = math.cos(rot), math.sin(rot)

        def at(lx, ly):
            return x + lx * c - ly * s, y + lx * s + ly * c

        if k == burnt:
            p.put("brick_ruin", *at(0, 3), rot, force=True)
            p.near(["woodpile", "wooden_barrels_01_1", "old_tyre", "wooden_crate_02"], x, y, 6, 10, n=r.randint(1, 2), margin=0.3)
            continue
        p.put("cabin", x, y, rot, force=True)
        # the trodden way from the lane to its porch, firewood along a wall, a bench by the door
        p.road([(side * 1.5, y), (x - side * 4.7, y)], 1.2, decay * 0.5, mat="dirt", kerb=False, h=0.03)
        p.put("woodpile", *at(r.choice((-1, 1)) * 4.3, r.uniform(-1, 1)), rot + math.pi / 2, margin=0.2, chance=0.8)
        p.put("painted_wooden_bench", *at(-2.2, -4.6), rot + r.uniform(-0.1, 0.1), margin=0.1, chance=0.7)
        p.near(["wooden_barrels_01_1", "wooden_barrels_01_2", "barrel_stove", "wooden_bucket_01", "wooden_crate_02", "wooden_ladder"], *at(0, 4.6), 0, 3.5,
               n=r.randint(1, 3), margin=0.15)
        p.run([at(2.0, -8.5), at(7.5, -8.5), at(7.5, 8), at(-7.5, 8), at(-7.5, -8.5), at(-2.0, -8.5)], PICKETS, gap=g, post=kit.fence_post)
    # where the lane comes in: the well, a table by it
    well = r.choice((-1, 1))
    p.put("well", well * r.uniform(4.5, 6), -r.uniform(15, 19), r.uniform(0, 1.5), margin=0.3)
    p.near(["wooden_bucket_01"], well * 5, -17, 1.2, 2.2, n=1, margin=0.05)
    p.put("wooden_picnic_table", -well * r.uniform(5, 7), -r.uniform(14, 20), r.uniform(0, 3.1), margin=0.3, chance=0.7)
    # at its end: the barn, its door to the lane, a cart, a shed, a paddock beside it
    by = north + 16
    p.put("plank_barn", r.uniform(-2, 2), by, r.uniform(-0.1, 0.1), margin=2)
    p.put("cart", r.choice((-1, 1)) * r.uniform(7, 9), by - r.uniform(6, 9), r.uniform(0, 6.3), margin=0.4, chance=0.6)
    p.near(["wooden_ladder", "wooden_barrels_01_1", "wooden_crate_02", "old_tyre", "pallets"], 0, by, 6, 10, n=r.randint(2, 4), margin=0.2)
    p.near(["tin_shed"], -well * 14, by - 4, 0, 5, n=1, margin=1.5, chance=1.0)
    p.run([(well * 6, by - 5), (well * 26, by - 5), (well * 26, by + 12), (well * 6, by + 12)], PICKETS, gap=g, post=kit.fence_post)
    p.note = "hamlet of %d cabins" % cabins


def camp(p, decay=0.5):
    """Where a track ends: containers drawn up round a fire, a shed, a table and benches, drums,
    crates and cans; a sheet fence against the wind behind them, a car left under a sheet."""
    r = p.rng
    side = r.choice((-1, 1))
    p.road([(0, -40), (side * 3, -26), (side * 3, -10)], 2.8, decay, mat="dirt", kerb=False, h=0.03)
    p.gate((0, -40), (-side * 3, -14))
    p.put("barrel_stove", 0, 0, r.uniform(0, 6.3), force=True)                                       # the fire
    p.put("wooden_picnic_table", -side * r.uniform(3.2, 4.2), r.uniform(-2.5, -1), r.uniform(0, 3.1), margin=0.2, chance=0.8)
    for a in (r.uniform(0.3, 0.9), r.uniform(2.2, 2.9)):
        p.put("painted_wooden_bench", 2.4 * math.cos(a), 2.4 * math.sin(a), a + math.pi / 2, margin=0.1, chance=0.75)
    # three sides of a square, open to the track
    box = ("container_closed", "container_closed", "container_open")
    p.put(r.choice(box), r.uniform(-2, 2), r.uniform(11, 13), math.pi / 2 + r.uniform(-0.1, 0.1), margin=0.5)
    p.put(r.choice(box), -r.uniform(10, 12), r.uniform(1, 5), r.uniform(-0.2, 0.2), margin=0.5)
    p.put(r.choice(box), r.uniform(10, 12), r.uniform(0, 4), r.uniform(-0.2, 0.2), margin=0.5, chance=0.8)
    p.put("tin_shed", -side * r.uniform(13, 15), -r.uniform(9, 12), side * math.pi / 2, margin=1)
    p.put("covered_car", side * r.uniform(7.5, 9), -r.uniform(13, 17), r.uniform(-0.3, 0.3), margin=0.4, chance=0.6)
    p.near(["barrel_01", "barrel_02", "barrel_03", "metal_jerrycan", "propane_tank", "wooden_crate_01", "wooden_crate_02", "old_military_crate_1", "old_tyre", "pallets",
            "trashbag", "hand_truck"], 0, 2, 3.5, 10, n=r.randint(6, 10), margin=0.15)
    p.near(["cable_drum", "concrete_blocks", "pallets"], side * 14, 8, 0, 5, n=r.randint(1, 2), margin=0.6)
    p.run([(15, 17), (-15, 17), (-17, 6)], sheet_fence(decay), gap=0.1 + 0.3 * decay, post=kit.fence_post)
    p.note = "camp"


def yard(p, decay=0.5):
    """A service yard by a road: a workshop at the head of a forecourt of slabs, a row of lock-ups
    down one side, two fuel tanks inside a wall on the other, a shelter where the bus stopped;
    cars left under sheets, tyres and drums by the workshop's doors."""
    r = p.rng
    side = r.choice((-1, 1))
    p.pave(-16, -14, 16, 12, decay)
    p.road([(0, -52), (0, -14.4)], 6.0, decay, kerb=False)
    p.gate((0, -52), (0, -1))
    p.put("garage", 0, 19, 0.0, force=True)
    row = p.make("garage_row", r.randrange(1 << 16), units=r.choice((4, 5, 6)), decay=round(min(1.0, max(0.05, decay + r.uniform(-0.2, 0.3))), 2),
                 style=r.choice(("brick", "render")))
    p.put(row, side * 21.6, -1, -side * math.pi / 2, margin=0.2)                                     # (its doors to the forecourt)
    for y in (-7.0, 5.5):
        p.put("fuel_tank", -side * 24, y, math.pi / 2, margin=0.3)
    x0, x1 = sorted((-side * 18.2, -side * 30.0))
    p.run([(x0, -14), (x1, -14), (x1, 12.5), (x0, 12.5)], concrete_wall(decay), gap=0.1 + 0.3 * decay, post=kit.wall_post, closed=True)
    # on the forecourt: what was never fetched, and what the work left
    p.put("covered_car", -side * r.uniform(6, 10), r.uniform(-8, 2), r.uniform(0, 6.3), force=True, chance=0.6)
    p.put("covered_car", side * r.uniform(4, 8), r.uniform(-10, -4), r.choice((0.0, math.pi)) + r.uniform(-0.2, 0.2), force=True, chance=0.5)
    p.near(["old_tyre", "old_tyre", "rusted_wheel_rim_01", "rusted_wheel_rim_02", "hand_truck", "metal_jerrycan", "barrel_01", "barrel_03", "propane_tank"], 0, 11.5, 1.5, 6.5,
           n=r.randint(5, 8), margin=0.1)
    for sx in (-1, 1):
        p.put(r.choice(("lamp_post", "lamp_post", "lamp_post_leaning")), sx * 17.2, -15.5, 0.0 if sx < 0 else math.pi, force=True, chance=0.85)
    p.put("bus_shelter", -side * 5.9, -r.uniform(36, 44), side * math.pi / 2, margin=0.5, chance=0.8)
    p.put("concrete_road_barrier", side * r.uniform(1.6, 2.2), -r.uniform(26, 32), r.uniform(-0.4, 0.4), force=True, chance=0.7)
    # behind the workshop: a substation, a container, what was stacked there
    p.put("transformer_hut", -side * r.uniform(9, 11), r.uniform(21, 24), 0.0, margin=1)
    p.near(["container_closed", "container_open"], side * 12, 24, 0, 5, n=1, margin=1.0, rots=(0, math.pi / 2), chance=0.8)
    p.near(["concrete_blocks", "pallets", "cable_drum", "pallets"], 0, 30, 0, 7, n=r.randint(1, 3), margin=0.6)
    p.run([(20, 34), (-20, 34)], sheet_fence(decay), gap=0.1 + 0.3 * decay, post=kit.fence_post)
    p.note = "service yard"


def airstrip(p, decay=0.5):
    """A strip of slabs to land on, tyres laid along its edges; beside its end an apron with a
    hangar and a workshop, a tower to watch the strip from, a tank, a mast, and the road in."""
    r = p.rng
    side = r.choice((-1, 1))
    half = 85.0
    p.pave(-7, -half, 7, half, decay, slab=7.0)
    y = -half + r.uniform(4, 10)
    while y < half:                                            # its edges marked with what there was
        for sx in (-1, 1):
            p.put("old_tyre", sx * 8.1, y + r.uniform(-1, 1), r.uniform(0, 6.3), force=True, chance=0.6)
        y += r.uniform(20, 26)
    p.keep(-9, -half - 4, 9, half + 4)
    x0, x1 = sorted((side * 7.0, side * 47.0))
    p.pave(x0, -82, x1, -46, decay)
    p.road([(side * 27, -118), (side * 27, -82.4)], 6.0, decay, kerb=False)
    p.gate((side * 27, -118), (0, -1))
    p.put("hangar", side * 30, -31.5, 0.0, force=True)                                               # (its doors to the apron)
    p.put("watch_tower", side * 12, -40, 0.0 if side > 0 else math.pi, margin=0.5)
    p.put("garage", side * 54, -62, -side * math.pi / 2, margin=1)
    p.put("fuel_tank", side * 53, -77, math.pi / 2, margin=1)
    p.put("radio_mast", side * 52, -22, 0.0, margin=1)
    for i in range(r.choice((1, 2, 3))):
        p.put(r.choice(("container_closed", "container_closed", "container_open")), side * 43.5, -36 + i * 7.6, r.uniform(-0.06, 0.06), margin=0.2, chance=0.8)
    for y in (-80.5, -64, -47.5):
        p.put(r.choice(("lamp_post", "lamp_post", "lamp_post_leaning")), side * 9.4, y, math.pi if side > 0 else 0.0, force=True, chance=0.85)
    p.near(["barrel_01", "barrel_02", "barrel_03", "barrel_01", "metal_jerrycan"], side * 53, -77, 4.5, 8, n=r.randint(3, 6), margin=0.1)
    p.near(["pallets", "cable_drum", "wooden_military_crate", "old_military_crate_1", "old_military_crate_2", "hand_truck", "old_tyre"], side * 30, -50, 2, 9,
           n=r.randint(3, 6), margin=0.3)
    p.put("covered_car", side * r.uniform(14, 20), -r.uniform(70, 78), r.uniform(0, 6.3), margin=0.4, chance=0.5)
    p.run([(side * 9, -85), (side * 62, -85), (side * 62, -12)], diamond_fence(decay), gap=0.05 + 0.25 * decay)
    p.note = "airstrip"


def works(p, decay=0.5):
    """The works: two hangars across a yard of slabs, the office at its head never finished, a tank
    farm inside its own wall with the water tower over it, heating pipes on trestles from the tanks
    round to a hangar, lock-ups by the gate, a mast; all of it inside a wall of concrete panels with
    a tower at two corners, the road in through the gate past the blocks."""
    r = p.rng
    side = r.choice((-1, 1))
    p.pave(-30, -30, 30, 20, decay)
    p.road([(0, -96), (0, -30.4)], 6.0, decay, kerb=False)
    p.gate((0, -96), (0, -1))
    p.put("hangar", -45, -4 if side > 0 else r.uniform(-8, 0), math.pi / 2, force=True)              # (their doors to the yard)
    p.put("hangar", 45, -4 if side < 0 else r.uniform(-8, 0), -math.pi / 2, force=True)
    p.put("concrete_shell", side * 12, 30, 0.0, margin=2)
    p.put("transformer_hut", -side * 14, 26, 0.0, margin=1)
    tx, ty = -side * 22, 58
    for k in (-1, 0, 1):
        p.put("fuel_tank", tx + k * 13, ty, 0.0, margin=1)
    p.run([(tx - 21, ty - 9), (tx + 21, ty - 9), (tx + 21, ty + 9), (tx - 21, ty + 9)], concrete_wall(decay), gap=0.1 + 0.3 * decay, post=kit.wall_post, closed=True)
    p.put("water_tower", side * 24, 60, 0.0, margin=2)
    p.put("radio_mast", side * 44, 62, 0.0, margin=1)
    for sx in (-1, 1):
        row = p.make("garage_row", r.randrange(1 << 16), units=6, decay=round(min(1.0, max(0.05, decay + r.uniform(-0.2, 0.3))), 2), style=r.choice(("brick", "render")))
        p.put(row, sx * 22, -42, math.pi, margin=0.5)
    # the pipes: from the tanks' wall, behind a hangar and in at its back
    b = -side * 62
    p.pipes([(tx, ty - 10.5, 0.05), (tx, ty - 10.5, 0.9), (tx, 40, 0.9), (b, 40, 0.9), (b, -4, 0.9), (b + side * 3.2, -4, 0.9)], decay)
    # in the yard: containers in a row, one stacked; lamp posts at its corners; cars under sheets
    for i in range(4):
        y, rot = 14 - i * 3.3, math.pi / 2 + r.uniform(-0.06, 0.06)
        if p.put("container_closed" if i != 2 else "container_open", side * 25, y, rot, force=True) and i == 1:
            p.put("container_closed", side * 25 + r.uniform(-0.3, 0.3), y, rot + r.uniform(-0.1, 0.1), z=2.591, force=True)
    for sx in (-1, 1):
        for y in (-28.5, 18.5):
            p.put(r.choice(("lamp_post", "lamp_post", "lamp_post_leaning")), sx * 29, y, 0.0 if sx < 0 else math.pi, force=True, chance=0.85)
    p.put("covered_car", -side * r.uniform(6, 16), r.uniform(-22, -12), r.uniform(0, 6.3), force=True, chance=0.5)
    p.put("covered_car", side * r.uniform(2, 10), r.uniform(-8, 6), r.uniform(0, 6.3), force=True, chance=0.5)
    p.near(["cable_drum", "pallets", "concrete_blocks", "wooden_military_crate", "old_military_crate_2", "hand_truck"], -27, -4, 0, 7, n=r.randint(3, 5), margin=0.3)
    p.near(["cable_drum", "pallets", "barrel_02", "wooden_crate_02", "old_tyre", "rusted_wheel_rim_01"], 27, -4, 0, 7, n=r.randint(3, 5), margin=0.3)
    p.near(["barrel_01", "barrel_02", "barrel_03", "barrel_01", "metal_jerrycan"], tx, ty - 13, 0, 6, n=r.randint(4, 8), margin=0.1)
    p.near(["old_tyre", "old_tyre", "rusted_wheel_rim_02", "propane_tank", "trashbag", "wooden_crate_01"], 0, -37, 2, 9, n=r.randint(4, 7), margin=0.1)
    # the gate: blocks across the road, a tower over it and one at the far corner
    p.put("concrete_road_barrier", -1.7, -58, r.uniform(-0.3, 0.3), force=True, chance=0.8)
    p.put("concrete_road_barrier_02", 1.6, -63, r.uniform(-0.3, 0.3), force=True, chance=0.8)
    p.put("watch_tower", -side * 12, -46.5, 0.0 if side < 0 else math.pi, margin=0.5)
    p.put("watch_tower", side * 61, 69, 0.0, margin=0.5)
    p.run([(8, -50), (66, -50), (66, 74), (-66, 74), (-66, -50), (-8, -50)], concrete_wall(decay), gap=0.05 + 0.25 * decay, post=kit.wall_post)
    p.note = "works"


def checkpoint(p, decay=0.5):
    """Where a road was watched, laid about the road's middle (the road runs along y; it is the
    land's, none is made here): blocks set across it to slow what came, a pillbox to one side with
    its door away, a tower and a hut to the other, a lamp over it; drums and crates left."""
    r = p.rng
    side = r.choice((-1, 1))
    p.roadside = True
    p.put("concrete_road_barrier", -1.5, -5.5, r.uniform(-0.25, 0.25), force=True)
    p.put("concrete_road_barrier_02", 1.5, 1.0, r.uniform(-0.25, 0.25), force=True)
    p.put("concrete_road_barrier", -1.4, 7.0, r.uniform(-0.25, 0.25), force=True, chance=0.7)
    p.put("concrete_blocks", side * r.uniform(5.6, 6.2), -r.uniform(8, 10), r.uniform(0, 3.1), margin=0.3, chance=0.7)
    p.put("pillbox", -side * r.uniform(9.5, 10.5), r.uniform(-2, 2), -side * math.pi / 2 + r.uniform(-0.3, 0.3), margin=1)
    p.put("watch_tower", side * r.uniform(7.2, 8), -r.uniform(2, 4), -side * math.pi / 2, margin=0.5)
    p.put("tin_shed", side * r.uniform(10.5, 11.5), r.uniform(5.5, 7.5), -side * math.pi / 2, margin=0.5, chance=0.8)
    p.put(r.choice(("lamp_post", "lamp_post_leaning")), side * 4.1, r.uniform(10, 12), math.pi if side > 0 else 0.0, force=True, chance=0.85)
    p.near(["barrel_01", "barrel_02", "wooden_military_crate", "old_military_crate_1", "metal_jerrycan", "old_tyre", "trashbag"], side * 8.5, 1.5, 1.0, 4.5,
           n=r.randint(3, 6), margin=0.15)
    p.note = "checkpoint"


PLACES = {"estate": estate, "farm": farm, "depot": depot, "outpost": outpost, "hamlet": hamlet, "camp": camp, "yard": yard, "airstrip": airstrip, "works": works,
          "checkpoint": checkpoint}

# ------------------------------------------------------------------ the catalogue a planet settles itself from
# The places laid for it (kind, what it is laid with), the single things that are packs of their own
# (kind: the kit's names), and the rules: for each kind the land it stands in and how. All of it
# is read by the app's world generator (fv_world_places in the renderer), none of it is in there.
PACKS = [
    ("estate", dict(seed=1, blocks=3, decay=0.5)),
    ("estate", dict(seed=2, blocks=2, decay=0.75)),
    ("estate", dict(seed=4, blocks=4, decay=0.35)),
    ("farm", dict(seed=1, decay=0.5)),
    ("farm", dict(seed=2, decay=0.8)),
    ("farm", dict(seed=3, decay=0.3)),
    ("depot", dict(seed=1, decay=0.5)),
    ("depot", dict(seed=5, decay=0.7)),
    ("outpost", dict(seed=1, decay=0.5)),
    ("outpost", dict(seed=2, decay=0.8)),
    ("hamlet", dict(seed=1, cabins=4, decay=0.5)),
    ("hamlet", dict(seed=2, cabins=6, decay=0.7)),
    ("camp", dict(seed=1, decay=0.5)),
    ("camp", dict(seed=2, decay=0.8)),
    ("yard", dict(seed=1, decay=0.5)),
    ("yard", dict(seed=3, decay=0.75)),
    ("airstrip", dict(seed=1, decay=0.5)),
    ("works", dict(seed=1, decay=0.6)),
    ("checkpoint", dict(seed=1)),
    ("checkpoint", dict(seed=2)),
]
SINGLES = {
    # alone in the land
    "ruin": ["brick_ruin", "concrete_shell"],
    "bunker": ["pillbox"],
    "mast": ["radio_mast", "water_tower"],
    "hut": ["tin_shed", "container_closed", "well"],
    # along a road
    "lamp": ["lamp_post", "lamp_post", "lamp_post_leaning"],
    "shelter": ["bus_shelter"],
    "substation": ["transformer_hut"],
    "wreck": ["covered_car", "old_tyre", "rusted_wheel_rim_01"],
    "block": ["concrete_road_barrier", "concrete_road_barrier_02", "concrete_blocks", "cable_drum"],
}
RULES = dict(
    # weight: its share of the places that get a road; biomes: how well it likes a land (none: never);
    # slope: the steepest ground it is put on; spacing: metres to the next of any kind with a road;
    # road: the kind of road that is led to its gate; most: no more of the kind than this on a planet.
    # (A small place finds ground that will have it far more often than a large one, so the large
    # are weighted up: measured on a planet 20 km and one 100 km in radius, see the ledger.)
    kinds=[
        dict(kind="estate", weight=3.0, road="road", slope=0.07, spacing=1500, biomes=dict(grassland=1.0, forest=0.8, steppe=0.6, tundra=0.25)),
        dict(kind="farm", weight=4.0, road="track", slope=0.12, spacing=600, biomes=dict(grassland=1.0, forest=0.6, steppe=0.7)),
        dict(kind="depot", weight=2.5, road="road", slope=0.07, spacing=2200, biomes=dict(grassland=0.7, forest=0.5, steppe=1.0, desert=0.8, tundra=0.7)),
        dict(kind="outpost", weight=1.5, road="track", slope=0.15, spacing=900, biomes=dict(grassland=0.5, forest=0.7, steppe=0.8, desert=1.0, tundra=1.0, snow=0.3)),
        dict(kind="hamlet", weight=3.0, road="track", slope=0.1, spacing=800, biomes=dict(grassland=1.0, forest=0.8, steppe=0.5, tundra=0.2)),
        dict(kind="camp", weight=1.2, road="track", slope=0.12, spacing=700, biomes=dict(grassland=0.3, forest=0.5, steppe=0.9, desert=1.0, tundra=0.9, snow=0.3)),
        dict(kind="yard", weight=2.5, road="road", slope=0.08, spacing=1400, biomes=dict(grassland=0.9, forest=0.6, steppe=1.0, desert=0.7, tundra=0.5)),
        dict(kind="airstrip", weight=1.5, most=3, road="road", slope=0.06, spacing=3000, biomes=dict(grassland=0.8, steppe=1.0, desert=0.8, tundra=0.6)),
        dict(kind="works", weight=1.5, most=1, road="road", slope=0.06, spacing=2500, biomes=dict(grassland=1.0, forest=0.6, steppe=1.0, desert=0.6, tundra=0.7)),
        # alone: so many a square kilometre of land that suits them
        dict(kind="ruin", alone=0.5, slope=0.12, biomes=dict(grassland=1.0, forest=1.0, steppe=0.6, tundra=0.3)),
        dict(kind="bunker", alone=0.4, slope=0.2, biomes=dict(grassland=0.6, forest=0.8, steppe=1.0, desert=1.0, tundra=1.0, snow=0.5)),
        dict(kind="mast", alone=0.12, slope=0.1, biomes=dict(grassland=1.0, forest=0.6, steppe=1.0, desert=0.6, tundra=0.8)),
        dict(kind="hut", alone=0.5, slope=0.12, biomes=dict(grassland=1.0, forest=0.8, steppe=0.8, desert=0.4, tundra=0.4)),
    ],
    # width of the carriageway and of the verge either side that eases into the land, metres; its
    # colour (linear), and whether the ground under it is bare of its layers (asphalt) or earth.
    # `like`: the kit's material a place's own road of the kind is made of, whose map's mean colour
    # the catalogue is written with where the map is there (road_colour), so the land's road and the
    # place's meet in one colour; `colour` stands in for a map not fetched.
    roads=[
        dict(name="road", width=6.0, verge=3.0, colour=[0.165, 0.165, 0.17], surface="asphalt", like="tar"),
        dict(name="track", width=3.0, verge=1.5, colour=[0.115, 0.07, 0.048], surface="earth", like="dirt"),
    ],
    # along a road of a kind: a place every so many metres along it has the thing by this chance,
    # `side` metres from its middle (either side), turned to face it and `turn` further, and up to
    # `spin` either way; `within`: only so near a place that has a road; `slope`: only where the
    # ground it reaches is no steeper (a group of things: each stands on the ground under it, upright).
    # In their order: what is stood first keeps the later clear of it.
    along=[
        dict(kind="checkpoint", road="road", every=1800.0, chance=0.5, side=0.01, turn=0.0, spin=0.0, slope=0.04),
        dict(kind="lamp", road="road", every=38.0, chance=0.6, side=3.9, turn=0.0, spin=0.05, within=420.0),
        dict(kind="shelter", road="road", every=640.0, chance=0.55, side=7.2, turn=round(math.pi / 2, 5), spin=0.05),
        dict(kind="substation", road="road", every=900.0, chance=0.4, side=9.5, turn=round(math.pi / 2, 5), spin=0.1, within=600.0),
        dict(kind="wreck", road="road", every=310.0, chance=0.4, side=4.4, turn=round(math.pi / 2, 5), spin=0.5),
        dict(kind="wreck", road="track", every=520.0, chance=0.3, side=2.9, turn=round(math.pi / 2, 5), spin=0.5),
        dict(kind="block", road="road", every=770.0, chance=0.35, side=1.6, turn=0.0, spin=0.6),
    ],
)


def road_colour(material):
    """What a kit material's colour map reflects on average, linear, as a place's road of it is
    tinted (its patches are a little darker than the map); None when the map is not there. The map
    its glTFs name: calibrated where the material has an albedo (kit.colour_map)."""
    try:
        from PIL import Image
        texdir = os.path.join(KITDIR, "textures")
        with open(os.path.join(texdir, "index.json")) as f:
            name = kit.colour_map(kit.MATS[material], json.load(f)["sets"][kit.MATS[material]["tex"]], texdir)
        px = np.asarray(Image.open(os.path.join(texdir, name)).convert("RGB").resize((64, 64)), float) / 255.0
    except (ImportError, OSError, KeyError):
        return None
    linear = np.where(px <= 0.04045, px / 12.92, ((px + 0.055) / 1.055) ** 2.4)
    return [round(float(v), 4) for v in linear.reshape(-1, 3).mean(0) * 0.9]


def lay_pack(kind, root, name=None, **params):
    seed = int(params.pop("seed", 1))
    p = Place(name or "%s_%d" % (kind, seed), seed, root)
    PLACES[kind](p, **params)
    if not kit.opt("--bare") and not p.roadside:
        p.grow(float(params.get("decay", 0.5)), drifts=False)   # (the open ground's grass is the planet's)
    return p.pack(kind, root)


def single(kind, name, root):
    """A thing of the kit as a pack of its own: where it stands, the ground it covers."""
    p = Place("_single", 1, root)
    if not p.put(name, 0, 0, 0.0, force=True):
        return None
    lo, hi = p.items[0]["outline"].min(0), p.items[0]["outline"].max(0)
    radius = math.ceil(float(np.linalg.norm(np.maximum(np.abs(lo), np.abs(hi)))) + 1.5)
    n = 2 * radius
    q = -radius + 0.5 + np.arange(n)
    X, Z = np.meshgrid(q, q)
    covered = within(grown_by(p.items[0]["outline"], 0.2), X, -Z)
    kept = within(grown_by(p.items[0]["outline"], 1.5), X, -Z)
    rows = ["".join("3" if c else "2" if k else "0" for c, k in zip(cr, kr)) for cr, kr in zip(covered, kept)]
    return dict(name=name, kind=kind, note=p.kit[name].get("note", ""), radius=radius, gates=[],
                pieces=[dict(file=os.path.relpath(p.kit[name]["path"], root).replace("\\", "/"), copies=[[0.0, 0.0, 0.0, 0.0]])],
                clear=dict(cell=1.0, n=n, rows=rows))


def packs(root=None, which=PACKS):
    """Lays the catalogue's places and writes it; its file."""
    root = os.path.abspath(root or os.path.join(KITDIR, "places"))
    os.makedirs(root, exist_ok=True)
    entries = [lay_pack(kind, root, **dict(params)) for kind, params in which]
    for kind, names in SINGLES.items():
        for name in dict.fromkeys(names):
            e = single(kind, name, root)
            if e:
                e["weight"] = names.count(name)
                entries.append(e)
    shutil.rmtree(os.path.join(root, "_single"), True)
    have = {e["kind"] for e in entries}
    rules = dict(RULES, kinds=[k for k in RULES["kinds"] if k["kind"] in have], along=[a for a in RULES["along"] if a["kind"] in have],
                 roads=[dict({k: v for k, v in r.items() if k != "like"}, colour=road_colour(r["like"]) or r["colour"]) for r in RULES["roads"]])
    path = os.path.join(root, "places.json")
    with open(path, "w") as f:
        json.dump(dict(version=1, about="What a planet of the app settles itself with: scripts/blender/derelict_place.py --packs", packs=entries, rules=rules), f, separators=(",", ":"))
    kit.log("%d packs of %d kinds -> %s" % (len(entries), len(have), path))
    return path


def lay(spec, name=None):
    kind, _, rest = spec.partition(":")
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
    p = Place(name or "%s_%d" % (kind, seed), seed)
    PLACES[kind](p, **params)
    if not kit.opt("--bare"):
        p.grow(float(params.get("decay", 0.5)))
    return p.write()


if __name__ == "__main__":
    if kit.opt("--packs"):
        packs()
    elif kit.opt("--all"):
        for k in PLACES:
            lay(k + ":seed=1")
    elif kit.opt("--place"):
        lay(kit.opt("--place"), kit.opt("--name"))
    else:
        print(__doc__)
