"""Cars from BlenderKit for play mode, made on this machine for this machine.

BlenderKit's royalty-free models may go into a game only packed so that no one can open them or take
them out (its terms, 5.8), and even its CC0 ones are downloaded with an account's key: none of this
ships with the app or is fetched by it. This script downloads the cars listed below with the user's
own key, turns each .blend into a GLB play mode drives, and lists them in
assets/vehicles/vehicles.local.json, which the app reads (Tauri car_paths) and passes to play.start.

    python scripts/blender/blenderkit_cars.py                     every car below, those not made yet
    python scripts/blender/blenderkit_cars.py --only m1009 --again
    python scripts/blender/blenderkit_cars.py --list              the free cars BlenderKit has, with ids
    python scripts/blender/blenderkit_cars.py --inspect m1009     what its .blend holds (downloads it once)
    python scripts/blender/blenderkit_cars.py --preview m1009     a contact sheet of the GLB made

    --out assets/vehicles     where the cars go

The key: BLENDERKIT_API_KEY, or the first line of ~/.blenderkit_api_key. It is sent to BlenderKit only.
Blender: BLENDER_BIN, else F:/Blender/blender.exe. A downloaded .blend is opened with its scripts off.

What play mode needs of a car (native/vk_gltf_renderer/src/fv_host_play.cpp), done in Blender (this
file, run with --convert):

- Facing +z in the glTF (-y in Blender), +y up, its origin on the ground under its middle, its size real
  (scaled so its wheelbase is `Car.wheelbase`).
- Its four wheels found (by name, else as the loose parts that are round and sit at its four lower
  corners) and each put under an empty at its middle, its axle along the empty's x: wheel_fl, wheel_fr,
  wheel_rl, wheel_rr (left is +x in the glTF). A steering wheel, where one is found by name, under an
  empty `steering_wheel` turned about its z. And `fv_seat` at the driver's eye.
- Modifiers applied, instances made real, materials as the glTF exporter takes them, images at most
  2048 pixels.
"""

import argparse
import json
import os
import subprocess
import sys
from collections import namedtuple

HERE = os.path.dirname(os.path.abspath(__file__))

# slug, BlenderKit's asset base id, the wheelbase it is scaled to (m), the driver's eye in the car's
# frame once made (x left, y up, z forward, from the origin on the ground under its middle)
Car = namedtuple("Car", "slug base wheelbase seat")
CARS = [
    # 1986 Chevrolet M1009 (a Blazer): 106.5 in between its axles
    Car("m1009", "e4022e88-a6b8-4320-ab5b-0f7883bd6179", 2.705, (0.40, 1.55, 0.15)),
    # M1008, the pickup: 131.5 in
    Car("m1008", "923af580-e0fa-491e-aa82-279ddc861a0b", 3.340, (0.40, 1.55, 0.55)),
]
LARGEST = 2048


# ---- this machine's side ---------------------------------------------------------------------------------


def machine():
    """The download helpers, the trees script's (BlenderKit's API, the key, Blender)"""
    sys.path.insert(0, HERE)
    import blenderkit_trees as bk

    return bk


def list_free():
    bk = machine()
    url = bk.API + "search/?" + __import__("urllib.parse").parse.urlencode({"query": "asset_type:model category_subtree:car is_free:true", "page_size": 100})
    while url:
        page = bk.get_json(url)
        for r in page["results"]:
            d = r.get("dictParameters") or {}
            print("%-44s %-13s %9s faces  %s" % (r["name"][:44], r["license"], d.get("faceCount"), r["assetBaseId"]))
        url = page.get("next")


def fetch(car, out):
    """The car's .blend (once), and what BlenderKit says of it"""
    bk = machine()
    row = bk.asset(car.base)
    author = (row.get("author") or {}).get("fullName", "")
    print("%s: %s by %s (%s)" % (car.slug, row["name"], author, row["license"]))
    blend = bk.download(row, os.path.join(out, car.slug, "source"), bk.key())
    return blend, row, author


def run_blender(blend, args):
    bk = machine()
    run = subprocess.run([bk.blender(), "-b", "--factory-startup", "--disable-autoexec", "--python-exit-code", "1", blend, "--python", os.path.abspath(__file__), "--"] + args,
                         capture_output=True, text=True, encoding="utf8", errors="replace")
    for line in run.stdout.splitlines():
        if line.startswith("fv:"):
            print("   ", line[3:].strip())
    if run.returncode != 0:
        print(run.stdout[-4000:], run.stderr[-4000:])
    return run.returncode == 0


