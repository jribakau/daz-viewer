"""Scrappy single-seat fighter, modelled, textured and exported by script (Blender 5.x).

  blender --background --factory-startup --python scrappy_ship.py -- --out DIR
      [--preview hero,side,top,rear,cockpit,below]   contact sheet with the procedural material
      [--bake --tex 2048]                             bake the procedural material to textures
      [--export]                                      write DIR/scrappy_fighter.glb (bakes first)

Blender axes: metres, Z up, the nose toward -Y, so glTF's +Z is the front after export and the pilot's
left (the boarding side) is +X. The origin is on the ground under the middle of the ship, where the
landing pads stand.
"""
import bisect
import math
import os
import random
import sys
import time

import bmesh
import bpy
import numpy as np
from mathutils import Matrix, Vector
from mathutils.bvhtree import BVHTree

ARGS = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []


def opt(name, default=None):
    if name not in ARGS:
        return default
    i = ARGS.index(name)
    if i + 1 < len(ARGS) and not ARGS[i + 1].startswith("--"):
        return ARGS[i + 1]
    return True


OUT = os.path.abspath(opt("--out", "ship_out"))
os.makedirs(OUT, exist_ok=True)
TEX = int(opt("--tex", 2048))
EXPORT = bool(opt("--export", False))
BAKE = bool(opt("--bake", False)) or EXPORT
PREVIEW = opt("--preview", None)
SAMPLES = int(opt("--samples", 48))
RES = int(opt("--res", 800))
OPEN = float(opt("--open", 0))          # canopy angle for the preview, degrees
GEAR_UP = bool(opt("--gear-up", False))
T0 = time.time()


def log(*a):
    print(f"[ship {time.time() - T0:6.1f}s]", *a, flush=True)


scene = bpy.context.scene
for ob in list(bpy.data.objects):
    bpy.data.objects.remove(ob, do_unlink=True)
for coll in (bpy.data.meshes, bpy.data.materials, bpy.data.images, bpy.data.cameras, bpy.data.lights):
    for b in list(coll):
        coll.remove(b)

ZC = 1.50          # fuselage centre height over the ground


# ------------------------------------------------------------------ colours and looks
def srgb(h):
    h = h.lstrip('#')
    c = [int(h[i:i + 2], 16) / 255.0 for i in (0, 2, 4)]
    return tuple(((x + 0.055) / 1.055) ** 2.4 if x > 0.04045 else x / 12.92 for x in c)


def look(paint, metal=0.0, rough=0.55, wear=0.5, dirt=0.6, panels=0.0, rust=0.0, stripe=0.0):
    return dict(paint=srgb(paint), prm=(metal, rough, wear), prm2=(dirt, panels, rust), prm3=(stripe, 0.0, 0.0))


L_HULL = look('69737b', rough=0.55, wear=0.65, dirt=0.85, panels=1.0, rust=0.5)
L_HULL_ALT = look('5c5f47', rough=0.6, wear=0.75, dirt=0.9, panels=1.0, rust=0.55)
L_STENCIL = look('d6cfbc', rough=0.6, wear=0.9, dirt=0.7, rust=0.2)
L_RADOME = look('3b3f42', rough=0.5, wear=0.45, dirt=0.5)
L_METAL = look('8c8f94', metal=1, rough=0.4, wear=0, dirt=0.6, rust=0.2)
L_DARK = look('3a3a3c', metal=1, rough=0.55, wear=0, dirt=0.45, rust=0.1)
L_CHROME = look('cfd2d6', metal=1, rough=0.14, wear=0, dirt=0.2)
L_INTERIOR = look('3d4245', rough=0.62, wear=0.45, dirt=0.55, panels=0.25)
L_FABRIC = look('4d4b3b', rough=0.92, wear=0.15, dirt=0.55)
L_RUBBER = look('1c1c1c', rough=0.9, wear=0, dirt=0.35)
L_PRIMER = look('8b4b36', rough=0.72, wear=0.65, dirt=0.65, rust=0.45)
L_PATCH_W = look('b3ad9c', rough=0.6, wear=0.7, dirt=0.75, rust=0.3)
L_HAZARD = look('c9a227', rough=0.6, wear=0.7, dirt=0.7, stripe=1.0)
L_NOZ_A = look('6c5b46', metal=1, rough=0.45, wear=0, dirt=0.5, rust=0.1)
L_NOZ_B = look('4d5466', metal=1, rough=0.42, wear=0, dirt=0.45, rust=0.05)
L_TAPE = look('8a8c84', rough=0.65, wear=0.1, dirt=0.5)


def set_look(me, lk, faces=None):
    n = len(me.polygons)
    for name in ("paint", "prm", "prm2", "prm3"):
        a = me.attributes.get(name) or me.attributes.new(name, 'FLOAT_VECTOR', 'FACE')
        vals = [0.0] * (3 * n)
        a.data.foreach_get("vector", vals)
        for i in (range(n) if faces is None else faces):
            vals[3 * i:3 * i + 3] = lk[name]
        a.data.foreach_set("vector", vals)


# ------------------------------------------------------------------ geometry helpers
def pchip(xs, ys):
    n = len(xs)
    h = [xs[i + 1] - xs[i] for i in range(n - 1)]
    d = [(ys[i + 1] - ys[i]) / h[i] for i in range(n - 1)]
    m = [0.0] * n
    m[0], m[-1] = d[0], d[-1]
    for i in range(1, n - 1):
        if d[i - 1] * d[i] > 0:
            w1, w2 = 2 * h[i] + h[i - 1], h[i] + 2 * h[i - 1]
            m[i] = (w1 + w2) / (w1 / d[i - 1] + w2 / d[i])

    def f(x):
        if x <= xs[0]:
            return ys[0]
        if x >= xs[-1]:
            return ys[-1]
        i = min(bisect.bisect_right(xs, x) - 1, n - 2)
        t = (x - xs[i]) / h[i]
        t2, t3 = t * t, t * t * t
        return ((2 * t3 - 3 * t2 + 1) * ys[i] + (t3 - 2 * t2 + t) * h[i] * m[i]
                + (-2 * t3 + 3 * t2) * ys[i + 1] + (t3 - t2) * h[i] * m[i + 1])
    return f


def plin(pts):
    xs, ys = zip(*pts)
    return lambda x: float(np.interp(x, xs, ys))


def cr_path(pts, n=6):
    P = [Vector(p) for p in pts]
    out = []
    for i in range(len(P) - 1):
        p0, p1, p2, p3 = P[max(i - 1, 0)], P[i], P[i + 1], P[min(i + 2, len(P) - 1)]
        for k in range(n):
            t = k / n
            t2, t3 = t * t, t * t * t
            out.append(0.5 * ((2 * p1) + (-p0 + p2) * t + (2 * p0 - 5 * p1 + 4 * p2 - p3) * t2
                              + (-p0 + 3 * p1 - 3 * p2 + p3) * t3))
    out.append(P[-1])
    return out


def loft_bm(rings, cap0=True, cap1=True, closed=True, recalc=True):
    bm = bmesh.new()
    vs = [[bm.verts.new(Vector(p)) for p in r] for r in rings]
    n = len(rings[0])
    seg = n if closed else n - 1
    for i in range(len(rings) - 1):
        a, b = vs[i], vs[i + 1]
        for j in range(seg):
            j2 = (j + 1) % n
            try:
                bm.faces.new((a[j], a[j2], b[j2], b[j]))
            except ValueError:
                pass
    if closed and cap0:
        try:
            bm.faces.new(vs[0])
        except ValueError:
            pass
    if closed and cap1:
        try:
            bm.faces.new(vs[-1])
        except ValueError:
            pass
    bmesh.ops.remove_doubles(bm, verts=bm.verts, dist=1e-5)
    if recalc:
        bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    return bm


def bm_xform(bm, M):
    bmesh.ops.transform(bm, matrix=M, verts=bm.verts)
    return bm


def bm_box(center, size, bevel=0.0, segs=2, rot=None):
    bm = bmesh.new()
    bmesh.ops.create_cube(bm, size=1.0)
    bmesh.ops.scale(bm, vec=size, verts=bm.verts)
    if bevel > 0:
        bmesh.ops.bevel(bm, geom=list(bm.edges), offset=bevel, segments=segs, affect='EDGES',
                        profile=0.5, clamp_overlap=True)
    M = Matrix.Translation(Vector(center))
    if rot is not None:
        M = M @ rot.to_4x4()
    return bm_xform(bm, M)


def bm_cyl(p0, p1, r0, r1=None, segs=12, caps=True):
    p0, p1 = Vector(p0), Vector(p1)
    d = p1 - p0
    bm = bmesh.new()
    bmesh.ops.create_cone(bm, cap_ends=caps, cap_tris=False, segments=segs, radius1=r0,
                          radius2=(r0 if r1 is None else r1), depth=d.length)
    q = Vector((0, 0, 1)).rotation_difference(d.normalized())
    return bm_xform(bm, Matrix.Translation((p0 + p1) / 2) @ q.to_matrix().to_4x4())


def bm_sphere(c, r, scale=(1, 1, 1), u=16, v=10):
    bm = bmesh.new()
    bmesh.ops.create_uvsphere(bm, u_segments=u, v_segments=v, radius=r)
    bmesh.ops.scale(bm, vec=scale, verts=bm.verts)
    return bm_xform(bm, Matrix.Translation(Vector(c)))


def pipe_bm(points, r, segs=10, caps=True, smooth_n=0):
    P = cr_path(points, smooth_n) if smooth_n else [Vector(p) for p in points]
    n = len(P)
    T = [(P[min(i + 1, n - 1)] - P[max(i - 1, 0)]).normalized() for i in range(n)]
    ref = Vector((0, 0, 1)) if abs(T[0].z) < 0.9 else Vector((1, 0, 0))
    N = (ref - T[0] * ref.dot(T[0])).normalized()
    rings = []
    for i in range(n):
        if i:
            ax = T[i - 1].cross(T[i])
            if ax.length > 1e-9:
                N = Matrix.Rotation(T[i - 1].angle(T[i]), 3, ax.normalized()) @ N
            N = (N - T[i] * N.dot(T[i])).normalized()
        B = T[i].cross(N)
        rr = r(i / (n - 1)) if callable(r) else r
        rings.append([P[i] + (N * math.cos(2 * math.pi * k / segs) + B * math.sin(2 * math.pi * k / segs)) * rr
                      for k in range(segs)])
    return loft_bm(rings, cap0=caps, cap1=caps)


