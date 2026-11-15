"""Trees from BlenderKit for the planet's plant kit, made on this machine for this machine.

BlenderKit's royalty-free models may go into a game only packed so that no one can open them or take
them out (its terms, 5.8), and even its CC0 ones are downloaded with an account's key: none of this
ships with the app or is fetched by it. This script downloads the trees listed below with the user's
own key, turns each .blend into a glTF the renderer plants, and lists them in the kit's
kit.local.json, which the app's own download of the kit neither writes nor removes. Their plants
stand beside the kit's of the same role (fv_host_backdrop.cpp).

    python scripts/blender/blenderkit_trees.py                    every tree below, those not made yet
    python scripts/blender/blenderkit_trees.py --only black_alder --again
    python scripts/blender/blenderkit_trees.py --list             the free trees BlenderKit has, with ids

    --kit assets/backdrop     the kit folder (the app's download); the trees go in its blenderkit/
    --again                   make a tree again from its .blend (downloaded once)

The key: BLENDERKIT_API_KEY, or the first line of ~/.blenderkit_api_key. It is sent to BlenderKit only.
Blender: BLENDER_BIN, else F:/Blender/blender.exe. A downloaded .blend is opened with its scripts off.

What a .blend needs before the renderer can take it, done in Blender (this file, run with --convert):

- What the tree is: the scene's visible meshes, less those that are only the source of others'
  copies (a needle clump a geometry-nodes modifier or a particle system scatters). The copies are
  made real, and everything joined into one mesh, a variant of the plant. Where the copies would
  take it past `Tree.most` triangles (a pine's needles: 3.1 million), only a share of them is kept,
  the same every time, each grown so the crown stays about as full (by the root of what was left
  out, at most half again).
- It stands at the origin on its trunk's foot, +z up (+y in the glTF), and is scaled to the height
  the role's models have (`Tree.height`): the biome table grows a role by a multiple of its model's
  size (fv_world.cpp), so a tree of 16 m would come out at 38.
- Each material is made again as a plain one the glTF exporter takes: the colour map, the opacity
  map merged into its alpha (none, and no leaf, where it is solid everywhere: some authors give the
  bark one), the normal map (OpenGL's, as glTF's), a fixed roughness. The images are
  found by what they are called, through whatever nodes the author used (a node group, colour
  corrections, mixed shaders): BlenderKit's own glTF of a tree loses the opacity map. A colour
  correction or a tint by instance is lost with them.
- Its bark, all but the leaves, made coarser (Blender's Decimate, collapsing edges) where it is more
  than `BARK_SHARE` of `Tree.most`: a silver fir's is 1.5 million triangles, a birch's 1.4, and
  they keep their shape at a fifth of that. The leaves are left as they are.
- No vertex colours (one author's are wind weights, which a glTF reader multiplies the colour by),
  one UV map (or a corner attribute an author's nodes made them in), images at most 2048 pixels and
  as WebP.

Then the glTF's materials as the kit's are (src-tauri/src/backdrop_kit.rs): those with an alpha map
alpha-tested at a half and two-sided, their colour as `Leaf`'s; a leafy tree's leaves pass on as much
light as they reflect (KHR_materials_diffuse_transmission), a pine's needles nothing.
"""

import argparse
import json
import os
import shutil
import subprocess
import sys
import urllib.parse
import urllib.request
import uuid
from collections import namedtuple

AGENT = "FigureViewer-asset-tool/0.1"
API = "https://www.blenderkit.com/api/v1/"