def write_local(out, made):
    """vehicles.local.json: the cars made here"""
    path = os.path.join(out, "vehicles.local.json")
    old = {}
    if os.path.exists(path):
        try:
            old = {c["file"]: c for c in json.load(open(path, encoding="utf8")).get("cars", [])}
        except (ValueError, KeyError):
            old = {}
    for c in made:
        old[c["file"]] = c
    listed = [c for c in old.values() if os.path.exists(os.path.join(out, c["file"]))]
    body = {"version": 1, "source": "BlenderKit, made on this machine by scripts/blender/blenderkit_cars.py: not to be passed on",
            "cars": sorted(listed, key=lambda c: c["file"])}
    json.dump(body, open(path + ".part", "w", encoding="utf8"), indent=1)
    os.replace(path + ".part", path)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--out", default=os.path.join(HERE, "..", "..", "assets", "vehicles"))
    ap.add_argument("--only", default="")
    ap.add_argument("--again", action="store_true")
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--inspect", default="")
    ap.add_argument("--preview", default="")
    a = ap.parse_args()
    if a.list:
        return list_free()
    out = os.path.abspath(a.out)
    by = {c.slug: c for c in CARS}
    if a.inspect:
        blend, _, _ = fetch(by[a.inspect], out)
        return run_blender(blend, ["--inspect"])
    if a.preview:
        glb = os.path.join(out, a.preview, a.preview + ".glb")
        sheet = os.path.join(out, a.preview, a.preview + "_preview.png")
        ok = subprocess.run([machine().blender(), "-b", "--factory-startup", "--python", os.path.abspath(__file__), "--", "--sheet", glb, sheet],
                            capture_output=True, text=True, encoding="utf8", errors="replace")
        print(ok.stdout[-2000:] if ok.returncode else "    " + sheet)
        return
    only = {s for s in a.only.split(",") if s}
    made = []
    for car in CARS:
        if only and car.slug not in only:
            continue
        glb = os.path.join(out, car.slug, car.slug + ".glb")
        rel = car.slug + "/" + car.slug + ".glb"
        if os.path.exists(glb) and not a.again:
            print(car.slug + ": made already")
            continue
        blend, row, author = fetch(car, out)
        if not run_blender(blend, ["--convert", glb, str(car.wheelbase), ",".join(str(v) for v in car.seat)]) or not os.path.exists(glb):
            sys.exit(car.slug + ": Blender could not make it")
        made.append({"file": rel, "name": row["name"], "author": author, "license": row["license"], "asset": car.base})
    if made:
        write_local(out, made)
        print("vehicles.local.json lists them")


# ---- Blender's side ----------------------------------------------------------------------------------------


def say(*parts):
    print("fv:", *parts, flush=True)


def inspect():
    """What the .blend holds: each object, its parent, place, size, faces and materials"""
    import bpy

    for ob in sorted(bpy.data.objects, key=lambda o: o.name):
        faces = len(ob.data.polygons) if ob.type == "MESH" else 0
        mats = ",".join(s.material.name for s in ob.material_slots if s.material)[:60] if ob.type == "MESH" else ""
        mods = ",".join(m.type for m in getattr(ob, "modifiers", []))
        where = tuple(round(v, 3) for v in ob.matrix_world.translation)
        size = tuple(round(v, 3) for v in ob.dimensions)
        say("%-28s %-8s parent=%-18s at=%s size=%s faces=%d mods=[%s] mats=[%s] hidden=%s" % (
            ob.name[:28], ob.type, (ob.parent.name if ob.parent else "-")[:18], where, size, faces, mods, mats, ob.hide_render or ob.hide_get()))
    say("scenes:", [s.name for s in bpy.data.scenes], "collections:", [c.name for c in bpy.data.collections][:20])
    for m in bpy.data.materials:
        if not m.use_nodes:
            say("material %s: no nodes, colour %s" % (m.name, tuple(round(v, 3) for v in m.diffuse_color)))
            continue
        kinds = sorted({n.type for n in m.node_tree.nodes})
        images = [n.image.name for n in m.node_tree.nodes if n.type == "TEX_IMAGE" and n.image]
        p = next((n for n in m.node_tree.nodes if n.type == "BSDF_PRINCIPLED"), None)
        values = ""
        if p:
            get = lambda name: p.inputs[name].default_value if name in p.inputs else None  # noqa: E731
            colour = get("Base Color")
            values = "colour=%s metal=%s rough=%s transmission=%s coat=%s alpha=%s linked=%s" % (
                tuple(round(v, 3) for v in colour) if colour is not None else None, get("Metallic"), get("Roughness"),
                get("Transmission Weight"), get("Coat Weight"), get("Alpha"), [i.name for i in p.inputs if i.is_linked])
        say("material %s: nodes=%s images=%s %s" % (m.name, kinds, images, values))