def bm_join(bms):
    out = bmesh.new()
    for b in bms:
        vmap = {v: out.verts.new(v.co) for v in b.verts}
        for f in b.faces:
            try:
                out.faces.new([vmap[v] for v in f.verts])
            except ValueError:
                pass
        b.free()
    return out


def mirrored(bm):
    c = bm.copy()
    bmesh.ops.scale(c, vec=(-1, 1, 1), verts=c.verts)
    bmesh.ops.reverse_faces(c, faces=c.faces)
    return c


# ------------------------------------------------------------------ scene objects
def empty(name, loc=(0, 0, 0), parent=None, size=0.25):
    ob = bpy.data.objects.new(name, None)
    ob.empty_display_size = size
    ob.location = Vector(loc)
    scene.collection.objects.link(ob)
    if parent is not None:
        ob.parent = parent
    return ob


ROOT = empty("ScrappyFighter", size=1.0)
PARTS = []          # meshes that share the baked hull material
MAT_PROC = None     # set below


def add_mesh(name, bm, lk, parent=None, sharp=40, smooth=True, mat=None):
    parent = parent or ROOT
    if parent is not ROOT:              # pivots are direct children of ROOT, unrotated
        bmesh.ops.translate(bm, vec=-parent.location, verts=bm.verts)
    me = bpy.data.meshes.new(name)
    bm.to_mesh(me)
    bm.free()
    ob = bpy.data.objects.new(name, me)
    scene.collection.objects.link(ob)
    ob.parent = parent
    if smooth:
        me.shade_smooth()
        me.set_sharp_from_angle(angle=math.radians(sharp))
    if lk is not None:
        set_look(me, lk)
    me.materials.append(mat or MAT_PROC)
    if mat is None:
        PARTS.append(ob)
    return ob


def apply_modifiers(ob):
    dg = bpy.context.evaluated_depsgraph_get()
    me = bpy.data.meshes.new_from_object(ob.evaluated_get(dg), preserve_all_data_layers=True, depsgraph=dg)
    old = ob.data
    ob.modifiers.clear()
    ob.data = me
    bpy.data.meshes.remove(old)
    me.name = ob.name


def boolean(target, cutter, op='DIFFERENCE'):
    m = target.modifiers.new("bool", 'BOOLEAN')
    m.operation = op
    m.object = cutter
    m.solver = 'EXACT'
    apply_modifiers(target)
    if cutter in PARTS:
        PARTS.remove(cutter)
    bpy.data.objects.remove(cutter, do_unlink=True)


# ------------------------------------------------------------------ materials
def sock(coll, ident):
    for s in coll:
        if s.identifier == ident:
            return s
    return coll[ident]


class NB:
    """Small node-graph builder: inputs may be sockets or constants."""

    def __init__(self, nt):
        self.nt = nt
        self.x = 0

    def node(self, kind, **kw):
        n = self.nt.nodes.new(kind)
        for k, v in kw.items():
            setattr(n, k, v)
        n.location = (self.x, 0)
        self.x += 30
        return n

    def put(self, s, v):
        if isinstance(v, bpy.types.NodeSocket):
            self.nt.links.new(v, s)
        else:
            s.default_value = v

    def math(self, op, a, b=None, clamp=False):
        n = self.node('ShaderNodeMath', operation=op, use_clamp=clamp)
        self.put(n.inputs[0], a)
        if b is not None:
            self.put(n.inputs[1], b)
        return n.outputs[0]

    def add(self, a, b, clamp=False):
        return self.math('ADD', a, b, clamp)

    def mul(self, a, b, clamp=False):
        return self.math('MULTIPLY', a, b, clamp)

    def sub(self, a, b, clamp=False):
        return self.math('SUBTRACT', a, b, clamp)

    def smooth(self, x, e0, e1):
        n = self.node('ShaderNodeMapRange', interpolation_type='SMOOTHSTEP')
        self.put(n.inputs['Value'], x)
        n.inputs['From Min'].default_value = e0
        n.inputs['From Max'].default_value = e1
        return n.outputs[0]

    def mixc(self, fac, a, b):
        n = self.node('ShaderNodeMix', data_type='RGBA', blend_type='MIX')
        self.put(sock(n.inputs, 'Factor_Float'), fac)
        self.put(sock(n.inputs, 'A_Color'), a)
        self.put(sock(n.inputs, 'B_Color'), b)
        return sock(n.outputs, 'Result_Color')

    def mixf(self, fac, a, b):
        n = self.node('ShaderNodeMix', data_type='FLOAT')
        self.put(sock(n.inputs, 'Factor_Float'), fac)
        self.put(sock(n.inputs, 'A_Float'), a)
        self.put(sock(n.inputs, 'B_Float'), b)
        return sock(n.outputs, 'Result_Float')

    def mulc(self, a, b):
        n = self.node('ShaderNodeMix', data_type='RGBA', blend_type='MULTIPLY')
        sock(n.inputs, 'Factor_Float').default_value = 1.0
        self.put(sock(n.inputs, 'A_Color'), a)
        self.put(sock(n.inputs, 'B_Color'), b)
        return sock(n.outputs, 'Result_Color')

    def sep(self, v):
        n = self.node('ShaderNodeSeparateXYZ')
        self.put(n.inputs[0], v)
        return n.outputs[0], n.outputs[1], n.outputs[2]

    def vmul(self, v, s):
        n = self.node('ShaderNodeVectorMath', operation='MULTIPLY')
        self.put(n.inputs[0], v)
        self.put(n.inputs[1], s)
        return n.outputs[0]

    def noise(self, v, scale, detail=4.0, rough=0.55, dist=0.0):
        n = self.node('ShaderNodeTexNoise')
        self.put(n.inputs['Vector'], v)
        n.inputs['Scale'].default_value = scale
        n.inputs['Detail'].default_value = detail
        n.inputs['Roughness'].default_value = rough
        n.inputs['Distortion'].default_value = dist
        return n.outputs['Fac']

    def attr(self, name):
        n = self.node('ShaderNodeAttribute', attribute_type='GEOMETRY', attribute_name=name)
        return n.outputs['Vector']


def proc_material(root):
    """The hull's procedural look: patchwork panels, chipped paint, grime, rust and soot; baked for export."""
    mat = bpy.data.materials.new("M_ShipProc")
    mat.use_nodes = True
    nt = mat.node_tree
    nt.nodes.clear()
    b = NB(nt)
    out = b.node('ShaderNodeOutputMaterial')
    bsdf = b.node('ShaderNodeBsdfPrincipled')
    tc = b.node('ShaderNodeTexCoord')
    tc.object = root
    P = tc.outputs['Object']
    paint = b.attr("paint")
    metal, rough, wear = b.sep(b.attr("prm"))
    dirt, panels, rust = b.sep(b.attr("prm2"))
    stripe, _, _ = b.sep(b.attr("prm3"))
    px, py, pz = b.sep(P)

    # panels: staggered rectangular plates projected along the surface's main axis, a few replaced
    geo = b.node('ShaderNodeNewGeometry')
    gx, gy, gz = b.sep(geo.outputs['Normal'])
    ax, ay, az = b.math('ABSOLUTE', gx), b.math('ABSOLUTE', gy), b.math('ABSOLUTE', gz)
    zdom = b.mul(b.math('GREATER_THAN', az, ax), b.math('GREATER_THAN', az, ay))
    xdom = b.mul(b.math('GREATER_THAN', ax, ay), b.sub(1.0, zdom))
    side = b.math('SIGN', px)

    def brick(u, v):
        cv = b.node('ShaderNodeCombineXYZ')
        b.put(cv.inputs[0], u)
        b.put(cv.inputs[1], v)
        br = b.node('ShaderNodeTexBrick', offset=0.5, offset_frequency=2, squash=1.0, squash_frequency=2)
        b.put(br.inputs['Vector'], cv.outputs[0])
        br.inputs['Color1'].default_value = (0, 0, 0, 1)
        br.inputs['Color2'].default_value = (1, 1, 1, 1)
        br.inputs['Mortar'].default_value = (0, 0, 0, 1)
        br.inputs['Scale'].default_value = 1.0
        br.inputs['Mortar Size'].default_value = 0.005
        br.inputs['Mortar Smooth'].default_value = 0.3
        br.inputs['Bias'].default_value = 0.0
        br.inputs['Brick Width'].default_value = 0.9
        br.inputs['Row Height'].default_value = 0.34
        r, _, _ = b.sep(br.outputs['Color'])
        return r, br.outputs['Fac']

    rz, fz = brick(py, px)
    rx, fx = brick(py, b.add(pz, b.mul(side, 37.3)))
    ry, fy = brick(px, b.add(pz, 11.1))
    rnd = b.mixf(zdom, b.mixf(xdom, ry, rx), rz)
    seam = b.mul(b.mixf(zdom, b.mixf(xdom, fy, fx), fz), panels)
    cg = b.math('FRACT', b.mul(rnd, 7.13))
    tint = b.mixc(panels, paint, b.mulc(paint, b.mixc(cg, (0.86, 0.86, 0.86, 1), (1.10, 1.08, 1.07, 1))))
    tint = b.mixc(b.mul(b.smooth(rnd, 0.955, 0.958), panels), tint, (*srgb('5b5e47'), 1))
    tint = b.mixc(b.mul(b.mul(b.smooth(rnd, 0.93, 0.933), b.sub(1.0, b.smooth(rnd, 0.955, 0.958))), panels), tint,
                  (*srgb('7d4535'), 1))
    tint = b.mixc(b.mul(b.sub(1.0, b.smooth(rnd, 0.02, 0.023)), panels), tint, (*srgb('a8a392'), 1))
    bare = b.mul(b.mul(b.smooth(rnd, 0.02, 0.023), b.sub(1.0, b.smooth(rnd, 0.045, 0.048))), panels)
    # hazard stripes
    sw = b.math('FRACT', b.mul(b.add(b.add(px, py), pz), 5.0))
    sband = b.smooth(sw, 0.48, 0.52)
    tint = b.mixc(stripe, tint, b.mixc(sband, (*srgb('c9a227'), 1), (*srgb('1d1d1b'), 1)))

    # chipped paint on edges and seams
    bev = b.node('ShaderNodeBevel', samples=6)
    bev.inputs['Radius'].default_value = 0.012
    dp = b.node('ShaderNodeVectorMath', operation='DOT_PRODUCT')
    b.put(dp.inputs[0], bev.outputs['Normal'])
    b.put(dp.inputs[1], geo.outputs['Normal'])
    edge = b.smooth(b.sub(1.0, dp.outputs['Value']), 0.003, 0.05)
    chipn = b.noise(P, 7.0, detail=10.0, rough=0.7)
    chipf = b.noise(P, 38.0, detail=4.0, rough=0.6)
    wearv = b.add(b.add(b.mul(edge, 0.55), b.mul(chipn, 0.55)), b.add(b.mul(seam, 0.06), b.mul(chipf, 0.18)))
    chips = b.math('MAXIMUM', b.mul(b.smooth(wearv, 0.66, 0.70), wear), bare)
    exposed = b.mul(chips, b.sub(1.0, metal))

    # grime: cavities, blotches, streaks along the length (the flow), seams
    ao = b.node('ShaderNodeAmbientOcclusion', samples=8)
    ao.inputs['Distance'].default_value = 0.35
    cavity = b.sub(1.0, ao.outputs['AO'])
    blot = b.smooth(b.noise(P, 2.2, detail=6.0, rough=0.6), 0.48, 0.78)
    sv = b.node('ShaderNodeVectorMath', operation='MULTIPLY')
    b.put(sv.inputs[0], P)
    sv.inputs[1].default_value = (14.0, 0.9, 14.0)
    streak = b.smooth(b.noise(sv.outputs[0], 1.0, detail=5.0, rough=0.6), 0.52, 0.8)
    grime = b.add(b.add(b.mul(cavity, 1.5), b.mul(blot, 0.45)), b.add(b.mul(streak, 0.35), b.mul(seam, 0.55)))
    grime = b.mul(grime, dirt, clamp=True)

    # rust on old panels and in cavities
    rn = b.noise(P, 2.6, detail=10.0, rough=0.62)
    rustm = b.mul(b.smooth(b.add(b.add(rn, b.mul(b.math('FRACT', b.mul(rnd, 3.7)), 0.1)),
                                 b.add(b.mul(cavity, 0.4), b.mul(seam, 0.12))), 0.72, 0.80), rust, clamp=True)

    # soot behind the engines
    soot = b.mul(b.smooth(py, 3.2, 4.5), b.smooth(b.noise(P, 3.0, detail=4.0), 0.3, 0.7))

    col = b.mixc(rustm, tint, b.mixc(b.smooth(rn, 0.7, 0.9), (*srgb('3e2416'), 1), (*srgb('7a4424'), 1)))
    col = b.mixc(exposed, col, (*srgb('9a9da1'), 1))
    col = b.mixc(b.mul(grime, 0.7), col, (*srgb('3b352c'), 1))
    col = b.mixc(b.mul(soot, 0.85), col, (*srgb('1b1a19'), 1))
    metallic = b.mul(b.math('MAXIMUM', metal, exposed), b.sub(1.0, b.math('MAXIMUM', rustm, b.mul(grime, 0.5))))
    rgh = b.add(b.add(rough, b.mul(grime, 0.3)), b.add(b.mul(rustm, 0.35), b.mul(soot, 0.2)))
    rgh = b.math('MINIMUM', b.math('MAXIMUM', b.sub(rgh, b.mul(exposed, 0.22)), 0.06), 1.0)

    # height: seams sunk, paint stands proud of chips, rust pits, broad dents
    dents = b.noise(P, 1.4, detail=2.0)
    height = b.add(b.add(b.mul(seam, -1.0), b.mul(b.sub(1.0, chips), 0.25)),
                   b.add(b.mul(rustm, b.mul(rn, 0.5)), b.mul(dents, 0.5)))
    bump = b.node('ShaderNodeBump')
    bump.inputs['Strength'].default_value = 0.7
    try:
        bump.inputs['Distance'].default_value = 0.0012
    except KeyError:
        pass
    b.put(bump.inputs['Height'], height)

    b.put(bsdf.inputs['Base Color'], col)
    b.put(bsdf.inputs['Metallic'], metallic)
    b.put(bsdf.inputs['Roughness'], rgh)
    b.put(bsdf.inputs['Normal'], bump.outputs['Normal'])
    nt.links.new(bsdf.outputs['BSDF'], out.inputs['Surface'])
    mat["channels"] = 1
    mat["_sockets"] = 0
    mat_sockets[mat.name] = dict(base=col, rough=rgh, metal=metallic, bsdf=bsdf, out=out)
    return mat