# role: of the kit's (fv_world_plants.hpp kStandingRoles), or several with a space between, the one
# model listed for each; height: metres the model is scaled to;
# leaf: "leaves" or "needles"; most: triangles at the most, the copies an author scattered thinned to
# that and the bark (all but the leaves) made coarser to a third of it (`convert`); bark: where a
# material mixes several colour maps, a part of the name of the one to take (else the largest)
Tree = namedtuple("Tree", "slug base role height leaf most bark", defaults=(1_000_000, ""))
TREES = [
    Tree("southern_magnolia_a", "9bb2381c-ee77-4801-952c-a2decacfb6fb", "broadleaf", 5.0, "leaves"),
    Tree("southern_magnolia_b", "5cd40b80-c03d-4832-90e1-32dd7e783873", "broadleaf", 5.0, "leaves"),
    Tree("black_alder", "7f3605e0-5e27-4e36-a6cb-4d2fa094f37d", "broadleaf riverside", 5.5, "leaves"),
    Tree("peach", "62335341-334c-46ea-8de2-a54db3d7bd96", "broadleaf", 4.0, "leaves"),
    Tree("scots_pine", "440f7605-084d-4788-b3ea-08f0d808f121", "pine", 8.0, "needles", 1_700_000),
    Tree("stone_pine", "f72a7889-2966-4ad1-8a27-2f63d8afdf66", "pine", 7.0, "needles"),
    # silver firs for a wood, in three sizes: the small one among its saplings, the others its firs
    Tree("silver_fir_small", "8ae8231c-345d-4536-8d8c-3ba482c255a9", "sapling", 2.6, "needles"),
    Tree("silver_fir_medium", "ee21c41e-b1c8-4954-9bf3-ad0d5ee91f35", "tree", 8.0, "needles"),
    Tree("silver_fir_large", "e663c144-1999-4eed-a4fa-2187fa59ecb7", "tree", 10.0, "needles"),
    # by rivers and lakes (with the alder)
    Tree("small_willow", "1ca9ae0a-8e90-4975-aa65-c056092a8f8f", "riverside", 6.5, "leaves"),
    Tree("small_willow_b", "11f557c8-d1e5-453f-8154-943c0ea0bdf6", "riverside", 6.5, "leaves"),
    # more leafy trees
    Tree("beech", "caa82c72-91c1-402b-a23f-653a31fb8a60", "broadleaf", 6.0, "leaves"),
    Tree("silver_birch", "7dbc5c1a-23a3-45f0-b25c-f2c692431e7e", "broadleaf", 6.5, "leaves", bark="Material-400"),
    Tree("field_maple", "4c89fc98-7e5a-4362-9523-dadf6717a9bd", "broadleaf", 5.5, "leaves"),
]

# As the kit's (backdrop_kit.rs LEAVES, NEEDLES)
LEAF = {"leaves": {"colour": [1.0, 1.0, 1.0], "through": True}, "needles": {"colour": [0.8, 1.12, 1.0], "through": False}}
LARGEST = 2048
BARK_SHARE = 0.3
KIT = [""]  # the kit folder, once main has it
ROUGH_LEAF, ROUGH_BARK = 0.6, 0.85


# ---- this machine's side ---------------------------------------------------------------------------------


def key():
    k = os.environ.get("BLENDERKIT_API_KEY")
    if not k:
        path = os.path.expanduser("~/.blenderkit_api_key")
        if not os.path.exists(path):
            sys.exit("no BlenderKit key: set BLENDERKIT_API_KEY or put it in ~/.blenderkit_api_key")
        k = open(path, encoding="utf8").readline()
    return k.strip()


def blender():
    exe = os.environ.get("BLENDER_BIN") or "F:/Blender/blender.exe"
    if not os.path.exists(exe):
        sys.exit("no Blender at " + exe + ": set BLENDER_BIN")
    return exe


def get_json(url, auth=None):
    headers = {"User-Agent": AGENT}
    if auth:
        headers["Authorization"] = "Bearer " + auth
    with urllib.request.urlopen(urllib.request.Request(url, headers=headers), timeout=60) as r:
        return json.load(r)


def asset(base):
    found = get_json(API + "search/?" + urllib.parse.urlencode({"query": "asset_base_id:" + base}))["results"]
    if not found:
        sys.exit("BlenderKit has no asset " + base)
    return found[0]