WHEEL_WORDS = ("wheel", "wehel", "tire", "tyre", "rim")  # ("Wehel": one author's spelling)
GLASS_WORDS = ("window", "glass", "windshield", "windscreen")


def convert(out, wheelbase, seat):
    """The .blend open in Blender made into the car play mode drives (see the module's notes)"""
    import bpy
    from mathutils import Matrix, Vector

    scene = bpy.context.scene
    # everything drawn, made plain: modifiers applied at what the viewport shows (the render's levels the same),
    # instances real, no parents
    for ob in scene.objects:
        for m in getattr(ob, "modifiers", []):
            if m.type == "SUBSURF":
                m.render_levels = m.levels
    meshes = [ob for ob in scene.objects if ob.type in {"MESH", "CURVE", "SURFACE", "FONT", "META"} and not ob.hide_render and ob.visible_get()]
    bpy.ops.object.select_all(action="DESELECT")
    for ob in meshes:
        ob.hide_set(False)
        ob.select_set(True)
    bpy.context.view_layer.objects.active = meshes[0]
    bpy.ops.object.convert(target="MESH")
    meshes = [ob for ob in scene.objects if ob.type == "MESH" and ob.select_get()]
    bpy.ops.object.parent_clear(type="CLEAR_KEEP_TRANSFORM")
    for ob in list(scene.objects):
        if ob not in meshes:
            bpy.data.objects.remove(ob)
    say("%d meshes, %d faces" % (len(meshes), sum(len(ob.data.polygons) for ob in meshes)))

    def box(obs):
        lo, hi = Vector((1e9, 1e9, 1e9)), Vector((-1e9, -1e9, -1e9))
        for ob in obs:
            for c in ob.bound_box:
                p = ob.matrix_world @ Vector(c)
                lo = Vector(map(min, lo, p))
                hi = Vector(map(max, hi, p))
        return lo, hi

    # its wheels, by name, gathered by the corner they are at (a tyre and its rim are one wheel)
    wheels = [ob for ob in meshes if any(w in ob.name.lower() for w in WHEEL_WORDS) and "steer" not in ob.name.lower()]
    lo, hi = box(meshes)
    middle = (lo + hi) / 2
    corners = {}
    for ob in wheels:
        a, b = box([ob])
        c = (a + b) / 2
        # facing -y in Blender: the front is -y, the left +x
        corners.setdefault(("f" if c.y < middle.y else "r") + ("l" if c.x > middle.x else "r"), []).append(ob)
    if sorted(corners) != ["fl", "fr", "rl", "rr"]:
        raise SystemExit("no four wheels found by name: %s" % {k: [o.name for o in v] for k, v in corners.items()})
    hubs = {}
    for k, obs in corners.items():
        a, b = box(obs)
        hubs[k] = ((a + b) / 2, max(b.y - a.y, b.z - a.z) / 2)
    measured = abs((hubs["fl"][0].y + hubs["fr"][0].y) / 2 - (hubs["rl"][0].y + hubs["rr"][0].y) / 2)
    size = wheelbase / measured
    ground = min(h.z - r for h, r in hubs.values())
    across = sum(h.x for h, _ in hubs.values()) / 4
    along = sum(h.y for h, _ in hubs.values()) / 4
    say("wheelbase %.3f m made %.3f (x%.3f); tyres %.3f m across" % (measured, wheelbase, size, 2 * size * hubs["fl"][1]))

    # scaled about the ground under its middle, which is the origin then
    place = Matrix.Scale(size, 4) @ Matrix.Translation((-across, -along, -ground))
    for ob in meshes:
        ob.matrix_world = place @ ob.matrix_world
    bpy.ops.object.select_all(action="DESELECT")
    for ob in meshes:
        ob.select_set(True)
    bpy.ops.object.transform_apply(location=True, rotation=True, scale=True)

    def empty(name, at):
        e = bpy.data.objects.new(name, None)
        e.empty_display_size = 0.2
        scene.collection.objects.link(e)
        e.location = at
        return e

    # each wheel under its pivot at its middle, its axle along the pivot's x (as Blender's x: a wheel stands across it)
    for k, obs in corners.items():
        a, b = box(obs)
        pivot = empty("wheel_" + k, (a + b) / 2)
        bpy.context.view_layer.update()
        for ob in obs:
            ob.parent = pivot
            ob.matrix_parent_inverse = pivot.matrix_world.inverted()
    # the steering wheel's pivot at its middle, its z along the column (toward the front, down a little)
    steering = [ob for ob in meshes if "steer" in ob.name.lower()]
    if steering:
        a, b = box(steering)
        pivot = empty("steering_wheel", (a + b) / 2)
        pivot.rotation_euler = (-1.25, 0.0, 0.0)  # (-y forward: z turned toward it)
        bpy.context.view_layer.update()
        for ob in steering:
            ob.parent = pivot
            ob.matrix_parent_inverse = pivot.matrix_world.inverted()
    # the driver's eye: the table's (glTF's x, y, z) as Blender's (x, -z, y)
    empty("fv_seat", (seat[0], -seat[2], seat[1]))

    # glass that is a texture over the cab is glass to look out of
    for m in bpy.data.materials:
        if not m.use_nodes or not any(w in m.name.lower() for w in GLASS_WORDS):
            continue
        p = next((n for n in m.node_tree.nodes if n.type == "BSDF_PRINCIPLED"), None)
        if not p:
            continue
        for name in ("Base Color", "Metallic", "Roughness", "Alpha"):
            for link in list(p.inputs[name].links):
                m.node_tree.links.remove(link)
        p.inputs["Base Color"].default_value = (0.92, 0.94, 0.94, 1.0)
        p.inputs["Metallic"].default_value = 0.0
        p.inputs["Roughness"].default_value = 0.03
        p.inputs["Transmission Weight"].default_value = 1.0
        say("glass:", m.name)

    # images no larger than LARGEST
    for im in bpy.data.images:
        if im.size[0] > LARGEST or im.size[1] > LARGEST:
            f = LARGEST / max(im.size)
            im.scale(max(1, int(im.size[0] * f)), max(1, int(im.size[1] * f)))

    os.makedirs(os.path.dirname(out), exist_ok=True)
    bpy.ops.export_scene.gltf(filepath=out, export_format="GLB", export_apply=True, export_yup=True, export_extras=False,
                              export_image_format="WEBP", export_cameras=False, export_lights=False, use_selection=False)
    say("made", out, "%.1f MB" % (os.path.getsize(out) / 1e6))