mat_sockets = {}


def mat_plain(name, color, rough=0.5, metal=0.0, emit=None, strength=0.0, transmission=0.0, alpha=1.0):
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    bs = m.node_tree.nodes.get('Principled BSDF')
    bs.inputs['Base Color'].default_value = (*color, 1)
    bs.inputs['Roughness'].default_value = rough
    bs.inputs['Metallic'].default_value = metal
    if emit is not None:
        bs.inputs['Emission Color'].default_value = (*emit, 1)
        bs.inputs['Emission Strength'].default_value = strength
    if transmission:
        bs.inputs['Transmission Weight'].default_value = transmission
        bs.inputs['IOR'].default_value = 1.5
    return m


def display_image(path, W=512):
    """The cockpit displays, drawn once: radar, gauges, a status strip and a map, in four regions."""
    def panel(fn):
        y, x = np.mgrid[0:256, 0:256].astype(np.float32)
        return fn(x, y)

    def line(d, w=1.1):
        return np.exp(-(d / w) ** 2)

    rs = np.random.RandomState(4)

    def radar(x, y):
        cx, cy = x - 128, y - 150
        r = np.hypot(cx, cy)
        a = np.arctan2(cy, cx)
        g = sum(line(r - R) for R in (40, 80, 120)) * 0.6 + line(cx) * (r < 125) * 0.4 + line(cy) * (r < 125) * 0.4
        sweep = np.mod(a + 2.2, 2 * np.pi)
        g += np.where((sweep < 0.9) & (r < 120), (0.9 - sweep) / 0.9 * 0.55, 0)
        for bx, by in rs.uniform(-80, 80, (6, 2)):
            g += np.exp(-((cx - bx) ** 2 + (cy - by) ** 2) / 9.0) * 1.5
        bars = ((y > 12) & (y < 20) & (np.mod(x, 23) < 15) & (x > 10) & (x < 246)) * 0.7
        g += bars + line(np.minimum(np.minimum(x - 3, 252 - x), np.minimum(y - 3, 252 - y))) * 0.5
        return np.stack([g * 0.25, g, g * 0.35], -1)

    def gauges(x, y):
        g = np.zeros_like(x)
        for i, ln in enumerate((0.8, 0.55, 0.92, 0.35, 0.67)):
            y0 = 40 + i * 34
            g += ((y > y0) & (y < y0 + 16) & (x > 30) & (x < 30 + 200 * ln)) * 0.9
            g += ((y > y0 + 18) & (y < y0 + 20) & (x > 30) & (x < 230) & (np.mod(x, 20) < 2)) * 0.6
        g += ((y > 12) & (y < 20) & (np.mod(x, 31) < 22) & (x > 10) & (x < 200)) * 0.7
        g += line(np.minimum(np.minimum(x - 3, 252 - x), np.minimum(y - 3, 252 - y))) * 0.5
        return np.stack([g, g * 0.62, g * 0.18], -1)

    def status(x, y):
        g = ((np.mod(x, 26) < 18) & (y > 30) & (y < 70) & (x > 12) & (x < 240)) * 0.9
        g += ((y > 80) & (y < 84) & (x > 12) & (x < 240)) * 0.6
        g += line(np.minimum(np.minimum(x - 3, 252 - x), np.minimum(y - 3, 98 - y))) * (y < 100) * 0.5
        return np.stack([g * 0.3, g, g * 0.4], -1)

    def mapview(x, y):
        h = np.sin(x * 0.045) + np.sin(y * 0.06 + x * 0.02) + 0.6 * np.sin((x + y) * 0.09)
        g = line((np.mod(h * 3.0, 1.0) - 0.5) * 12.0, 1.4) * 0.45
        route = line(y - (60 + 0.4 * x + 18 * np.sin(x * 0.05)), 1.6) * (x < 200)
        g2 = route + np.exp(-((x - 200) ** 2 + (y - 140) ** 2) / 20.0) * 2
        return np.stack([g2, g * 0.6 + g2 * 0.6, g * 1.0 + g2 * 0.1], -1) * (y < 100)[..., None]

    img = np.zeros((W, W, 3), np.float32)
    img[0:256, 0:256] = panel(radar)
    img[0:256, 256:512] = panel(gauges)
    img[256:512, 0:256] = panel(status)
    img[256:512, 256:512] = panel(mapview)
    img = np.clip(img, 0, 1)[::-1]
    rgba = np.concatenate([img, np.ones((W, W, 1), np.float32)], -1)
    im = bpy.data.images.new("displays", W, W, alpha=False)
    im.pixels.foreach_set(rgba.ravel())
    im.filepath_raw = path
    im.file_format = 'PNG'
    im.save()
    bpy.data.images.remove(im)
    im = bpy.data.images.load(path)
    return im


def mat_display(img, strength):
    m = bpy.data.materials.new("M_Displays")
    m.use_nodes = True
    nt = m.node_tree
    bs = nt.nodes.get('Principled BSDF')
    bs.inputs['Base Color'].default_value = (0.01, 0.01, 0.01, 1)
    bs.inputs['Roughness'].default_value = 0.18
    t = nt.nodes.new('ShaderNodeTexImage')
    t.image = img
    nt.links.new(t.outputs['Color'], bs.inputs['Emission Color'])
    bs.inputs['Emission Strength'].default_value = strength
    return m


MAT_PROC = proc_material(ROOT)
MAT_GLASS = mat_plain("M_CanopyGlass", (0.86, 0.9, 0.88), rough=0.03, transmission=1.0)
MAT_GLOW = mat_plain("M_EngineGlow", (0.05, 0.03, 0.02), rough=0.6, emit=(1.0, 0.56, 0.24), strength=30.0)
MAT_DISPLAY = mat_display(display_image(os.path.join(OUT, "displays.png")), 2.5)
MAT_RED = mat_plain("M_NavRed", (0.3, 0.02, 0.02), rough=0.3, emit=(1.0, 0.05, 0.03), strength=12.0)
MAT_GREEN = mat_plain("M_NavGreen", (0.02, 0.3, 0.05), rough=0.3, emit=(0.05, 1.0, 0.2), strength=12.0)
MAT_WHITE = mat_plain("M_NavWhite", (0.8, 0.8, 0.8), rough=0.3, emit=(1.0, 0.95, 0.9), strength=12.0)