def download(row, folder, auth):
    """The asset's .blend, into `folder` (once)."""
    blend = next((f for f in row["files"] if f["fileType"] == "blend"), None)
    if not blend:
        sys.exit(row["name"] + ": no .blend to download")
    target = os.path.join(folder, "source.blend")
    if os.path.exists(target) and os.path.getsize(target) == blend.get("fileUploadSize", -1):
        return target
    link = blend["downloadUrl"]
    if not link.startswith(API + "downloads/"):
        sys.exit(row["name"] + ": a download link to elsewhere: " + link)
    path = get_json(link + "?" + urllib.parse.urlencode({"scene_uuid": str(uuid.uuid4())}), auth).get("filePath", "")
    if not path.startswith("https://"):
        sys.exit(row["name"] + ": BlenderKit gave no file to download")
    os.makedirs(folder, exist_ok=True)
    part = target + ".part"
    with urllib.request.urlopen(urllib.request.Request(path, headers={"User-Agent": AGENT}), timeout=600) as r, open(part, "wb") as w:
        shutil.copyfileobj(r, w, 1 << 20)
    os.replace(part, target)
    return target


def finish(gltf_path, leaf):
    """The materials as the kit's: alpha-tested leaves with their light, the rest solid."""
    g = json.load(open(gltf_path, encoding="utf8"))
    look = LEAF[leaf]
    gain = 2.0 if look["through"] else 1.0
    through = False
    for m in g.get("materials", []):
        extras = m.get("extras") or {}
        pbr = m.setdefault("pbrMetallicRoughness", {})
        if extras.get("fv_leaf"):
            m["alphaMode"] = "MASK"
            m["alphaCutoff"] = 0.5
            m["doubleSided"] = True
            was = pbr.get("baseColorFactor", [1.0, 1.0, 1.0, 1.0])
            colour = [was[i] * look["colour"][i] * gain for i in range(3)]
            pbr["baseColorFactor"] = colour + [was[3]]
            if look["through"]:
                passed = {"diffuseTransmissionFactor": 0.5, "diffuseTransmissionColorFactor": colour}
                if "baseColorTexture" in pbr:
                    passed["diffuseTransmissionColorTexture"] = pbr["baseColorTexture"]
                m.setdefault("extensions", {})["KHR_materials_diffuse_transmission"] = passed
                through = True
        else:
            m.pop("alphaMode", None)
            m.pop("alphaCutoff", None)
        m.pop("extras", None)
    if through:
        used = g.setdefault("extensionsUsed", [])
        if "KHR_materials_diffuse_transmission" not in used:
            used.append("KHR_materials_diffuse_transmission")
    json.dump(g, open(gltf_path, "w", encoding="utf8"), indent=1)
    tris = 0
    for mesh in g.get("meshes", []):
        for p in mesh["primitives"]:
            tris += g["accessors"][p["indices"]]["count"] // 3 if "indices" in p else 0
    return tris


def write_local(kit, made):
    """kit.local.json: the trees made here, as kit.json lists the kit's."""
    path = os.path.join(kit, "kit.local.json")
    old = {}
    if os.path.exists(path):
        try:
            old = {(p["role"], p["file"]): p for p in json.load(open(path, encoding="utf8")).get("plants", [])}
        except (ValueError, KeyError):
            old = {}
    # (a tree made again, or listed again, is listed for its roles as they are now)
    remade = {p["file"] for p in made}
    old = {k: p for k, p in old.items() if p["file"] not in remade}
    for p in made:
        old[(p["role"], p["file"])] = p
    listed = [p for p in old.values() if os.path.exists(os.path.join(kit, p["file"]))]
    body = {"version": 1, "source": "BlenderKit, made on this machine by scripts/blender/blenderkit_trees.py: not to be passed on",
            "plants": sorted(listed, key=lambda p: (p["file"], p["role"]))}
    json.dump(body, open(path + ".part", "w", encoding="utf8"), indent=1)
    os.replace(path + ".part", path)


