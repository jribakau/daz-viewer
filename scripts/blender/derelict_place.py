"""Little places laid out from the structures kit: a housing estate, a farm, a depot. Each is written
as a scene file (.fvscene) the app opens, its buildings props of their own, with what is made for
that place alone beside it: its blocks of flats (derelict_kit's panel_block, new ones every time)
and one model of all its fence and wall runs.

    python scripts/blender/derelict_place.py --place estate:seed=3,blocks=3,decay=0.5 [--name n]
    python scripts/blender/derelict_place.py --place farm:seed=2
    python scripts/blender/derelict_place.py --place depot:seed=5,decay=0.7
    python scripts/blender/derelict_place.py --all                     one of each

    --kit resources/structures     where the kit is (structures.json, textures/)
    --out samples/places           where places go, each in a folder of its name

Laid out as the kit is modelled: x to the right, y away (a building's front at -y before it is
turned), metres; written as the scene file has it, Y up. The scene names its files by their full
paths, so it opens on the machine that made it.
"""
import json
import math
import os
import random
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import derelict_kit as kit  # noqa: E402

KITDIR = os.path.abspath(kit.opt("--kit", "resources/structures"))
OUTROOT = os.path.abspath(kit.opt("--out", "samples/places"))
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


class Place:
    def __init__(self, name, seed=1):
        self.name, self.seed = name, seed
        self.rng = random.Random(seed)
        self.dir = os.path.join(OUTROOT, name)
        os.makedirs(self.dir, exist_ok=True)
        with open(os.path.join(KITDIR, "structures.json")) as f:
            man = json.load(f)
        self.kit = {s["name"]: dict(s, path=os.path.join(KITDIR, s["file"])) for s in man["structures"]}
        self.sets = man["textures"]["sets"]
        try:
            self.tex = os.path.relpath(os.path.join(KITDIR, "textures"), self.dir).replace("\\", "/") + "/"
        except ValueError:
            raise SystemExit("--out has to be on the drive the kit is on: what is made for a place names the kit's textures by the way to them")
        self.items = []     # what stands where: name, x, y, z, rot, outline
        self.clear = []     # outlines nothing is put on
        self.runs = kit.Builder(name + "_runs", seed)
        self.pieces = 0
        self.made = 0
        self.note = ""

    def rect(self, name):
        lo, hi = self.kit[name]["min"], self.kit[name]["max"]
        return (lo[0], -hi[2], hi[0], -lo[2])

    def free(self, rect, x, y, rot, margin=1.0):
        mine = corners(rect, x, y, rot, margin)
        return not any(overlap(mine, o) for o in [i["outline"] for i in self.items] + self.clear)

    def put(self, name, x, y, rot=0.0, z=0.0, margin=1.0, force=False):
        """Stands a structure of the kit at x, y, turned `rot` anticlockwise; False where it would
        stand on another (unless forced)."""
        rect = self.rect(name)
        if not force and not self.free(rect, x, y, rot, margin):
            return False
        self.items.append(dict(name=name, x=x, y=y, z=z, rot=rot, outline=corners(rect, x, y, rot)))
        return True

    def near(self, names, x, y, r0, r1, n=1, margin=1.5, rots=None, tries=80):
        """Stands n of `names` between r0 and r1 from a point, wherever there is room; how many it stood."""
        done = 0
        for _ in range(tries):
            if done == n:
                break
            a, q = self.rng.uniform(0, 2 * math.pi), self.rng.uniform(r0, r1)
            rot = self.rng.choice(rots) if rots else self.rng.uniform(0, 2 * math.pi)
            done += self.put(self.rng.choice(names), x + q * math.cos(a), y + q * math.sin(a), rot, margin=margin)
        return done

    def keep(self, x0, y0, x1, y1):
        """Keeps a rectangle of ground clear of whatever is put after."""
        self.clear.append(corners((x0, y0, x1, y1), 0, 0, 0))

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
                last = c + u * MODULE / 2
            if last is not None and post:
                with self.runs.at(last[0], last[1], 0.0, rz=ang):
                    post(self.runs)

    def bounds(self):
        pts = np.concatenate([i["outline"] for i in self.items])
        return pts.min(0), pts.max(0)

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
        if self.pieces:
            self.runs.meta = dict(kind="fence", note="the fence and wall runs of %s" % self.name)
            e = kit.write_gltf(self.runs, self.sets, out=self.dir, tex=self.tex)
            prop(os.path.join(self.dir, e["file"]), "Fences")
        lo, hi = self.bounds()
        cx, cy = 0.5 * (lo + hi)
        r = 0.5 * float(np.linalg.norm(hi - lo))
        eye = [round(cx + 0.9 * r, 2), round(0.55 * r + 6, 2), round(-(cy - 1.25 * r), 2)]
        scene = dict(version=3, app="Figure Viewer", subdivision=2, props=props,
                     view=dict(active=None, free=dict(position=eye, target=[round(cx, 2), 4.0, round(-cy, 2)], up=[0, 1, 0],
                                                      lens=dict(focalLength=28, dof=False, fStop=8, focusMode="manual", focusDistance=round(r, 1),
                                                                blades=0, bladeRotation=0, flash=0))))
        path = os.path.join(self.dir, self.name + ".fvscene")
        with open(path, "w") as f:
            json.dump(scene, f, indent=1)
        kit.log("%s: %d structures, %d fence pieces, %.0f x %.0f m -> %s" % (self.name, len(self.items), self.pieces, hi[0] - lo[0], hi[1] - lo[1], path))
        return path