# ------------------------------------------------------------------ fuselage
# y, half width, top over the centre line, bottom under it, centre (relative to ZC), chine angles (deg)
FUS = [
    (-5.75, 0.014, 0.012, 0.011, -0.15, 62, 58),
    (-5.45, 0.105, 0.080, 0.072, -0.145, 62, 58),
    (-5.00, 0.225, 0.170, 0.150, -0.13, 63, 58),
    (-4.40, 0.370, 0.280, 0.250, -0.10, 65, 60),
    (-3.70, 0.520, 0.395, 0.355, -0.06, 68, 62),
    (-3.00, 0.630, 0.465, 0.430, -0.03, 72, 64),
    (-2.20, 0.710, 0.515, 0.480, -0.01, 76, 66),
    (-1.30, 0.770, 0.555, 0.505, 0.0, 80, 68),
    (-0.40, 0.800, 0.555, 0.510, 0.0, 82, 70),
    (0.60, 0.810, 0.500, 0.490, 0.0, 84, 72),
    (1.60, 0.800, 0.450, 0.460, 0.0, 85, 74),
    (2.60, 0.780, 0.400, 0.420, 0.0, 85, 75),
    (3.40, 0.760, 0.370, 0.390, 0.0, 85, 75),
    (3.70, 0.750, 0.360, 0.380, 0.0, 85, 75),
]
FY = [r[0] for r in FUS]
FF = {k: pchip(FY, [r[i + 1] for r in FUS]) for i, k in enumerate(("w", "ht", "hb", "c", "phi", "psi"))}
MT, MB = 22, 14


def fus_p(y):
    return {k: f(y) for k, f in FF.items()}


def half_profile(p):
    pc, sc = math.radians(p["phi"]), math.radians(p["psi"])
    At, Bt = p["w"] / math.sin(pc), p["ht"] / (1 - math.cos(pc))
    z0t = -Bt * math.cos(pc)
    Ab, Bb = p["w"] / math.sin(sc), p["hb"] / (1 - math.cos(sc))
    z0b = Bb * math.cos(sc)
    pts = [(At * math.sin(pc * k / MT), z0t + Bt * math.cos(pc * k / MT)) for k in range(MT + 1)]
    pts += [(Ab * math.sin(sc * k / MB), z0b - Bb * math.cos(sc * k / MB)) for k in range(MB - 1, -1, -1)]
    return pts


def fus_ring(y):
    p = fus_p(y)
    c = ZC + p["c"]
    half = half_profile(p)
    right = [Vector((x, y, c + z)) for x, z in half]
    left = [Vector((-x, y, c + z)) for x, z in reversed(half[1:-1])]
    return right + left


def fus_top_z(x, y):
    p = fus_p(y)
    pc = math.radians(p["phi"])
    At, Bt = p["w"] / math.sin(pc), p["ht"] / (1 - math.cos(pc))
    f = math.asin(min(1.0, abs(x) / At))
    return ZC + p["c"] - Bt * math.cos(pc) + Bt * math.cos(f)


def hull_pt(y, ang):
    """A point near the hull at station y, ang degrees round from the top toward +X."""
    p = fus_p(y)
    a = math.radians(ang)
    return Vector((p["w"] * math.sin(a), y, ZC + p["c"] + (p["ht"] if math.cos(a) > 0 else p["hb"]) * math.cos(a)))


log("fuselage")
ys = [FY[0] + (FY[-1] - FY[0]) * (k / 119) ** 1.3 for k in range(120)]
FUSE = add_mesh("hull_fuselage", loft_bm([fus_ring(y) for y in ys]), L_HULL, sharp=38)

# cockpit tub
TUB_Y0, TUB_Y1 = -3.225, -1.075
cut = add_mesh("cutter", bm_box((0, (TUB_Y0 + TUB_Y1) / 2, ZC + 0.48), (0.78, TUB_Y1 - TUB_Y0, 1.8), bevel=0.12, segs=4),
               L_INTERIOR)
boolean(FUSE, cut)
me = FUSE.data
radome = [p.index for p in me.polygons if p.center.y < -4.35]
set_look(me, L_RADOME, radome)
tub = [p.index for p in me.polygons if TUB_Y0 - 0.01 < p.center.y < TUB_Y1 + 0.01 and abs(p.center.x) < 0.40
       and p.center.z < fus_top_z(p.center.x, p.center.y) - 0.015]
set_look(me, L_INTERIOR, tub)
# a spine panel that never got put back
SP_Y0, SP_Y1 = 0.72, 1.38
SP_Z = fus_top_z(0, (SP_Y0 + SP_Y1) / 2)
cut = add_mesh("cutter2", bm_box((0, (SP_Y0 + SP_Y1) / 2, SP_Z + 0.13), (0.44, SP_Y1 - SP_Y0, 0.50), 0.01, 1), L_DARK)
boolean(FUSE, cut)
me = FUSE.data
hole = [p.index for p in me.polygons if SP_Y0 - 0.01 < p.center.y < SP_Y1 + 0.01 and abs(p.center.x) < 0.23
        and p.center.z < fus_top_z(p.center.x, p.center.y) - 0.006]
set_look(me, L_DARK, hole)
me.set_sharp_from_angle(angle=math.radians(38))

_bm = bmesh.new()
_bm.from_mesh(FUSE.data)
HULL = BVHTree.FromBMesh(_bm)
_bm.free()


def on_hull(p, lift=0.0):
    loc, nrm, _, _ = HULL.find_nearest(Vector(p))
    return loc + nrm * lift, nrm


# ------------------------------------------------------------------ canopy
log("canopy")
CY0, CY1 = -3.42, -0.90


def can_a(s):
    return 0.47 * max(0.0, math.sin(math.pi * min(1.0, s) ** 0.72)) ** 0.33


def can_h(s):
    return 0.60 * max(0.0, math.sin(math.pi * min(1.0, s) ** 0.62)) ** 0.62


def canopy_point(s, th, grow=0.0):
    y = CY0 + (CY1 - CY0) * s
    a = can_a(s) + grow
    x = a * math.cos(th)
    zb = fus_top_z(x, y) - 0.025
    return Vector((x, y, zb + (can_h(s) + grow) * max(0.0, math.sin(th)) ** 0.8))


HINGE = empty("canopy", (0, CY1 + 0.02, fus_top_z(0, CY1) + 0.02), ROOT)
srange = [0.012 + 0.976 * k / 47 for k in range(48)]
th_range = [math.pi * k / 40 for k in range(41)]
glass_rings = [[canopy_point(s, th) for th in th_range] for s in srange]
gbm = loft_bm(glass_rings, cap0=False, cap1=False, closed=False, recalc=False)
for f in gbm.faces:              # outward: the face normal should point away from the canopy's middle
    mid = Vector((0, f.calc_center_median().y, ZC + 0.2))
    if f.normal.dot(f.calc_center_median() - mid) < 0:
        f.normal_flip()
add_mesh("canopy_glass", gbm, None, parent=HINGE, sharp=80, mat=MAT_GLASS)

rail_l = [canopy_point(s, 0.0, 0.012) for s in [k / 30 for k in range(31)]]
rail_r = [canopy_point(s, math.pi, 0.012) for s in [k / 30 for k in range(31)]]
bow = [canopy_point(0.27, th, 0.012) for th in th_range[::2]]
bow2 = [canopy_point(0.63, th, 0.010) for th in th_range[::2]]
frame = bm_join([pipe_bm(rail_l, 0.03, 8), pipe_bm(rail_r, 0.03, 8), pipe_bm(bow, 0.028, 8),
                 pipe_bm(bow2, 0.016, 8)])
add_mesh("canopy_frame", frame, L_DARK, parent=HINGE, sharp=60)
# a bolted strap repair on the canopy
add_mesh("canopy_strap", pipe_bm([canopy_point(0.80, th, 0.008) for th in th_range[8:33:2]], 0.012, 6),
         L_TAPE, parent=HINGE)

# ------------------------------------------------------------------ cockpit
log("cockpit")
tilt = Matrix.Rotation(math.radians(-13), 3, 'X')
seat = [
    bm_box((0, -1.48, ZC - 0.17), (0.46, 0.44, 0.10), 0.02),
    bm_box((0, -1.20, ZC + 0.22), (0.48, 0.09, 0.78), 0.025, rot=tilt),
    bm_box((0, -1.07, ZC + 0.66), (0.34, 0.15, 0.22), 0.03, rot=tilt),
    bm_box((0.255, -1.25, ZC + 0.12), (0.04, 0.12, 0.95), 0.01, rot=tilt),
    bm_box((-0.255, -1.25, ZC + 0.12), (0.04, 0.12, 0.95), 0.01, rot=tilt),
    bm_box((0, -1.48, ZC - 0.32), (0.30, 0.30, 0.20), 0.02),
]
add_mesh("seat_frame", bm_join(seat), L_DARK)
add_mesh("seat_cushions", bm_join([bm_box((0, -1.50, ZC - 0.105), (0.40, 0.40, 0.05), 0.02, 3),
                                   bm_box((0, -1.262, ZC + 0.20), (0.40, 0.05, 0.62), 0.02, 3, rot=tilt)]),
         L_FABRIC)
add_mesh("seat_handle", pipe_bm([(-0.12, -1.69, ZC - 0.20), (-0.12, -1.76, ZC - 0.10), (0.12, -1.76, ZC - 0.10),
                                 (0.12, -1.69, ZC - 0.20)], 0.012, 8, smooth_n=4), L_HAZARD)
panel_rot = Matrix.Rotation(math.radians(-18), 3, 'X')
PANEL_C = Vector((0, -2.42, ZC + 0.20))
add_mesh("instrument_panel", bm_join([bm_box(PANEL_C, (0.72, 0.10, 0.40), 0.015, rot=panel_rot),
                                      bm_box((0, -2.36, ZC + 0.42), (0.78, 0.36, 0.045), 0.015),
                                      bm_box((0.31, -1.95, ZC - 0.07), (0.13, 0.82, 0.10), 0.015),
                                      bm_box((-0.31, -1.95, ZC - 0.07), (0.13, 0.82, 0.10), 0.015),
                                      bm_box((0.12, -2.85, ZC - 0.30), (0.08, 0.04, 0.16), 0.01),
                                      bm_box((-0.12, -2.85, ZC - 0.30), (0.08, 0.04, 0.16), 0.01)]), L_INTERIOR)