def listed_before():
    """What kit.local.json lists now, by file."""
    path = os.path.join(KIT[0], "kit.local.json")
    try:
        return {p["file"]: p for p in json.load(open(path, encoding="utf8")).get("plants", [])}
    except (OSError, ValueError, KeyError):
        return {}


def list_free():
    query = "asset_type:model category_subtree:tree is_free:true"
    url = API + "search/?" + urllib.parse.urlencode({"query": query, "page_size": 100})
    while url:
        page = get_json(url)
        for r in page["results"]:
            d = r.get("dictParameters") or {}
            print("%-44s %-13s %9s faces %6s m  %s" % (r["name"][:44], r["license"], d.get("faceCount"), d.get("dimensionZ"), r["assetBaseId"]))
        url = page.get("next")


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--kit", default=os.path.join(here, "..", "..", "assets", "backdrop"))
    ap.add_argument("--only", default="")
    ap.add_argument("--again", action="store_true")
    ap.add_argument("--list", action="store_true")
    a = ap.parse_args()
    if a.list:
        return list_free()
    kit = os.path.abspath(a.kit)
    KIT[0] = kit
    if not os.path.exists(os.path.join(kit, "kit.json")):
        sys.exit("no kit at " + kit + ": download the plants in the app first (World tab)")
    only = {s for s in a.only.split(",") if s}
    auth = key()
    made = []
    for t in TREES:
        if only and t.slug not in only:
            continue
        folder = os.path.join(kit, "blenderkit", t.slug)
        out = os.path.join(folder, t.slug + ".gltf")
        rel = "blenderkit/" + t.slug + "/" + t.slug + ".gltf"
        if os.path.exists(out) and not a.again:
            print(t.slug + ": made already")
            was = listed_before().get(rel)
            if was:
                made += [dict(was, role=role) for role in t.role.split()]
            continue
        row = asset(t.base)
        author = (row.get("author") or {}).get("fullName", "")
        print("%s: %s by %s (%s)" % (t.slug, row["name"], author, row["license"]))
        blend = download(row, os.path.join(folder, "source"), auth)
        for old in os.listdir(folder):
            if old != "source":
                p = os.path.join(folder, old)
                shutil.rmtree(p) if os.path.isdir(p) else os.remove(p)
        run = subprocess.run([blender(), "-b", "--factory-startup", "--disable-autoexec", "--python-exit-code", "1", blend, "--python", os.path.abspath(__file__), "--",
                              "--convert", out, str(t.height), str(t.most), t.bark or "-"], capture_output=True, text=True, encoding="utf8", errors="replace")
        said = [l for l in run.stdout.splitlines() if l.startswith("fv:")]
        for l in said:
            print("   ", l[3:].strip())
        if run.returncode != 0 or not os.path.exists(out):
            print(run.stdout[-3000:], run.stderr[-3000:])
            sys.exit(t.slug + ": Blender could not make it")
        tris = finish(out, t.leaf)
        print("    %d triangles" % tris)
        for role in t.role.split():
            made.append({"role": role, "file": rel, "name": row["name"], "author": author, "license": row["license"], "asset": t.base})
    if made:
        write_local(kit, made)
        print("kit.local.json lists them")


# ---- Blender's side ----------------------------------------------------------------------------------------