# ------------------------------------------------------------------ the fences a place runs
def sheet_fence(decay):
    return [kit.fence_tin] * 3 + [lambda b: kit.fence_tin(b, True)] * (1 + int(decay * 4))


def concrete_wall(decay):
    return [kit.wall_panel] * 4 + [lambda b: kit.wall_panel(b, True)] * (1 + int(decay * 4))


PICKETS = [kit.fence_planks]


# ------------------------------------------------------------------ the places
def estate(p, blocks=3, decay=0.5):
    """Blocks of flats of one series round a yard: two face each other across it, a third closes an
    end, a fourth stands behind. At the open end garages and sheds, beyond them a fuel tank inside a
    wall and a water tower; past the closed end a block that was never finished."""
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
    p.keep(-half, -yard / 2 + 3, half, yard / 2 - 3)          # the yard stays a yard
    gx = -side * (half + 16)                                   # the open end: garages, sheds, a container or two
    p.put("garage", gx, r.uniform(-4, 4), side * math.pi / 2, margin=2)
    p.near(["tin_shed", "tin_shed", "container_closed", "container_open"], gx, 0, 9, 22, n=3, margin=1.5,
           rots=(0, math.pi / 2, math.pi, -math.pi / 2))
    tx, ty = -side * (half + 46), r.uniform(4, 14)             # the boiler yard: a tank inside a wall, a tower
    p.put("fuel_tank", tx, ty, r.choice((0, math.pi / 2)), margin=2)
    p.put("water_tower", tx + r.uniform(-6, 6), ty - 24, 0.0, margin=2)
    p.put("concrete_shell", side * (half + D + 34), r.uniform(-16, 16), r.choice((0, math.pi / 2)), margin=3)
    w = concrete_wall(decay)
    p.run([(tx - 12, ty - 10), (tx + 12, ty - 10), (tx + 12, ty + 10), (tx - 12, ty + 10)], w, gap=0.1 + 0.3 * decay, post=kit.wall_post, closed=True)
    north = yard / 2 + D + (24 + D if blocks > 3 else 0) + 7
    p.run([(half + 8, north), (-half - 8, north)], sheet_fence(decay), gap=0.08 + 0.3 * decay, post=kit.fence_post)
    p.note = "estate of %d %s blocks, %d floors" % (blocks, style, floors)