def screen_quad(name, M, w, h, uv):
    """A display facing local +Y, its image the right way round for someone in front of it."""
    (u0, v0), (u1, v1) = uv
    bm = bmesh.new()
    lay = bm.loops.layers.uv.new("UVMap")
    a, b2 = w / 2, h / 2
    f = bm.faces.new([bm.verts.new(Vector(p)) for p in ((-a, 0, -b2), (-a, 0, b2), (a, 0, b2), (a, 0, -b2))])
    for loop in f.loops:
        x, _, z = loop.vert.co
        loop[lay].uv = (u1 - (x + a) / (2 * a) * (u1 - u0), v0 + (z + b2) / (2 * b2) * (v1 - v0))
    add_mesh(name, bm_xform(bm, M), None, mat=MAT_DISPLAY, smooth=False)


PANEL_M = Matrix.Translation(PANEL_C) @ panel_rot.to_4x4()
add_mesh("screen_bezels", bm_join([bm_xform(bm_box((x, 0.054, z), (w + 0.025, 0.008, h + 0.025), 0.004), PANEL_M)
                                   for x, z, w, h in ((0.17, 0.01, 0.20, 0.15), (-0.17, 0.01, 0.20, 0.15),
                                                      (0.0, -0.125, 0.09, 0.07))]), L_DARK)
screen_quad("screen_left", PANEL_M @ Matrix.Translation((0.17, 0.0585, 0.01)), 0.20, 0.15, ((0.0, 0.5), (0.5, 1.0)))
screen_quad("screen_right", PANEL_M @ Matrix.Translation((-0.17, 0.0585, 0.01)), 0.20, 0.15, ((0.5, 0.5), (1.0, 1.0)))
screen_quad("screen_mid", PANEL_M @ Matrix.Translation((0.0, 0.0585, -0.125)), 0.09, 0.07, ((0.0, 0.0), (0.5, 0.39)))
add_mesh("stick", bm_join([bm_cyl((0, -1.92, ZC - 0.42), (0, -1.92, ZC + 0.02), 0.016, segs=10),
                           bm_cyl((0, -1.92, ZC - 0.42), (0, -1.92, ZC - 0.30), 0.07, 0.025, segs=12),
                           bm_box((0, -1.925, ZC + 0.07), (0.04, 0.05, 0.11), 0.012),
                           bm_box((0.31, -1.78, ZC + 0.02), (0.03, 0.05, 0.12), 0.008),
                           bm_box((0.31, -1.78, ZC + 0.085), (0.05, 0.06, 0.04), 0.012)]), L_RUBBER)
# a tablet taped to the glare shield
TAB_M = Matrix.Translation((-0.25, -2.27, ZC + 0.505)) @ (Matrix.Rotation(math.radians(8), 3, 'Z')
                                                           @ Matrix.Rotation(math.radians(-18), 3, 'X')).to_4x4()
add_mesh("tablet", bm_xform(bm_box((0, 0, 0), (0.21, 0.015, 0.14), 0.006), TAB_M), L_DARK)
screen_quad("tablet_screen", TAB_M @ Matrix.Translation((0, 0.0081, 0)), 0.19, 0.12, ((0.5, 0.0), (1.0, 0.39)))
add_mesh("tablet_tape", bm_join([bm_xform(bm_box((x, 0, 0), (0.035, 0.022, 0.17), 0.003), TAB_M)
                                 for x in (-0.095, 0.095)]), L_TAPE)
hud_rot = Matrix.Rotation(math.radians(-28), 3, 'X')
add_mesh("hud_glass", bm_box((0, -2.33, ZC + 0.56), (0.17, 0.004, 0.13), 0.0, rot=hud_rot), None, mat=MAT_GLASS)
add_mesh("hud_frame", bm_join([bm_box((0.09, -2.33, ZC + 0.53), (0.012, 0.02, 0.16), 0.003, rot=hud_rot),
                               bm_box((-0.09, -2.33, ZC + 0.53), (0.012, 0.02, 0.16), 0.003, rot=hud_rot)]), L_DARK)

# ------------------------------------------------------------------ wings, tails, fins
log("wings")
W_LE = plin([(0.50, -2.90), (1.25, -0.80), (4.00, 1.90)])
W_TE = plin([(0.50, 2.85), (4.00, 2.75)])
W_T = plin([(0.50, 0.17), (4.00, 0.045)])
W_Z = plin([(0.50, ZC - 0.06), (4.00, ZC - 0.10)])
wx = [0.50, 0.65, 0.80, 1.00, 1.25, 1.50, 1.80, 2.10, 2.40, 2.70, 3.00, 3.30, 3.60, 3.85, 4.00]


def airfoil(v):
    return max(0.0, math.sin(math.pi * v ** 0.8)) ** 0.7


def wing_bm(xs, LE, TE, tmax, zc, nv=22):
    vs = [0.5 - 0.5 * math.cos(math.pi * k / (nv - 1)) for k in range(nv)]
    rings = []
    for x in xs:
        le, te, t, z = LE(x), TE(x), tmax(x), zc(x)
        top = [Vector((x, le + (te - le) * v, z + max(0.003, t * airfoil(v)) / 2)) for v in vs]
        bot = [Vector((x, le + (te - le) * v, z - max(0.003, t * airfoil(v)) / 2)) for v in vs]
        rings.append(top + bot[-2:0:-1])
    return loft_bm(rings)


wing = wing_bm(wx, W_LE, W_TE, W_T, W_Z)
WING_L = add_mesh("wing_left", wing.copy(), L_HULL, sharp=35)
add_mesh("wing_right", mirrored(wing), L_HULL_ALT, sharp=35)       # off another ship
wing.free()


def bvh_of(ob):
    bm = bmesh.new()
    bm.from_mesh(ob.data)
    t = BVHTree.FromBMesh(bm)
    bm.free()
    return t


def fin_bm(root, height, le, te, t, cant_deg, side, down=False, n=8):
    us = [height * k / (n - 1) for k in range(n)]
    bm = wing_bm(us, lambda u: le[0] + (le[1] - le[0]) * u / height, lambda u: te[0] + (te[1] - te[0]) * u / height,
                 lambda u: t[0] + (t[1] - t[0]) * u / height, lambda u: 0.0, nv=16)
    c = math.radians(cant_deg) * side
    span = Vector((math.sin(c), 0, -math.cos(c) if down else math.cos(c)))
    across = Vector((math.cos(c), 0, math.sin(c) if down else -math.sin(c)))
    M = Matrix(((span.x, 0, across.x, root[0]), (span.y, 1, across.y, 0), (span.z, 0, across.z, root[2]),
                (0, 0, 0, 1)))
    bm_xform(bm, M)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    return bm


TAIL = dict(height=1.45, le=(2.15, 3.30), te=(3.95, 3.86), t=(0.085, 0.035))
TAILS = {}
for side, lk, nm in ((1, L_HULL, "tail_left"), (-1, L_HULL_ALT, "tail_right")):
    root = (0.55 * side, 0, fus_top_z(0.55, 3.0) - 0.05)
    TAILS[side] = add_mesh(nm, fin_bm(root, TAIL["height"], TAIL["le"], TAIL["te"], TAIL["t"], 20, side), lk, sharp=35)
    tip = Vector(root) + Vector((math.sin(math.radians(20) * side), 0, math.cos(math.radians(20)))) * 1.43
    add_mesh(nm + "_light", bm_box(tip + Vector((0, 3.62, 0.0)), (0.035, 0.07, 0.035), 0.008), None, mat=MAT_WHITE)
    vroot = (0.42 * side, 0, ZC - 0.33)
    add_mesh("ventral_" + nm.split("_")[1], fin_bm(vroot, 0.42, (3.0, 3.42), (3.75, 3.70), (0.05, 0.02), 32, side,
                                                     down=True, n=5), L_HULL, sharp=35)

# ------------------------------------------------------------------ intakes
log("intakes")


def rrect(cx, cz, hx, hz, r, k=4, yfn=None, y=0.0):
    pts = []
    for ox, oz, a0 in ((hx - r, hz - r, 0), (-(hx - r), hz - r, 90), (-(hx - r), -(hz - r), 180), (hx - r, -(hz - r), 270)):
        for i in range(k + 1):
            a = math.radians(a0 + 90 * i / k)
            x, z = cx + ox + r * math.cos(a), cz + oz + r * math.sin(a)
            pts.append(Vector((x, yfn(x, z) if yfn else y, z)))
    return pts


def intake(side):
    cx, cz, hx, hz = 0.80 * side, ZC - 0.30, 0.26, 0.27
    ym, rake = -1.55, 0.22

    def raked(base):
        return lambda x, z: base + rake * (1 - (z - (cz - hz)) / (2 * hz))
    rings = [rrect(cx, cz, hx * s, hz * s, 0.07 * s, yfn=raked(ym + dy)) for dy, s in
             ((0.70, 0.78), (0.06, 0.80), (0.0, 0.88), (0.015, 1.0))]
    rings += [rrect(cx, cz, hx * s, hz * s, 0.07 * s, y=ym + dy) for dy, s in
              ((0.45, 1.0), (1.2, 0.98), (2.0, 0.9), (2.6, 0.72))]
    add_mesh("intake_" + ("left" if side > 0 else "right"), loft_bm(rings), L_HULL, sharp=40)
    lip = rrect(cx, cz, hx * 0.95, hz * 0.95, 0.07, yfn=raked(ym + 0.012))
    add_mesh("intake_lip_" + ("left" if side > 0 else "right"), pipe_bm(lip + [lip[0]], 0.022, 8), L_HAZARD, sharp=60)
    add_mesh("intake_fan_" + ("left" if side > 0 else "right"),
             bm_join([bm_cyl((cx, ym + 0.80, cz), (cx, ym + 0.62, cz), 0.07, 0.05, segs=14)] +
                     [bm_box((cx, ym + 0.70, cz), (0.02, 0.012, 0.36), 0.0,
                             rot=Matrix.Rotation(math.radians(a), 3, 'Y') @ Matrix.Rotation(math.radians(20), 3, 'Z'))
                      for a in range(0, 180, 30)]), L_DARK)


intake(1)
intake(-1)

# ------------------------------------------------------------------ engines
log("engines")