def convert(out, height, most, bark=""):
    import bmesh
    import bpy
    import numpy as np

    scene = bpy.context.scene

    # what only gives others their copies
    sources = set()

    def add_collection(c):
        for o in c.all_objects:
            sources.add(o.name)

    for ng in bpy.data.node_groups:
        for n in ng.nodes:
            if n.type == "OBJECT_INFO" and n.inputs[0].default_value is not None:
                sources.add(n.inputs[0].default_value.name)
            if n.type == "COLLECTION_INFO" and n.inputs[0].default_value is not None:
                add_collection(n.inputs[0].default_value)
    def inputs_of(m):
        # a geometry-nodes modifier's inputs: its custom properties before Blender 5, its
        # properties.inputs' attributes (each a value or a socket with one) since
        try:
            return [m[k] for k in m.keys()]
        except TypeError:
            pass
        out = []
        ins = getattr(getattr(m, "properties", None), "inputs", None)
        for name in dir(ins) if ins is not None else []:
            if name.startswith("_") or name in ("bl_rna", "rna_type", "name", "bl_system_properties_get"):
                continue
            try:
                v = getattr(ins, name)
            except Exception:
                continue
            out += [c for c in (v, getattr(v, "value", None), getattr(v, "default_value", None)) if isinstance(c, (bpy.types.Object, bpy.types.Collection))][:1]
        return out

    for ob in scene.objects:
        for m in ob.modifiers:
            if m.type == "NODES":
                for v in inputs_of(m):
                    if isinstance(v, bpy.types.Object):
                        sources.add(v.name)
                    elif isinstance(v, bpy.types.Collection):
                        add_collection(v)
            if m.type == "PARTICLE_SYSTEM":
                s = m.particle_system.settings
                if s.instance_object:
                    sources.add(s.instance_object.name)
                if s.instance_collection:
                    add_collection(s.instance_collection)
    kept = {o.name for o in scene.objects if o.type in ("MESH", "CURVE") and not o.hide_render and o.name not in sources}
    print("fv: of %d objects, %d make the tree (%d only give copies)" % (len(scene.objects), len(kept), len(sources)))
    if not kept:
        raise SystemExit("nothing to make a tree of")

    # the copies made real and the modifiers applied: one mesh of the evaluated geometry and its
    # instances, each part's own UV map as the one map, its materials by what its faces name
    dg = bpy.context.evaluated_depsgraph_get()
    from mathutils import Matrix

    def ours(inst):
        owner = (inst.parent if inst.is_instance and inst.parent else inst.object).original
        return owner.name in kept and inst.object.type in ("MESH", "CURVE")

    # how many triangles the copies come to, and the share of them kept
    tris_of = {}

    def tris(ob):
        if ob.type != "MESH":
            return 0
        key_ = ob.data.as_pointer()
        if key_ not in tris_of:
            n = np.empty(len(ob.data.polygons), dtype=np.int64)
            ob.data.polygons.foreach_get("loop_total", n)
            tris_of[key_] = int((n - 2).sum())
        return tris_of[key_]

    whole = copied = 0
    for inst in dg.object_instances:
        if ours(inst):
            if inst.is_instance:
                copied += tris(inst.object)
            else:
                whole += tris(inst.object)
    share = 1.0 if whole + copied <= most or copied == 0 else min(max((most - whole) / copied, 0.05), 1.0)
    grow = min(1.5, (1.0 / share) ** 0.5)
    if share < 1.0:
        print("fv: %d triangles of its own and %d of copies: %.0f%% of the copies kept, each grown %.2f times" % (whole, copied, 100 * share, grow))

    bm = bmesh.new()
    materials = []
    copy = -1
    for inst in dg.object_instances:
        if not ours(inst):
            continue
        place = inst.matrix_world.copy()
        if inst.is_instance:
            copy += 1
            if ((copy * 2654435761) % 4294967296) / 4294967296.0 >= share:
                continue
            if grow != 1.0:
                place = place @ Matrix.Scale(grow, 4)
        ob = inst.object
        me = ob.to_mesh()
        if me is None or len(me.polygons) == 0:
            ob.to_mesh_clear()
            continue
        for uv in [l for l in me.uv_layers if not l.active_render]:
            me.uv_layers.remove(uv)
        if not len(me.uv_layers):
            # (or a corner attribute the author made the UVs in, three numbers a corner: not a UV map)
            stored = next((x for x in me.attributes if x.domain == "CORNER" and x.data_type in ("FLOAT_VECTOR", "FLOAT2") and "uv" in x.name.lower()), None)
            if stored is not None:
                width = 3 if stored.data_type == "FLOAT_VECTOR" else 2
                vals = np.empty(len(me.loops) * width, dtype=np.float32)
                stored.data.foreach_get("vector", vals)
                me.attributes.remove(stored)
                me.uv_layers.new(name="UVMap").data.foreach_set("uv", vals.reshape(-1, width)[:, :2].reshape(-1))
        if len(me.uv_layers):
            me.uv_layers[0].name = "UVMap"
        for a in list(me.color_attributes):
            me.color_attributes.remove(a)
        slots = []
        for i in range(max(len(ob.material_slots), len(me.materials))):
            mat = ob.material_slots[i].material if i < len(ob.material_slots) else None
            mat = mat or (me.materials[i] if i < len(me.materials) else None)
            mat = mat.original if mat is not None else None
            if mat is not None and mat not in materials:
                materials.append(mat)
            slots.append(materials.index(mat) if mat is not None else -1)
        me.transform(place)
        first = len(bm.faces)
        bm.from_mesh(me)
        bm.faces.ensure_lookup_table()
        for f in bm.faces[first:]:
            f.material_index = max(slots[f.material_index], 0) if f.material_index < len(slots) else 0
        ob.to_mesh_clear()

    # a patch of ground some authors stand a tree on is not the tree's
    ground = {i for i, m in enumerate(materials) if any(k in m.name.lower() for k in ("ground", "soil", "terrain", "floor", "grass"))}
    if ground:
        bm.faces.ensure_lookup_table()
        bmesh.ops.delete(bm, geom=[f for f in bm.faces if f.material_index in ground], context="FACES")
        print("fv: left out the ground under it:", ", ".join(materials[i].name for i in sorted(ground)))
    if len(bm.faces) == 0:
        raise SystemExit("the tree has no faces")
    mesh = bpy.data.meshes.new("tree")
    bm.to_mesh(mesh)
    bm.free()
    while len(mesh.uv_layers) > 1:
        mesh.uv_layers.remove(mesh.uv_layers[-1])
    print("fv: %d faces, %d materials" % (len(mesh.polygons), len(materials) - len(ground)))

    # standing on its foot at the origin, as tall as its role's
    co = np.empty(len(mesh.vertices) * 3)
    mesh.vertices.foreach_get("co", co)
    co = co.reshape(-1, 3)
    low, high = co[:, 2].min(), co[:, 2].max()
    foot = co[co[:, 2] < low + 0.02 * (high - low)]
    centre = foot[:, :2].mean(axis=0)
    scale = height / max(high - low, 1e-6)
    co[:, 0] = (co[:, 0] - centre[0]) * scale
    co[:, 1] = (co[:, 1] - centre[1]) * scale
    co[:, 2] = (co[:, 2] - low) * scale
    mesh.vertices.foreach_set("co", co.reshape(-1))
    mesh.update()
    print("fv: %.1f m tall, scaled by %.3f to %.1f m" % (high - low, scale, height))

    # the materials made again from their images
    def kind_of(image):
        n = image.name.lower() + " " + os.path.basename(image.filepath).lower()
        if any(k in n for k in ("opac", "alpha", "mask", "_opc", "transpar", "_op.", "_op_", "_op ")):
            return "alpha"
        if any(k in n for k in ("disp", "height", "_ao", "ambientocc", "occlusion", "transl", "spec", "_sra", "rough", "gloss", "metal", "bump",
                                "_nrs", "cavity", "nor_dx")):
            return None
        if any(k in n for k in ("normal", "_nrm", "nor_gl", "_nor", "_nrml", "_nm.", "_nm_")):
            return "normal"
        return "colour"

    def upstream(socket, seen=None):
        seen = seen if seen is not None else set()
        for link in socket.links:
            node = link.from_node
            if node.name in seen:
                continue
            seen.add(node.name)
            if node.type == "TEX_IMAGE" and node.image is not None:
                yield node.image
            for s in node.inputs:
                yield from upstream(s, seen)

    def pick(images, want):
        found = [i for i in images if kind_of(i) == want and i.size[0] > 0]
        if not found:
            return None
        named = [i for i in found if any(k in i.name.lower() for k in ("alb", "diff", "col", "base", "bark"))] if want == "colour" else []
        return max(named or found, key=lambda i: i.size[0] * i.size[1])

    def sized(image):
        w, h = image.size
        s = min(1.0, LARGEST / max(w, h))
        c = image.copy()
        if s < 1.0:
            c.scale(max(1, int(w * s)), max(1, int(h * s)))
        return c

    def rgba(colour, alpha, name):
        c = sized(colour)
        w, h = c.size
        a = alpha.copy()
        a.scale(w, h)
        px = np.empty(w * h * 4, dtype=np.float32)
        c.pixels.foreach_get(px)
        ap = np.empty(w * h * 4, dtype=np.float32)
        a.pixels.foreach_get(ap)
        if ap[0::4].min() > 0.98:
            return None  # (solid everywhere: no alpha)
        px[3::4] = ap[0::4]
        made = bpy.data.images.new(name, w, h, alpha=True)
        made.pixels.foreach_set(px)
        made.alpha_mode = "STRAIGHT"
        return made

    for i, old in enumerate(materials):
        if i in ground:
            continue
        tree = old.node_tree
        everything = [n.image for n in tree.nodes if n.type == "TEX_IMAGE" and n.image is not None] if tree else []
        principled = next((n for n in tree.nodes if n.type == "BSDF_PRINCIPLED"), None) if tree else None
        colour = pick(list(upstream(principled.inputs["Base Color"])), "colour") if principled else None
        colour = colour or pick(everything, "colour")
        alpha = pick(list(upstream(principled.inputs["Alpha"])), "alpha") if principled else None
        alpha = alpha or pick(everything, "alpha")
        # (or the colour map's own alpha, where the author's nodes read it)
        own = colour is not None and alpha is None and tree is not None and any(
            l.from_node.type == "TEX_IMAGE" and l.from_node.image == colour and l.from_socket.name == "Alpha" for l in tree.links)
        normal = pick(list(upstream(principled.inputs["Normal"])), "normal") if principled else None
        normal = normal or pick(everything, "normal")
        # (the tree's own choice of bark, wherever in the material it is: a mix of two shaders)
        hinted = [i for i in everything if bark and bark in i.name]
        colour = pick(hinted, "colour") or colour
        normal = pick(hinted, "normal") or normal
        new = bpy.data.materials.new(old.name + "_fv")
        new.use_nodes = True
        nodes, links = new.node_tree.nodes, new.node_tree.links
        bsdf = next(n for n in nodes if n.type == "BSDF_PRINCIPLED")
        merged = rgba(colour, alpha, old.name + "_colour") if colour is not None and alpha is not None else None
        if alpha is not None and merged is None:
            alpha = None
        leaf = alpha is not None or own
        bsdf.inputs["Roughness"].default_value = ROUGH_LEAF if leaf else ROUGH_BARK
        if colour is not None:
            t = nodes.new("ShaderNodeTexImage")
            t.image = merged if merged is not None else sized(colour)
            links.new(t.outputs["Color"], bsdf.inputs["Base Color"])
            if leaf:
                links.new(t.outputs["Alpha"], bsdf.inputs["Alpha"])
        elif principled is not None:
            bsdf.inputs["Base Color"].default_value = principled.inputs["Base Color"].default_value
        if normal is not None:
            t = nodes.new("ShaderNodeTexImage")
            t.image = sized(normal)
            t.image.colorspace_settings.name = "Non-Color"
            nm = nodes.new("ShaderNodeNormalMap")
            links.new(t.outputs["Color"], nm.inputs["Color"])
            links.new(nm.outputs["Normal"], bsdf.inputs["Normal"])
        new["fv_leaf"] = leaf
        print("fv: material %-28s colour %-36s alpha %-30s normal %s" % (
            old.name[:28], colour.name[:36] if colour else "-", (alpha.name[:30] if alpha else "its own" if own else "-"), normal.name if normal else "-"))
        mesh.materials.append(new)

    # (the ground's material gone, the faces' indices are of what is left)
    if ground:
        index = {}
        for i in range(len(materials)):
            if i not in ground:
                index[i] = len(index)
        bm = bmesh.new()
        bm.from_mesh(mesh)
        for f in bm.faces:
            f.material_index = index.get(f.material_index, 0)
        bm.to_mesh(mesh)
        bm.free()

    # the bark made coarser, where it is a large share of the tree
    leafy = {i for i, m in enumerate(mesh.materials) if m.get("fv_leaf")}
    mesh = coarser_bark(scene, mesh, leafy, int(BARK_SHARE * most))

    ob = bpy.data.objects.new("tree", mesh)
    for o in list(scene.objects):
        o.hide_set(True)
        o.select_set(False)
    scene.collection.objects.link(ob)
    ob.hide_set(False)
    ob.select_set(True)
    bpy.context.view_layer.objects.active = ob
    os.makedirs(os.path.dirname(out), exist_ok=True)
    bpy.ops.export_scene.gltf(filepath=out, export_format="GLTF_SEPARATE", use_selection=True, export_apply=True, export_yup=True,
                              export_texcoords=True, export_normals=True, export_tangents=False, export_materials="EXPORT",
                              export_vertex_color="NONE", export_attributes=False, export_animations=False, export_skins=False,
                              export_morph=False, export_extras=True, export_image_format="WEBP", export_image_quality=90,
                              export_texture_dir="textures", export_draco_mesh_compression_enable=False)
    print("fv: written", out)