def farm(p, decay=0.5):
    """A cabin in a fenced yard, a barn and a shed across from it, a paddock by the barn, and the
    older house, burnt out, a little way off."""
    r = p.rng
    side = r.choice((-1, 1))
    p.put("cabin", 0, 0, r.uniform(-0.2, 0.2), force=True)
    bx, by = side * r.uniform(22, 27), r.uniform(4, 12)
    p.put("plank_barn", bx, by, -side * math.pi / 2 + r.uniform(-0.15, 0.15), margin=2)
    p.near(["tin_shed"], side * 12, -16, 0, 6, n=1, margin=1.5)
    a = r.uniform(0, 2 * math.pi)
    p.put("brick_ruin", -side * 34 + 6 * math.cos(a), 26 + 6 * math.sin(a), r.uniform(0, math.pi), margin=2)
    if r.random() < 0.6:
        p.near(["container_closed", "fuel_tank"], bx, by, 14, 24, n=1, margin=2)
    g = 0.08 + 0.35 * decay
    p.run([(2.5, -11), (9, -11), (9, 9), (-9, 9), (-9, -11), (-2.5, -11)], PICKETS, gap=g, post=kit.fence_post)   # a gate before the porch
    p.run([(bx - side * 7, by + 9), (bx - side * 7, by + 30), (bx + side * 14, by + 30), (bx + side * 14, by + 9)], PICKETS, gap=g, post=kit.fence_post)
    p.run([(side * 5, -24), (side * 20, -24)], sheet_fence(decay), gap=g, post=kit.fence_post)
    p.note = "farm"


def depot(p, decay=0.5):
    """A hangar on an apron kept clear (room to land), a tank, a workshop, containers in a row, one
    stacked, a mast in a corner and a guard tower by the gate, inside a concrete wall; pillboxes
    beyond its corners."""
    r = p.rng
    side = r.choice((-1, 1))
    p.put("hangar", 0, 20, 0.0, force=True)
    p.keep(-20, -44, 20, 4)                                    # the apron
    p.put("fuel_tank", side * 36, r.uniform(14, 24), math.pi / 2, margin=2)
    p.put("garage", -side * 34, r.uniform(26, 34), side * math.pi / 2, margin=2)
    x = -side * 31
    for i in range(r.choice((3, 4, 5))):
        name = r.choice(("container_closed", "container_closed", "container_open"))
        y, rot = -6 - i * 3.3, side * math.pi / 2 + r.uniform(-0.06, 0.06)
        if p.put(name, x, y, rot, margin=0.2) and i == 1:
            p.put("container_closed", x + r.uniform(-0.3, 0.3), y, rot + r.uniform(-0.1, 0.1), z=2.591, force=True)
    p.put("radio_mast", side * 40, 44, 0.0, margin=1)
    p.put("watch_tower", side * 13, -47, 0.0 if side > 0 else math.pi, margin=1)
    p.near(["tin_shed"], -side * 38, 4, 0, 8, n=1, margin=1.5)
    p.put("pillbox", -side * r.uniform(60, 66), -r.uniform(56, 62), r.uniform(0, 1.0), margin=2)
    p.put("pillbox", side * r.uniform(60, 66), r.uniform(58, 64), math.pi + r.uniform(0, 1.0), margin=2)
    p.run([(8, -52), (48, -52), (48, 52), (-48, 52), (-48, -52), (-8, -52)], concrete_wall(decay), gap=0.04 + 0.25 * decay, post=kit.wall_post)
    p.run([(-side * 20, 6), (-side * 20, 34)], sheet_fence(decay), gap=0.1 + 0.3 * decay, post=kit.fence_post)
    p.note = "depot"


PLACES = {"estate": estate, "farm": farm, "depot": depot}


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
    return p.write()


if __name__ == "__main__":
    if kit.opt("--all"):
        for k in PLACES:
            lay(k + ":seed=1")
    elif kit.opt("--place"):
        lay(kit.opt("--place"), kit.opt("--name"))
    else:
        print(__doc__)