def sheet(glb, png):
    """The car made, from the side, the front and above, its wheels' pivots and the seat marked in red"""
    import bpy
    from mathutils import Vector

    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.ops.import_scene.gltf(filepath=glb)
    scene = bpy.context.scene
    red = bpy.data.materials.new("marker")
    red.use_nodes = True
    red.node_tree.nodes["Principled BSDF"].inputs["Emission Color"].default_value = (1, 0, 0, 1)
    red.node_tree.nodes["Principled BSDF"].inputs["Emission Strength"].default_value = 5.0
    for ob in list(scene.objects):
        if ob.type == "EMPTY" and (ob.name.startswith("wheel_") or ob.name in {"fv_seat", "steering_wheel"}):
            bpy.ops.mesh.primitive_uv_sphere_add(radius=0.07, location=ob.matrix_world.translation)
            bpy.context.object.data.materials.append(red)
    world = bpy.data.worlds.new("w")
    world.color = (0.6, 0.6, 0.6)
    scene.world = world
    sun = bpy.data.objects.new("sun", bpy.data.lights.new("sun", "SUN"))
    sun.rotation_euler = (0.7, 0.2, 0.6)
    scene.collection.objects.link(sun)
    scene.render.engine = "BLENDER_EEVEE_NEXT" if "BLENDER_EEVEE_NEXT" in {e.identifier for e in bpy.types.RenderSettings.bl_rna.properties["engine"].enum_items} else "BLENDER_EEVEE"
    scene.render.resolution_x, scene.render.resolution_y = 900, 500
    cam = bpy.data.objects.new("cam", bpy.data.cameras.new("cam"))
    cam.data.type = "ORTHO"
    cam.data.ortho_scale = 6.0
    scene.collection.objects.link(cam)
    scene.camera = cam
    views = {"side": ((8, 0, 1), (1.5708, 0, 1.5708)), "front": ((0, -8, 1), (1.5708, 0, 0)), "top": ((0, 0, 8), (0, 0, 0))}
    shots = []
    for name, (at, turn) in views.items():
        cam.location, cam.rotation_euler = Vector(at), turn
        path = png.replace(".png", "_" + name + ".png")
        scene.render.filepath = path
        bpy.ops.render.render(write_still=True)
        shots.append(path)
    print("fv: sheets", shots)


if __name__ == "__main__":
    # in Blender, what follows `--` says what to do
    inside = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else None
    if inside is None:
        main()
    elif inside[0] == "--inspect":
        inspect()
    elif inside[0] == "--convert":
        convert(inside[1], float(inside[2]), tuple(float(v) for v in inside[3].split(",")))  # noqa: F821 (below)
    elif inside[0] == "--sheet":
        sheet(inside[1], inside[2])  # noqa: F821