def coarser_bark(scene, mesh, leafy, budget):
    """`mesh` with what is not of a `leafy` material collapsed to `budget` triangles, if it is more."""
    import bmesh
    import bpy
    import numpy as np

    n = len(mesh.polygons)
    material = np.empty(n, dtype=np.int64)
    mesh.polygons.foreach_get("material_index", material)
    corners = np.empty(n, dtype=np.int64)
    mesh.polygons.foreach_get("loop_total", corners)
    solid = ~np.isin(material, list(leafy))
    bark = int((corners - 2)[solid].sum())
    if bark <= budget:
        return mesh

    def part(of_bark):
        bm = bmesh.new()
        bm.from_mesh(mesh)
        bmesh.ops.delete(bm, geom=[f for f in bm.faces if (f.material_index not in leafy) != of_bark], context="FACES")
        m = bpy.data.meshes.new("bark" if of_bark else "leaves")
        bm.to_mesh(m)
        bm.free()
        return m

    whole, leaves = part(True), part(False)
    ob = bpy.data.objects.new("bark", whole)
    scene.collection.objects.link(ob)
    d = ob.modifiers.new("coarser", "DECIMATE")
    d.decimate_type = "COLLAPSE"
    d.ratio = budget / bark
    coarse = bpy.data.meshes.new_from_object(ob.evaluated_get(bpy.context.evaluated_depsgraph_get()))
    bpy.data.objects.remove(ob)
    bm = bmesh.new()
    bm.from_mesh(coarse)
    bm.from_mesh(leaves)
    out = bpy.data.meshes.new("tree")
    bm.to_mesh(out)
    bm.free()
    for m in mesh.materials:
        out.materials.append(m)
    made = sum(len(f.vertices) - 2 for f in coarse.polygons)
    print("fv: the bark of %d triangles made %d" % (bark, made))
    return out


if __name__ == "__main__":
    if "--convert" in sys.argv:
        rest = sys.argv[sys.argv.index("--convert") + 1:]
        convert(rest[0], float(rest[1]), int(rest[2]), rest[3] if len(rest) > 3 and rest[3] != "-" else "")
    else:
        main()