def nozzle(side, lk):
    cx, cz, segs = 0.40 * side, ZC - 0.03, 24

    def ring(y, r, serr=0.0, facet=0.0):
        return [Vector((cx + r * (1 + (facet if k % 2 else -facet)) * math.cos(2 * math.pi * k / segs),
                        y - (serr if k % 2 else 0.0),
                        cz + r * (1 + (facet if k % 2 else -facet)) * math.sin(2 * math.pi * k / segs))) for k in range(segs)]
    rings = [ring(3.95, 0.25), ring(4.18, 0.285), ring(4.47, 0.315, 0.06), ring(4.46, 0.335, 0.06, 0.01),
             ring(4.15, 0.385, 0.0, 0.006), ring(3.92, 0.405), ring(3.86, 0.41), ring(3.30, 0.41)]
    name = "nozzle_" + ("left" if side > 0 else "right")
    add_mesh(name, loft_bm(rings), lk, sharp=40)
    add_mesh(name + "_glow", bm_cyl((cx, 3.955, cz), (cx, 3.965, cz), 0.245, segs=24), None, mat=MAT_GLOW)
    add_mesh(name + "_ring", bm_cyl((cx, 3.97, cz), (cx, 4.05, cz), 0.16, 0.15, segs=20), L_DARK)


nozzle(1, L_NOZ_A)
nozzle(-1, L_NOZ_B)
add_mesh("tail_stinger", bm_box((0, 4.02, ZC + 0.16), (0.18, 0.75, 0.13), 0.04, 3), L_HULL)

# ------------------------------------------------------------------ landing gear
log("gear")


def gear(name, piv, knee, foot, pad_r):
    g = empty(name, piv, ROOT)
    piv, knee, foot = Vector(piv), Vector(knee), Vector(foot)
    axis = (knee - piv).normalized()
    side = axis.cross(Vector((0, 1, 0))).normalized()
    add_mesh(name + "_strut", bm_join([bm_cyl(piv + Vector((0, 0, 0.05)), knee, 0.085, segs=16),
                                       bm_cyl(knee - axis * 0.08, knee + axis * 0.02, 0.1, 0.1, segs=16),
                                       bm_box(piv, (0.22, 0.22, 0.14), 0.025)]), L_METAL, parent=g)
    add_mesh(name + "_piston", bm_cyl(knee, foot + Vector((0, 0, 0.11)), 0.058, segs=16), L_CHROME, parent=g)
    add_mesh(name + "_link", bm_join([pipe_bm([knee - axis * 0.06 + Vector((0, -0.09, 0)),
                                               knee + (foot - knee) * 0.45 + Vector((0, -0.16, 0)),
                                               foot + Vector((0, -0.06, 0.16))], 0.022, 6)]), L_DARK, parent=g)
    add_mesh(name + "_pad", bm_join([bm_cyl((foot.x, foot.y, 0.0), (foot.x, foot.y, 0.06), pad_r, pad_r * 0.9, segs=24),
                                     bm_sphere(foot + Vector((0, 0, 0.1)), 0.07),
                                     bm_box((foot.x, foot.y, 0.075), (pad_r * 1.5, 0.05, 0.05), 0.01)]),
             L_DARK, parent=g)
    add_mesh(name + "_foot", bm_cyl((foot.x, foot.y, 0.0), (foot.x, foot.y, 0.014), pad_r * 1.02, segs=24), L_RUBBER,
             parent=g)
    mid = piv + (knee - piv) * 0.5
    add_mesh(name + "_hose", pipe_bm([mid + side * 0.1, knee + side * 0.11 + Vector((0, 0, 0.02)),
                                      foot + side * 0.08 + Vector((0, 0, 0.22))], 0.014, 6, smooth_n=5),
             L_RUBBER, parent=g)
    return g


gear("gear_nose", (0, -3.35, ZC - 0.45), (0, -3.35, 0.55), (0, -3.35, 0.06), 0.17)
gear("gear_left", (1.15, 1.05, ZC - 0.10), (1.36, 1.13, 0.55), (1.42, 1.15, 0.06), 0.22)
gear("gear_right", (-1.15, 1.05, ZC - 0.10), (-1.36, 1.13, 0.55), (-1.42, 1.15, 0.06), 0.22)

# ------------------------------------------------------------------ scrap: patches, pipes, bolt-ons
log("greebles")


def patch(name, guess, size, angle, lk, res=6, lift=0.004, thick=0.005, bolts=True, tree=None):
    tree = tree or HULL

    def on_hull(p, lift=0.0):
        loc, nrm, _, _ = tree.find_nearest(Vector(p))
        return loc + nrm * lift, nrm
    loc, nrm = on_hull(guess)
    up = Vector((0, 1, 0))
    u = (up - nrm * up.dot(nrm)).normalized()
    v = nrm.cross(u)
    a = math.radians(angle)
    u, v = u * math.cos(a) + v * math.sin(a), v * math.cos(a) - u * math.sin(a)
    bot, top = [], []
    for i in range(res + 1):
        rb, rt = [], []
        for j in range(res + 1):
            p, n = on_hull(loc + u * size[0] * (i / res - 0.5) + v * size[1] * (j / res - 0.5))
            rb.append(p + n * lift)
            rt.append(p + n * (lift + thick))
        bot.append(rb)
        top.append(rt)
    bm = bmesh.new()
    VB = [[bm.verts.new(p) for p in r] for r in bot]
    VT = [[bm.verts.new(p) for p in r] for r in top]
    for i in range(res):
        for j in range(res):
            bm.faces.new((VT[i][j], VT[i + 1][j], VT[i + 1][j + 1], VT[i][j + 1]))
            bm.faces.new((VB[i][j], VB[i][j + 1], VB[i + 1][j + 1], VB[i + 1][j]))
    ring = [(i, 0) for i in range(res)] + [(res, j) for j in range(res)] + \
           [(i, res) for i in range(res, 0, -1)] + [(0, j) for j in range(res, 0, -1)]
    for k in range(len(ring)):
        (i0, j0), (i1, j1) = ring[k], ring[(k + 1) % len(ring)]
        bm.faces.new((VB[i0][j0], VB[i1][j1], VT[i1][j1], VT[i0][j0]))
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    parts = [bm]
    if bolts:
        for (i, j) in ((0, 0), (res, 0), (res, res), (0, res)):
            c = Vector(top[i][j])
            inward = (loc - c)
            inward = inward - nrm * inward.dot(nrm)
            c = c + inward.normalized() * 0.03
            p, n = on_hull(c)
            base = p + n * (lift + thick)
            parts.append(bm_cyl(base, base + n * 0.012, 0.014, segs=6))
    add_mesh(name, bm_join(parts), lk, sharp=50)


patch("patch_nose", hull_pt(-4.0, 70), (0.42, 0.30), 8, L_PRIMER)
patch("patch_spine", hull_pt(0.3, 0), (0.60, 0.42), -4, L_METAL)
patch("patch_rear_r", hull_pt(2.3, -82), (0.62, 0.34), 12, L_HULL_ALT)
patch("patch_mid_l", hull_pt(0.9, 118), (0.50, 0.30), -10, L_PATCH_W)
patch("patch_cockpit_r", hull_pt(-2.75, -62), (0.34, 0.24), 20, L_PRIMER)
patch("patch_belly", hull_pt(-0.6, 180), (0.72, 0.46), 5, L_METAL)
patch("patch_tail", hull_pt(3.15, 25), (0.40, 0.28), -15, L_PRIMER)
patch("patch_nose_r", hull_pt(-4.9, -40), (0.24, 0.18), 30, L_PATCH_W)
WING_T = bvh_of(WING_L)
patch("patch_wing_a", (2.3, 1.55, W_Z(2.3) + 0.06), (0.62, 0.46), 10, L_PRIMER, tree=WING_T)
patch("patch_wing_b", (3.25, 2.25, W_Z(3.25) + 0.05), (0.34, 0.28), -6, L_METAL, tree=WING_T)
TAIL_T = {s: bvh_of(o) for s, o in TAILS.items()}


def tail_frame(side, u):
    c = math.radians(20) * side
    span = Vector((math.sin(c), 0, math.cos(c)))
    across = Vector((math.cos(c), 0, -math.sin(c))) * side
    root = Vector((0.55 * side, 0, fus_top_z(0.55, 3.0) - 0.05))
    return root + span * u, span, across


p, span, across = tail_frame(1, 0.32)
patch("patch_tail_l", p + Vector((0, 3.35, 0)) + across * 0.1, (0.36, 0.24), 4, L_PRIMER, tree=TAIL_T[1])


def stencil(name, text, tree, center, xdir, updir, size, lk=L_STENCIL, lift=0.0015):
    cu = bpy.data.curves.new(name + "_crv", 'FONT')
    cu.body = text
    cu.size = size
    cu.align_x = 'CENTER'
    cu.align_y = 'CENTER'
    tob = bpy.data.objects.new(name + "_tmp", cu)
    scene.collection.objects.link(tob)
    dg = bpy.context.evaluated_depsgraph_get()
    tme = bpy.data.meshes.new_from_object(tob.evaluated_get(dg))
    bpy.data.objects.remove(tob, do_unlink=True)
    bpy.data.curves.remove(cu)
    bm = bmesh.new()
    bm.from_mesh(tme)
    bpy.data.meshes.remove(tme)
    xdir, updir = Vector(xdir).normalized(), Vector(updir).normalized()
    out = xdir.cross(updir)
    for v in bm.verts:
        loc, nrm, _, _ = tree.find_nearest(Vector(center) + xdir * v.co.x + updir * v.co.y)
        v.co = loc + nrm * lift
    for f in bm.faces:
        f.normal_update()
        if f.normal.dot(out) < 0:
            f.normal_flip()
    add_mesh(name, bm, lk, sharp=80)


for side in (1, -1):
    p, span, across = tail_frame(side, 0.78)
    stencil("number_tail_" + ("left" if side > 0 else "right"), "37", TAIL_T[side],
            p + Vector((0, 3.22, 0)) + across * 0.1, (0, side, 0), span, 0.34)


def surface_box(name, guess, size, lk, sink=0.01, bevel=0.015, mat=None, along=0.0):
    loc, n = on_hull(guess)
    up = Vector((0, 1, 0))
    u = (up - n * up.dot(n)).normalized()
    v = n.cross(u)
    a = math.radians(along)
    u, v = u * math.cos(a) + v * math.sin(a), v * math.cos(a) - u * math.sin(a)
    R = Matrix((v, u, n)).transposed()       # local x->v, y->u (along the hull), z->normal
    bm = bm_box(Vector(), (size[1], size[0], size[2]), bevel, 2)
    M = Matrix.Translation(loc + n * (size[2] / 2 - sink)) @ R.to_4x4()
    add_mesh(name, bm_xform(bm, M), lk, mat=mat)
    return loc, n, u, v


# nose sensor pod, taped on
loc, n, u, v = surface_box("sensor_pod", hull_pt(-4.55, -78), (0.30, 0.13, 0.11), L_HULL_ALT)
lens = loc + n * 0.06 - u * 0.155
add_mesh("sensor_lens", bm_cyl(lens + u * 0.01, lens - u * 0.012, 0.03, segs=14), None, mat=MAT_RED)
surface_box("sensor_tape", hull_pt(-4.50, -78), (0.05, 0.16, 0.125), L_TAPE, bevel=0.004)
surface_box("sensor_tape2", hull_pt(-4.62, -78), (0.05, 0.16, 0.125), L_TAPE, bevel=0.004)
# RCS blocks on the nose
for side in (1, -1):
    loc, n, u, v = surface_box("rcs_nose_" + ("left" if side > 0 else "right"), hull_pt(-3.95, 92 * side),
                               (0.20, 0.12, 0.07), L_DARK)
    for k in (-1, 1):
        c = loc + n * 0.06 + u * 0.05 * k
        add_mesh("rcs_nozzle_%s_%d" % ("l" if side > 0 else "r", k),
                 bm_cyl(c, c + n * 0.05, 0.018, 0.028, segs=10), L_DARK)
# spine scoop and antennas
rz = SP_Z - 0.075
add_mesh("spine_guts_pipes", bm_join([pipe_bm([(x, SP_Y0 - 0.06, rz + dz), (x + 0.02, (SP_Y0 + SP_Y1) / 2, rz + dz + 0.015),
                                               (x, SP_Y1 + 0.06, rz + dz)], r, 8, smooth_n=4)
                                      for x, dz, r in ((-0.13, 0.0, 0.03), (0.0, -0.02, 0.022), (0.12, 0.01, 0.026))]),
         L_METAL)
add_mesh("spine_guts_box", bm_box((0.05, 1.12, rz - 0.005), (0.16, 0.14, 0.08), 0.01), L_DARK)
add_mesh("spine_guts_wires", pipe_bm([(-0.18, SP_Y0 - 0.06, rz + 0.02), (-0.06, 0.95, rz + 0.05), (0.08, 1.15, rz + 0.045),
                                      (0.17, SP_Y1 + 0.06, rz + 0.01)], 0.008, 6, smooth_n=5), L_RUBBER)
loc, n, u, v = surface_box("spine_scoop", hull_pt(2.05, 0), (0.55, 0.28, 0.15), L_HULL)
add_mesh("spine_scoop_mouth", bm_box(loc + n * 0.08 - u * 0.27, (0.22, 0.02, 0.09), 0.005), L_DARK)
base, n = on_hull(hull_pt(-0.55, 0))
add_mesh("antenna_whip", pipe_bm([base, base + Vector((0, 0.05, 0.35)), base + Vector((0, 0.28, 0.62))], 0.006, 6,
                                 smooth_n=6), L_DARK)
add_mesh("antenna_base", bm_cyl(base - n * 0.01, base + n * 0.035, 0.03, 0.022, segs=10), L_DARK)
add_mesh("antenna_blade", fin_bm((0, 0, fus_top_z(0, -0.75) * 0 + ZC - 0.47), 0.17, (-0.95, -0.70), (-0.55, -0.62),
                                 (0.02, 0.01), 0, 1, down=True, n=4), L_DARK)
# conduit along the left flank, clamped
guide = [hull_pt(y, 74) for y in (-0.7, -1.6, -2.5, -3.3, -3.9)]
path = []
for g in guide:
    p, n = on_hull(g)
    path.append(p + n * 0.035)
add_mesh("conduit", pipe_bm(path, 0.022, 10, smooth_n=6), L_METAL)
for y in (-1.1, -2.0, -2.9, -3.6):
    p, n = on_hull(hull_pt(y, 74))
    add_mesh("clamp_%d" % int(-y * 10), bm_box(p + n * 0.03, (0.07, 0.035, 0.07), 0.008,
                                                rot=Vector((0, 0, 1)).rotation_difference(n).to_matrix()), L_DARK)
# cable bundle over the spine
for k, ang in enumerate((-9, -4)):
    pts = []
    for y in (-0.7, 0.2, 1.2, 2.1, 2.9):
        p, n = on_hull(hull_pt(y, ang + 1.5 * math.sin(y * 3 + k)))
        pts.append(p + n * 0.016)
    add_mesh("cable_%d" % k, pipe_bm(pts, 0.011, 6, smooth_n=6), L_RUBBER)
# pitot
nose_tip = Vector((0, FY[0], ZC + FF["c"](FY[0])))
add_mesh("pitot", bm_join([bm_cyl(nose_tip + Vector((0, 0.08, 0)), nose_tip + Vector((0, -0.55, 0)), 0.012, segs=8),
                           bm_cyl(nose_tip + Vector((0, 0.10, 0)), nose_tip + Vector((0, -0.12, 0)), 0.04, 0.014,
                                  segs=12)]), L_METAL)
# wingtip pods with nav lights; a strapped fuel can under the left wing
for side in (1, -1):
    tx = 4.02 * side
    tz = W_Z(4.0)
    add_mesh("tip_pod_" + ("left" if side > 0 else "right"),
             bm_join([bm_cyl((tx, 1.55, tz), (tx, 3.05, tz), 0.065, segs=14),
                      bm_cyl((tx, 1.55, tz), (tx, 1.25, tz), 0.065, 0.02, segs=14)]),
             L_HULL if side > 0 else L_METAL)
    add_mesh("nav_" + ("left" if side > 0 else "right"), bm_sphere((tx + 0.05 * side, 1.62, tz), 0.03),
             None, mat=MAT_RED if side > 0 else MAT_GREEN)
can_x, can_z = 2.05, W_Z(2.05) - 0.40
add_mesh("fuel_can", bm_join([bm_cyl((can_x, -0.1, can_z), (can_x, 1.5, can_z), 0.2, segs=20),
                              bm_sphere((can_x, -0.1, can_z), 0.2, (1, 1.4, 1), 20, 12),
                              bm_sphere((can_x, 1.5, can_z), 0.2, (1, 1.1, 1), 20, 12)]), L_HULL_ALT)
add_mesh("fuel_can_straps", bm_join([bm_cyl((can_x, y, can_z), (can_x, y + 0.06, can_z), 0.208, segs=20)
                                     for y in (0.2, 1.1)]), L_DARK)
add_mesh("fuel_can_pylon", bm_box((can_x, 0.65, can_z + 0.27), (0.07, 0.95, 0.22), 0.02), L_METAL)

# ------------------------------------------------------------------ markers for the app
empty("fv_seat", (0, -1.32, ZC + 0.55), ROOT, 0.1)          # pilot's eye
empty("fv_board", (0.95, -1.9, ZC + 0.2), ROOT, 0.1)        # where the pilot climbs in and out
empty("fv_exit", (1.9, -1.9, 0.0), ROOT, 0.1)               # where the pilot stands after getting out
empty("fv_com", (0, 0.2, ZC), ROOT, 0.1)                    # centre of mass
empty("fv_engine_left", (0.40, 4.5, ZC - 0.03), ROOT, 0.1)
empty("fv_engine_right", (-0.40, 4.5, ZC - 0.03), ROOT, 0.1)
empty("fv_pad_nose", (0, -3.35, 0), ROOT, 0.1)               # landing pads' contact points
empty("fv_pad_left", (1.42, 1.15, 0), ROOT, 0.1)
empty("fv_pad_right", (-1.42, 1.15, 0), ROOT, 0.1)

tris = sum(len(o.data.loop_triangles) if o.data.loop_triangles else 0 for o in scene.objects if o.type == 'MESH')
for o in scene.objects:
    if o.type == 'MESH':
        o.data.calc_loop_triangles()
tris = sum(len(o.data.loop_triangles) for o in scene.objects if o.type == 'MESH')
log("built: %d mesh objects, %d triangles, %d baked parts" % (
    sum(1 for o in scene.objects if o.type == 'MESH'), tris, len(PARTS)))


# ------------------------------------------------------------------ preview
def setup_cycles(samples):
    scene.render.engine = 'CYCLES'
    prefs = bpy.context.preferences.addons['cycles'].preferences
    prefs.compute_device_type = 'OPTIX'
    prefs.get_devices()
    for d in prefs.devices:
        d.use = d.type == 'OPTIX'
    scene.cycles.device = 'GPU'
    scene.cycles.samples = samples
    scene.cycles.use_denoising = True
    try:
        scene.cycles.denoiser = 'OPTIX'
    except TypeError:
        pass
    scene.cycles.max_bounces = 8


def preview(views):
    setup_cycles(SAMPLES)
    scene.render.resolution_x = RES
    scene.render.resolution_y = RES * 9 // 16
    scene.render.image_settings.file_format = 'PNG'
    scene.view_settings.exposure = float(opt("--exposure", -1.4))
    w = bpy.data.worlds.new("sky")
    scene.world = w
    w.use_nodes = True
    nt = w.node_tree
    bg = nt.nodes.get('Background')
    sky = nt.nodes.new('ShaderNodeTexSky')
    for t in ('NISHITA', 'MULTIPLE_SCATTERING', 'SINGLE_SCATTERING', 'HOSEK_WILKIE'):
        try:
            sky.sky_type = t
            break
        except TypeError:
            continue
    for k, v in (("sun_elevation", math.radians(38)), ("sun_rotation", math.radians(200))):
        try:
            setattr(sky, k, v)
        except AttributeError:
            pass
    nt.links.new(sky.outputs['Color'], bg.inputs['Color'])
    bg.inputs['Strength'].default_value = 0.25
    gm = mat_plain("M_Ground", srgb('77736b'), rough=0.85)
    gb = bmesh.new()
    bmesh.ops.create_grid(gb, x_segments=1, y_segments=1, size=60)
    gme = bpy.data.meshes.new("ground")
    gb.to_mesh(gme)
    gb.free()
    gme.materials.append(gm)
    scene.collection.objects.link(bpy.data.objects.new("ground", gme))
    man = bm_join([bm_cyl((4.9, -0.4, 0.0), (4.9, -0.4, 1.45), 0.17, segs=16), bm_sphere((4.9, -0.4, 1.62), 0.12)])
    mme = bpy.data.meshes.new("man")
    man.to_mesh(mme)
    man.free()
    mme.materials.append(mat_plain("M_Man", srgb('9a8f80'), rough=0.6))
    scene.collection.objects.link(bpy.data.objects.new("man", mme))
    if OPEN:
        HINGE.rotation_euler = (math.radians(-OPEN), 0, 0)
    cams = {
        'hero': ((8.2, -9.6, 3.2), (0.0, -0.6, 1.3), 38, 0),
        'side': ((18.0, -0.4, 1.6), (0.0, -0.4, 1.6), 0, 11.8),
        'top': ((0.0, -0.4, 24.0), (0.0, -0.4, 1.4), 0, 11.8),
        'rear': ((-7.8, 10.2, 3.6), (0.0, 0.6, 1.4), 38, 0),
        'cockpit': ((1.6, -3.4, 3.4), (0.0, -2.0, 1.75), 32, 0),
        'below': ((6.5, -7.5, 0.35), (0.0, -0.4, 1.2), 30, 0),
        'front': ((0.0, -18.0, 1.6), (0.0, 0.0, 1.6), 0, 9.0),
        'eye': ((0.0, -1.32, ZC + 0.55), (0.0, -6.0, ZC + 0.35), 75, 0),
    }
    files = []
    for name in views:
        loc, tgt, lens, ortho = cams[name]
        cd = bpy.data.cameras.new(name)
        if ortho:
            cd.type = 'ORTHO'
            cd.ortho_scale = ortho
        else:
            cd.lens_unit = 'FOV'
            cd.angle = math.radians(lens)
        cd.clip_start = 0.02
        cam = bpy.data.objects.new(name, cd)
        scene.collection.objects.link(cam)
        cam.location = loc
        d = Vector(tgt) - Vector(loc)
        cam.rotation_euler = d.to_track_quat('-Z', 'Y').to_euler()
        scene.camera = cam
        f = os.path.join(OUT, "view_%s.png" % name)
        scene.render.filepath = f
        bpy.ops.render.render(write_still=True)
        files.append(f)
        log("rendered", name)
    sheet(files, os.path.join(OUT, "sheet.png"))


def sheet(files, path, cols=2):
    ims = []
    for f in files:
        im = bpy.data.images.load(f)
        a = np.array(im.pixels[:], dtype=np.float32).reshape(im.size[1], im.size[0], 4)
        ims.append(a)
        bpy.data.images.remove(im)
    h, w = ims[0].shape[:2]
    rows = (len(ims) + cols - 1) // cols
    out = np.ones((rows * h, cols * w, 4), dtype=np.float32)
    for i, a in enumerate(ims):
        r, c = i // cols, i % cols
        out[(rows - 1 - r) * h:(rows - r) * h, c * w:(c + 1) * w] = a
    img = bpy.data.images.new("sheet", cols * w, rows * h, alpha=True)
    img.pixels.foreach_set(out.ravel())
    img.filepath_raw = path
    img.file_format = 'PNG'
    img.save()
    log("sheet", path)


# ------------------------------------------------------------------ bake and export
def triangulate(objs):
    """Bake and export on the same triangles, so the exported tangents are the ones the normals were baked in."""
    for o in objs:
        bm = bmesh.new()
        bm.from_mesh(o.data)
        bmesh.ops.triangulate(bm, faces=bm.faces[:], quad_method='BEAUTY', ngon_method='BEAUTY')
        bm.to_mesh(o.data)
        bm.free()


def unwrap(objs):
    bpy.ops.object.select_all(action='DESELECT')
    for o in objs:
        o.select_set(True)
    bpy.context.view_layer.objects.active = objs[0]
    bpy.ops.object.mode_set(mode='EDIT')
    bpy.ops.mesh.select_all(action='SELECT')
    scene.tool_settings.use_uv_select_sync = True
    bpy.ops.uv.smart_project(angle_limit=math.radians(52), island_margin=0.0, area_weight=0.0,
                             correct_aspect=True, scale_to_bounds=False)
    try:
        bpy.ops.uv.average_islands_scale()
    except RuntimeError as e:
        log("average_islands_scale skipped:", e)
    bpy.ops.uv.pack_islands(rotate=True, margin=0.002)
    bpy.ops.object.mode_set(mode='OBJECT')
    log("unwrapped", len(objs), "parts")


def bake_all(tex):
    others = [o for o in scene.objects if o.type == 'MESH' and o not in PARTS]
    for o in others:                      # glass and lamps must not shade the grime
        o.hide_render = True
    setup_cycles(int(opt("--bake-samples", 24)))
    s = mat_sockets[MAT_PROC.name]
    nt = MAT_PROC.node_tree
    img_node = nt.nodes.new('ShaderNodeTexImage')
    nt.nodes.active = img_node
    emit = nt.nodes.new('ShaderNodeEmission')
    bpy.ops.object.select_all(action='DESELECT')
    for o in PARTS:
        o.select_set(True)
    bpy.context.view_layer.objects.active = PARTS[0]
    imgs = {}
    for key, noncolor in (("base", False), ("rough", True), ("metal", True), ("normal", True)):
        im = bpy.data.images.new("ship_" + key, tex, tex, alpha=False)
        im.colorspace_settings.name = 'Non-Color' if noncolor else 'sRGB'
        img_node.image = im
        if key == "normal":
            nt.links.new(s['bsdf'].outputs['BSDF'], s['out'].inputs['Surface'])
            bpy.ops.object.bake(type='NORMAL', normal_space='TANGENT', margin=8, use_clear=True)
        else:
            nt.links.new(s[key], emit.inputs['Color'])
            nt.links.new(emit.outputs['Emission'], s['out'].inputs['Surface'])
            bpy.ops.object.bake(type='EMIT', margin=8, use_clear=True)
        imgs[key] = im
        log("baked", key)
    nt.links.new(s['bsdf'].outputs['BSDF'], s['out'].inputs['Surface'])
    for o in others:
        o.hide_render = False
    return imgs


def save_image(im, path, fmt, quality=92):
    im.filepath_raw = path
    im.file_format = fmt
    try:
        im.save(filepath=path, quality=quality)
    except TypeError:
        im.save()
    out = bpy.data.images.load(path)
    out.colorspace_settings.name = im.colorspace_settings.name
    return out


def textures(imgs, tex):
    d = os.path.join(OUT, "tex")
    os.makedirs(d, exist_ok=True)
    r = np.array(imgs["rough"].pixels[:], dtype=np.float32).reshape(-1, 4)
    m = np.array(imgs["metal"].pixels[:], dtype=np.float32).reshape(-1, 4)
    orm = np.ones_like(r)
    orm[:, 1] = r[:, 0]
    orm[:, 2] = m[:, 0]
    oi = bpy.data.images.new("ship_orm", tex, tex, alpha=False)
    oi.colorspace_settings.name = 'Non-Color'
    oi.pixels.foreach_set(orm.ravel())
    fmt = opt("--format", "JPEG")
    ext = ".jpg" if fmt == "JPEG" else ".png"
    return {"base": save_image(imgs["base"], os.path.join(d, "ship_basecolor" + ext), fmt, 90),
            "orm": save_image(oi, os.path.join(d, "ship_orm" + ext), fmt, 92),
            "normal": save_image(imgs["normal"], os.path.join(d, "ship_normal" + ext), fmt, 95)}


def hull_material(t):
    m = bpy.data.materials.new("M_Hull")
    m.use_nodes = True
    nt = m.node_tree
    bs = nt.nodes.get('Principled BSDF')
    tb = nt.nodes.new('ShaderNodeTexImage')
    tb.image = t["base"]
    nt.links.new(tb.outputs['Color'], bs.inputs['Base Color'])
    to = nt.nodes.new('ShaderNodeTexImage')
    to.image = t["orm"]
    sp = nt.nodes.new('ShaderNodeSeparateColor')
    nt.links.new(to.outputs['Color'], sp.inputs['Color'])
    nt.links.new(sp.outputs['Green'], bs.inputs['Roughness'])
    nt.links.new(sp.outputs['Blue'], bs.inputs['Metallic'])
    tn = nt.nodes.new('ShaderNodeTexImage')
    tn.image = t["normal"]
    nm = nt.nodes.new('ShaderNodeNormalMap')
    nt.links.new(tn.outputs['Color'], nm.inputs['Color'])
    nt.links.new(nm.outputs['Normal'], bs.inputs['Normal'])
    return m


def export_glb(path):
    def under_root(o):
        while o is not None:
            if o == ROOT:
                return True
            o = o.parent
        return False
    bpy.ops.object.select_all(action='DESELECT')
    for o in scene.objects:
        if under_root(o):
            o.select_set(True)
    kw = dict(filepath=path, export_format='GLB', use_selection=True, export_yup=True, export_apply=True,
              export_texcoords=True, export_normals=True, export_tangents=True, export_materials='EXPORT',
              export_image_format='AUTO', export_cameras=False, export_lights=False, export_extras=True,
              export_animations=False, export_attributes=False)
    valid = set(bpy.ops.export_scene.gltf.get_rna_type().properties.keys())
    bpy.ops.export_scene.gltf(**{k: v for k, v in kw.items() if k in valid})
    hide_nodes(path, "_glow")
    log("exported", path, "%.1f MB" % (os.path.getsize(path) / 1e6))


def hide_nodes(path, suffix):
    """Marks the nodes named ...`suffix` hidden (KHR_node_visibility), which the exporter can't: the engines'
    glow is off until a pilot starts them."""
    import json
    import struct
    data = open(path, 'rb').read()
    n = struct.unpack_from('<I', data, 12)[0]
    gltf = json.loads(data[20:20 + n])
    rest = data[20 + n:]
    for node in gltf["nodes"]:
        if node.get("name", "").endswith(suffix):
            node.setdefault("extensions", {})["KHR_node_visibility"] = {"visible": False}
    used = gltf.setdefault("extensionsUsed", [])
    if "KHR_node_visibility" not in used:
        used.append("KHR_node_visibility")
    js = json.dumps(gltf, separators=(',', ':')).encode()
    js += b' ' * (-len(js) % 4)
    out = struct.pack('<III', 0x46546C67, 2, 12 + 8 + len(js) + len(rest)) + struct.pack('<II', len(js), 0x4E4F534A) + js + rest
    open(path, 'wb').write(out)


if BAKE:
    triangulate(PARTS)
    unwrap(PARTS)
    baked = bake_all(TEX)
    hull = hull_material(textures(baked, TEX))
    for o in PARTS:
        o.data.materials[0] = hull
        for name in ("paint", "prm", "prm2", "prm3"):
            a = o.data.attributes.get(name)
            if a is not None:
                o.data.attributes.remove(a)
    if EXPORT:
        export_glb(os.path.join(OUT, "scrappy_fighter.glb"))

if PREVIEW:
    preview(PREVIEW.split(",") if isinstance(PREVIEW, str) else ['hero', 'side', 'top', 'rear'])

log("done")
