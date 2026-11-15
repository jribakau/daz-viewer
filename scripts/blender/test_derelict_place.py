"""Checks of derelict_place.py: python -I scripts/blender/test_derelict_place.py (from the repo's root;
it needs resources/structures as derelict_kit.py leaves it)."""
import atexit
import json
import math
import os
import shutil
import sys
import tempfile
import unittest

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
# (on the kit's drive: what a place makes names the kit's textures by the way to them)
OUT = tempfile.mkdtemp(prefix=".fv-places-", dir=os.path.join(HERE, "..", ".."))
atexit.register(shutil.rmtree, OUT, True)
sys.argv = [sys.argv[0], "--kit", os.path.join(HERE, "..", "..", "resources", "structures"), "--out", OUT]
sys.path.insert(0, HERE)
import derelict_place as dp  # noqa: E402
from derelict_place import kit  # noqa: E402


class Outlines(unittest.TestCase):
    def test_boxes_apart_and_across(self):
        a = dp.corners((-1, -1, 1, 1), 0, 0, 0)
        self.assertTrue(dp.overlap(a, dp.corners((-1, -1, 1, 1), 1.5, 0, 0)))
        self.assertFalse(dp.overlap(a, dp.corners((-1, -1, 1, 1), 2.5, 0, 0)))

    def test_a_turned_box_reaches_further(self):
        a = dp.corners((-1, -1, 1, 1), 0, 0, 0)
        self.assertFalse(dp.overlap(a, dp.corners((-1, -1, 1, 1), 2.2, 0, 0)))
        self.assertTrue(dp.overlap(a, dp.corners((-1, -1, 1, 1), 2.2, 0, math.pi / 4)), "its corner is 1.41 from its middle")

    def test_a_margin_grows_it(self):
        a = dp.corners((-1, -1, 1, 1), 0, 0, 0)
        self.assertTrue(dp.overlap(a, dp.corners((-1, -1, 1, 1), 2.5, 0, 0, margin=0.6)))


class Placing(unittest.TestCase):
    def test_nothing_stands_on_another(self):
        p = dp.Place("t_put", 1)
        self.assertTrue(p.put("garage", 0, 0))
        self.assertFalse(p.put("tin_shed", 2, 0), "inside the garage")
        self.assertTrue(p.put("tin_shed", 2, 0, force=True))
        self.assertTrue(p.put("tin_shed", 30, 0))

    def test_kept_ground_stays_clear(self):
        p = dp.Place("t_keep", 1)
        p.keep(-10, -10, 10, 10)
        self.assertFalse(p.put("tin_shed", 0, 0))
        self.assertEqual(p.near(["tin_shed"], 0, 0, 0, 5, n=2), 0)
        self.assertEqual(p.near(["tin_shed"], 0, 0, 20, 30, n=2), 2)

    def test_a_run_is_pieces_of_three_metres_and_goes_round_buildings(self):
        p = dp.Place("t_run", 1)
        p.run([(0, 0), (30, 0)], [kit.fence_planks], gap=0.0)
        self.assertEqual(p.pieces, 10)
        q = dp.Place("t_run2", 1)
        q.put("garage", 15, 0)   # 7.6 m wide across the line
        q.run([(0, 0), (30, 0)], [kit.fence_planks], gap=0.0)
        self.assertLess(q.pieces, 10)
        self.assertGreaterEqual(q.pieces, 6)


class Places(unittest.TestCase):
    def test_each_kind_lays_out_and_writes_a_scene_the_app_reads(self):
        for kind in dp.PLACES:
            for seed in (1, 2, 3):
                p = dp.Place("t_%s_%d" % (kind, seed), seed)
                dp.PLACES[kind](p)
                # (but what was put where it is on purpose: a car before a garage door, a bench by a wall)
                on_ground = [i for i in p.items if i["z"] == 0.0 and not i["forced"] and p.kit[i["name"]].get("kind") != "apartments"]
                for n, a in enumerate(on_ground):
                    for b in on_ground[n + 1:]:
                        self.assertFalse(dp.overlap(a["outline"], b["outline"]), "%s %d: %s on %s" % (kind, seed, a["name"], b["name"]))
                with open(p.write()) as f:
                    scene = json.load(f)
                self.assertEqual(scene["version"], 3)
                self.assertEqual(scene["app"], "Figure Viewer")
                models = [q for q in scene["props"] if q["kind"] == "model"]
                self.assertEqual(len(models), len(p.items) + (1 if p.pieces else 0) + (1 if p.planted else 0))
                for q in models:
                    self.assertTrue(os.path.exists(q["source"]["path"]), q["source"]["path"])
                    with open(q["source"]["path"]) as f:
                        for part in json.load(f)["buffers"]:
                            self.assertTrue(os.path.exists(os.path.join(os.path.dirname(q["source"]["path"]), part["uri"])), part["uri"])
                    self.assertAlmostEqual(sum(v * v for v in q["transform"]["r"]), 1.0, places=4)
                    self.assertEqual(q["parent"], "g:0")
                if p.roadside:
                    continue   # (a thing by a road of the land: no fence or road of its own)
                fences = next(q for q in models if q["name"].startswith("Fences"))
                with open(fences["source"]["path"]) as f:
                    doc = json.load(f)
                for image in doc.get("images", []):
                    self.assertTrue(os.path.exists(os.path.join(p.dir, image["uri"])), image["uri"])

    def test_an_estate_has_its_garages_and_its_heating_pipes(self):
        p = dp.Place("t_estate_pipes", 5)
        dp.estate(p)
        self.assertTrue(any("garage_row" in i["name"] for i in p.items))
        self.assertGreater(p.piped, 60)
        self.assertIn("tin", p.runs.parts)

    def test_an_estate_has_the_blocks_asked_for_made_for_it(self):
        p = dp.Place("t_estate_blocks", 4)
        dp.estate(p, blocks=4, decay=0.8)
        flats = [i for i in p.items if p.kit[i["name"]].get("kind") == "apartments"]
        self.assertEqual(len(flats), 4)
        self.assertEqual(len({i["name"] for i in flats}), 4, "each its own")
        self.assertTrue(all(os.path.dirname(p.kit[i["name"]]["path"]) == p.dir for i in flats))


class Roads(unittest.TestCase):
    def test_a_way_is_rounded_at_its_corners_and_stepped(self):
        p = dp.Place("t_way", 1)
        line, runs, along, coarse = p.way([(0, 0), (20, 0), (20, 20)], 2.4)
        steps = [float(np.linalg.norm(b - a)) for a, b in zip(line, line[1:])]
        self.assertLessEqual(max(steps), 2.4 + 1e-9)
        self.assertAlmostEqual(float(along[-1]), sum(steps))
        self.assertLess(along[-1], 39.5, "the corner is cut")
        self.assertGreater(along[-1], 36.0)
        self.assertGreater(min(float(np.linalg.norm(q - np.array((20.0, 0.0)))) for q in line), 1.0)
        np.testing.assert_allclose(line[0], (0, 0))
        np.testing.assert_allclose(line[-1], (20, 20))
        for t in runs:
            self.assertAlmostEqual(float(np.linalg.norm(t)), 1.0)
        np.testing.assert_allclose(runs[0], (1, 0), atol=1e-9)
        np.testing.assert_allclose(runs[-1], (0, 1), atol=1e-9)

    def test_a_door_is_where_the_building_stands(self):
        p = dp.Place("t_door", 1)
        p.put("cabin", 10, 20, math.pi / 2, force=True)
        # the cabin's door is 2.1 m before its middle; turned a quarter, its front is toward +x
        at, facing = p.door(p.items[0], 0, 1.0)
        np.testing.assert_allclose(facing, (1, 0), atol=1e-9)
        np.testing.assert_allclose(at, (13.1, 20), atol=1e-6)

    def test_every_place_has_its_road_and_nothing_stands_on_it(self):
        for kind in dp.PLACES:
            for seed in (1, 2, 3):
                p = dp.Place("t_road_%s_%d" % (kind, seed), seed)
                dp.PLACES[kind](p)
                if p.roadside:
                    self.assertFalse(p.ways, kind + " stands on a road of the land and has none")
                    continue
                self.assertTrue(p.ways, kind)
                for i in p.items:
                    # (what was put there on purpose: a barrier across a road, a lamp whose arm is over it;
                    # and a block's outline is its rubble's too)
                    if i["forced"] or p.kit[i["name"]].get("kind") == "apartments":
                        continue
                    for w in p.ways:
                        self.assertFalse(dp.overlap(i["outline"], w), "%s %d: %s on a road" % (kind, seed, i["name"]))
                # a road lies on the ground, a hand high; a farm's is a track of earth
                mat = "dirt" if kind in ("farm", "outpost", "hamlet", "camp") else "tar"
                P = np.concatenate(p.runs.parts[mat]["P"])
                self.assertLessEqual(P[:, 2].max(), 0.05 + 1e-9)
                self.assertEqual(P[:, 2].min(), 0.0)
                self.assertGreater(P[:, :2].max(0).max() - P[:, :2].min(0).min(), 30.0)
                self.assertTrue(p.runs.grow.get("floor"), "grass in its holes")
                # its colour is not darkened as a wall's foot is: what lies on the ground is lit as it is
                self.assertGreater(float(np.concatenate(p.runs.parts[mat]["C"]).max()), 0.9)

    def test_a_fence_leaves_a_gate_where_a_road_crosses(self):
        p = dp.Place("t_gate", 1)
        p.road([(0, -20), (0, 20)], 4.5, 0.0)
        before = p.pieces
        p.run([(-15, 0), (15, 0)], dp.PICKETS, gap=0.0)
        self.assertEqual(p.pieces - before, 8, "ten pieces along 30 m but the two on the road")

    @unittest.skipUnless(os.path.exists(os.path.join(dp.KITDIR, "found", "index.json")), "Poly Haven's models are not fetched (derelict_kit.py --fetch)")
    def test_found_models_stand_about_a_place(self):
        p = dp.Place("t_found", 2)
        dp.estate(p, blocks=3, decay=0.5)
        names = [i["name"] for i in p.items]
        self.assertGreaterEqual(names.count("painted_wooden_bench"), 2, "a bench by a door")
        for n in ("swing", "slide", "sandbox", "bus_shelter", "transformer_hut"):
            self.assertIn(n, names)
        self.assertTrue(any(n.startswith("lamp_post") for n in names))
        for i in p.items:
            e = p.kit[i["name"]]
            if e.get("kind") == "found":
                self.assertEqual(e["min"][1], 0.0)
                with open(e["path"]) as f:
                    doc = json.load(f)
                # the thing alone, moved to stand at the origin: one root, which only moves it
                (root,) = doc["scenes"][0]["nodes"]
                self.assertEqual(set(doc["nodes"][root]) - {"name"}, {"children", "translation"})


class Packs(unittest.TestCase):
    """A place as a planet stands it: an entry of the catalogue."""

    @classmethod
    def setUpClass(cls):
        cls.root = os.path.join(OUT, "packs")
        cls.path = dp.packs(cls.root, [("farm", dict(seed=2, decay=0.6)), ("depot", dict(seed=1)), ("outpost", dict(seed=3)), ("checkpoint", dict(seed=1))])
        with open(cls.path) as f:
            cls.doc = json.load(f)
        cls.by = {e["name"]: e for e in cls.doc["packs"]}

    def kit(self, file):
        return os.path.relpath(os.path.join(dp.KITDIR, file), self.root).replace(os.sep, "/")

    def test_every_model_is_there_and_named_from_the_catalogue(self):
        for e in self.doc["packs"]:
            self.assertTrue(e["pieces"], e["name"])
            for q in e["pieces"]:
                self.assertFalse(os.path.isabs(q["file"]), q["file"])
                self.assertNotIn("\\", q["file"])
                self.assertTrue(os.path.exists(os.path.join(self.root, q["file"])), q["file"])
                self.assertTrue(q["copies"])
                for c in q["copies"]:
                    self.assertIn(len(c), (4, 5), "x, y, z and a turn; and its chance, where it is not at every site")
        # what is made for a place is in its folder, what is the kit's is named once for every pack
        farm = self.by["farm_2"]
        files = [q["file"] for q in farm["pieces"]]
        self.assertIn("farm_2/farm_2_runs.gltf", files)
        self.assertIn(self.kit("cabin.gltf"), files)
        self.assertEqual([q.get("growth", False) for q in farm["pieces"]].count(True), 1)
        self.assertTrue(next(q for q in farm["pieces"] if q.get("growth"))["file"].endswith("_growth.gltf"))

    def test_its_copies_are_the_places_things_about_its_middle(self):
        p = dp.Place("t_pack", 7, self.root)
        dp.depot(p, decay=0.4)
        e = p.pack("depot", self.root)
        self.assertEqual(sum(len(q["copies"]) for q in e["pieces"]), len(p.items) + 1, "each thing, and the model of its runs")
        pts = np.concatenate([i["outline"] for i in p.items] + p.ways + p.fenced + p.paved)
        mid = 0.5 * (pts.min(0) + pts.max(0))
        hangar = next(q for q in e["pieces"] if q["file"] == self.kit("hangar.gltf"))["copies"][0]
        # (the hangar stands at 0, 20 of the layout; y away is -z)
        np.testing.assert_allclose(hangar, [-mid[0], 0.0, -(20 - mid[1]), 0.0], atol=2e-3)
        # the runs are modelled about the layout's origin
        runs = next(q for q in e["pieces"] if q["file"].endswith("_runs.gltf"))["copies"][0]
        np.testing.assert_allclose(runs, [-mid[0], 0.0, mid[1], 0.0], atol=2e-3)
        # and nothing of it is further from the middle than it says
        self.assertLessEqual(float(np.linalg.norm(pts - mid, axis=1).max()), e["radius"] - 3 + 1e-6)
        self.assertLess(e["radius"], 110)

    def test_a_gate_is_at_the_end_of_its_road_and_leads_away(self):
        for name in ("farm_2", "depot_1", "outpost_3"):
            e = self.by[name]
            (g,) = e["gates"]
            at, h = np.array(g["at"]), np.array(g["heading"])
            self.assertAlmostEqual(float(np.linalg.norm(h)), 1.0, places=3)
            self.assertLess(float(np.linalg.norm(at)), e["radius"])
            self.assertGreater(float(np.linalg.norm(at)), 0.3 * e["radius"], "at its edge, not in its yard")
            self.assertGreater(float(at @ h), 0.0, "the way out is away from its middle")
            # the ground just inside the gate is road, just outside it is the land's
            rows, n, r = e["clear"]["rows"], e["clear"]["n"], e["radius"]

            def cell(q):
                return rows[int(math.floor(q[1] + r))][int(math.floor(q[0] + r))]

            self.assertEqual(cell(at - h * 1.5), "3", name)
            self.assertEqual(len(rows), n)
            self.assertEqual({len(row) for row in rows}, {n})
            self.assertEqual(n, 2 * r)

    def test_the_ground_it_covers_is_marked(self):
        p = dp.Place("t_clear", 3, self.root)
        dp.depot(p, decay=0.4)
        e = p.pack("depot", self.root)
        rows, r = e["clear"]["rows"], e["radius"]
        pts = np.concatenate([i["outline"] for i in p.items] + p.ways + p.fenced + p.paved)
        mid = 0.5 * (pts.min(0) + pts.max(0))

        def cell(x, y):
            return rows[int(math.floor(-(y - mid[1]) + r))][int(math.floor(x - mid[0] + r))]

        self.assertEqual(cell(0, 20), "3", "under the hangar")
        self.assertEqual(cell(0, -20), "3", "the apron")
        self.assertEqual(cell(0, -60), "3", "the road in")
        self.assertEqual(cell(30, -51.6), "2", "along the fence nothing is planted, but grass grows")
        inside = [cell(x, y) for x in range(-46, 47, 4) for y in range(-50, 51, 4)]
        self.assertGreater(inside.count("0"), 0.3 * len(inside), "open ground inside the fence is the land's")
        self.assertEqual(cell(mid[0] + r - 2, mid[1]), "0")
        for i in p.items:
            if i["z"] == 0:
                c, size = i["outline"].mean(0), np.ptp(i["outline"], 0).min()
                # (a drum is smaller than a cell: nothing is planted by it, grass may grow to it; so
                # it may where something stands that is not at every site)
                self.assertIn(cell(c[0], c[1]), "3" if size > 2.5 and i["chance"] >= 1 else "23", i["name"])

    def test_what_was_left_about_has_a_chance_and_covers_no_ground(self):
        p = dp.Place("t_left", 2, self.root)
        dp.farm(p, decay=0.6)
        e = p.pack("farm", self.root)
        copies = {q["file"]: q["copies"] for q in e["pieces"]}
        self.assertEqual([len(c) for c in copies[self.kit("cabin.gltf")]], [4], "what the place is stands at every site")
        self.assertEqual([len(c) for c in copies[self.kit("plank_barn.gltf")]], [4])
        cart = copies[self.kit("cart.gltf")][0]
        self.assertEqual(len(cart), 5)
        self.assertEqual(cart[4], 0.6)
        left = [c for cs in copies.values() for c in cs if len(c) == 5]
        self.assertGreater(len(left), 5)
        self.assertTrue(all(0.0 < c[4] < 1.0 for c in left))
        # the cart is big enough to cover its ground, and does not: grass grows where it is not
        rows, r = e["clear"]["rows"], e["radius"]
        self.assertEqual(rows[int(math.floor(cart[2] + r))][int(math.floor(cart[0] + r))], "2")
        # and a scene file has everything
        self.assertEqual(sum(i["chance"] < 1 for i in p.items), len(left))

    def test_a_thing_by_a_road_is_laid_about_the_roads_middle(self):
        e = self.by["checkpoint_1"]
        self.assertEqual(e["gates"], [], "no road is led to it: it stands on one")
        self.assertFalse(any(q.get("growth") for q in e["pieces"]), "nothing grows over it: it is not on a floor")
        blocks = [c for q in e["pieces"] if "road_barrier" in q["file"] for c in q["copies"]]
        self.assertGreaterEqual(len(blocks), 2)
        self.assertTrue(all(abs(c[0]) < 2.5 for c in blocks), "the blocks are on the carriageway, either side of its middle")
        self.assertTrue(any(c[0] < 0 for c in blocks) and any(c[0] > 0 for c in blocks))
        (pillbox,) = next(q for q in e["pieces"] if q["file"] == self.kit("pillbox.gltf"))["copies"]
        self.assertGreater(abs(pillbox[0]), 6.0, "and the pillbox is off it")
        self.assertLess(e["radius"], 25)
        (rule,) = [a for a in self.doc["rules"]["along"] if a["kind"] == "checkpoint"]
        self.assertLess(abs(rule["side"]), 0.1)
        self.assertGreater(rule["slope"], 0.0, "a group: only on ground near enough level")
        self.assertEqual(self.doc["rules"]["along"][0]["kind"], "checkpoint", "stood first, so a lamp keeps clear of it")
        self.assertNotIn("checkpoint", [k["kind"] for k in self.doc["rules"]["kinds"]])

    def test_every_kind_lays_out_with_nothing_it_is_made_of_in_anything_else(self):
        for kind, params in dp.PACKS:
            params = dict(params)
            p = dp.Place("t_every", int(params.pop("seed", 1)), self.root)
            dp.PLACES[kind](p, **params)
            e = p.pack(kind, self.root)
            self.assertEqual(len(e["gates"]), 0 if p.roadside else 1, kind)
            self.assertLess(e["radius"], 115, kind)
            self.assertTrue(any(len(c) == 5 for q in e["pieces"] for c in q["copies"]), kind + ": something of it may or may not be there")
            # (what the place is made of; a car left before a garage door is in the garage's outline)
            stood = [i for i in p.items if i["z"] == 0 and i["chance"] >= 1 and np.ptp(i["outline"], 0).max() > 2.5]
            for a in range(len(stood)):
                for b in range(a + 1, len(stood)):
                    self.assertFalse(dp.overlap(stood[a]["outline"], stood[b]["outline"]), "%s: %s in %s" % (p.name, stood[a]["name"], stood[b]["name"]))
        rules = {k["kind"]: k for k in dp.RULES["kinds"]}
        self.assertEqual(rules["works"]["most"], 1, "there is one on a planet")
        self.assertEqual({k for k, _ in dp.PACKS} - set(rules), {"checkpoint"}, "every kind laid has its rule, but what stands along a road")

    def test_single_things_are_packs_and_the_rules_name_only_kinds_there_are(self):
        self.assertEqual(self.by["lamp_post"]["kind"], "lamp")
        self.assertEqual(self.by["lamp_post"]["weight"], 2)
        self.assertEqual(self.by["pillbox"]["pieces"], [dict(file=self.kit("pillbox.gltf"), copies=[[0.0, 0.0, 0.0, 0.0]])])
        self.assertEqual(self.by["pillbox"]["gates"], [])
        kinds = {e["kind"] for e in self.doc["packs"]}
        rules = self.doc["rules"]
        self.assertNotIn("estate", [k["kind"] for k in rules["kinds"]], "none was laid")
        for k in rules["kinds"]:
            self.assertIn(k["kind"], kinds)
            self.assertTrue(("road" in k) != ("alone" in k), "by a road or alone")
            if "road" in k:
                self.assertIn(k["road"], [q["name"] for q in rules["roads"]])
                self.assertTrue(all(e["gates"] for e in self.doc["packs"] if e["kind"] == k["kind"]), "what a road is led to has a gate")
        for a in rules["along"]:
            self.assertIn(a["kind"], kinds)
            self.assertIn(a["road"], [q["name"] for q in rules["roads"]])
        # a road's colour is its map's where the map is fetched: dark, a track's browner than asphalt
        road, track = (next(q for q in rules["roads"] if q["name"] == n) for n in ("road", "track"))
        for q in (road, track):
            self.assertEqual(len(q["colour"]), 3)
            self.assertTrue(all(0.01 < v < 0.5 for v in q["colour"]), q)
            self.assertNotIn("like", q)
        self.assertGreater(track["colour"][0] / track["colour"][2], road["colour"][0] / road["colour"][2])
        self.assertFalse(os.path.exists(os.path.join(self.root, "_single")))


class Structures(unittest.TestCase):
    def test_every_building_says_where_plants_take_hold(self):
        p = dp.Place("t_spots", 1)
        for name, e in p.kit.items():
            if name.endswith("_post") or e.get("kind") == "found":
                continue
            self.assertTrue(e["grow"].get("foot"), name)
            lo, hi = e["min"], e["max"]
            for x, y, z in e["grow"]["foot"]:
                self.assertTrue(lo[0] - 1 <= x <= hi[0] + 1 and lo[2] - 1 <= z <= hi[2] + 1 and abs(y) < 0.01, "%s: %s" % (name, (x, y, z)))


@unittest.skipUnless(os.path.isdir(dp.PLANTS), "the plant kit is not installed (assets/backdrop)")
class Growth(unittest.TestCase):
    def place(self, name, decay):
        p = dp.Place(name, 2)
        dp.farm(p, decay=decay)
        return p, p.grow(decay)

    def test_more_decay_more_growth(self):
        (_, few), (_, many) = self.place("t_grow_a", 0.1), self.place("t_grow_b", 0.9)
        self.assertGreater(few, 0)
        self.assertGreater(many, 2 * few)

    def test_one_model_of_copies_naming_the_kit_textures(self):
        p, n = self.place("t_grow_c", 0.6)
        with open(p.write()) as f:
            scene = json.load(f)
        growth = next(q for q in scene["props"] if q["name"] == "Growth")
        with open(growth["source"]["path"]) as f:
            doc = json.load(f)
        self.assertIn("EXT_mesh_gpu_instancing", doc["extensionsUsed"])
        copies = 0
        for node in doc["nodes"]:
            att = node["extensions"]["EXT_mesh_gpu_instancing"]["attributes"]
            counts = {doc["accessors"][att[k]]["count"] for k in ("TRANSLATION", "ROTATION", "SCALE")}
            self.assertEqual(len(counts), 1)
            copies += counts.pop()
        self.assertEqual(copies, n)
        self.assertLess(len(doc["nodes"]), 40, "a node a shape, not a node a plant")
        for image in doc["images"]:
            self.assertTrue(os.path.exists(os.path.join(p.dir, image["uri"])), image["uri"])
        for m in doc["materials"]:
            for t in (m.get("normalTexture"), m["pbrMetallicRoughness"].get("baseColorTexture")):
                if t:
                    self.assertLess(t["index"], len(doc["textures"]))

    def test_no_drift_of_grass_starts_under_a_building(self):
        p = dp.Place("t_grow_d", 3)
        dp.depot(p, decay=0.8)
        p.grow(0.8, drifts=True)
        hangar = next(i for i in p.items if i["name"] == "hangar")
        lo, hi = hangar["outline"].min(0) + 3, hangar["outline"].max(0) - 3
        deep = [q for q in p.planted if q[0] == "flower" and lo[0] < q[1] < hi[0] and lo[1] < q[2] < hi[1]]
        self.assertEqual(deep, [], "flowers come only with the drifts over open ground")

    def test_drifts_are_the_lands_when_the_place_has_land(self):
        counts = {}
        for drifts in (False, True):
            p = dp.Place("t_grow_f", 4)
            dp.farm(p, decay=0.7)
            p.grow(0.7, drifts=drifts)
            counts[drifts] = len(p.planted)
            self.assertEqual(any(q[0] == "flower" for q in p.planted), drifts)
        self.assertGreater(counts[True], counts[False])
        p = dp.Place("t_grow_g", 4)
        dp.farm(p, decay=0.7)
        with open(p.write()) as f:
            scene = json.load(f)
        if dp.LAND == "none":
            self.assertNotIn("backdrop", scene)
        else:
            self.assertEqual(scene["backdrop"], dict(kind=dp.LAND, seed=4))

    def test_a_depots_apron_is_paved(self):
        p = dp.Place("t_apron", 2)
        dp.depot(p, decay=0.6)
        self.assertIn("panel", p.runs.parts)
        P = np.concatenate(p.runs.parts["panel"]["P"])
        # slabs over the apron kept clear for a ship, a hand high
        self.assertGreater(P[:, 0].max() - P[:, 0].min(), 35)
        self.assertGreater(P[:, 1].max() - P[:, 1].min(), 40)
        self.assertLess(P[:, 2].max(), 0.1)
        self.assertEqual(P[:, 2].min(), 0.0)
        self.assertTrue(p.runs.grow.get("floor"))

    def test_no_plant_reaches_under_where_it_stands(self):
        # the app lays its floor at the lowest thing drawn
        p, _ = self.place("t_grow_e", 0.9)
        with open(p.write()) as f:
            scene = json.load(f)
        growth = next(q for q in scene["props"] if q["name"] == "Growth")
        with open(growth["source"]["path"]) as f:
            doc = json.load(f)
        for node in doc["nodes"]:
            for prim in doc["meshes"][node["mesh"]]["primitives"]:
                self.assertGreaterEqual(doc["accessors"][prim["attributes"]["POSITION"]]["min"][1], 0.0, node["name"])
            self.assertNotIn("rotation", node)
            self.assertNotIn("scale", node)
        self.assertGreaterEqual(min(q[3] for q in p.planted), 0.0)


class Cut(unittest.TestCase):
    def test_a_triangle_across_the_line_is_cut_along_it(self):
        P = np.array([(0, 0, -1.0), (2, 0, 1.0), (0, 2, 1.0), (5, 5, -2.0), (6, 5, -1.0), (5, 6, -3.0)])
        UV = P[:, :2] * 0.5
        (Q, uv), I = dp.kit.above([P, UV], [0, 1, 2, 3, 4, 5], P[:, 2])
        self.assertEqual(len(I), 2, "the corner under the line gone, a quad left; the triangle under it gone whole")
        self.assertAlmostEqual(float(Q[:, 2].min()), 0.0)
        np.testing.assert_allclose(uv, Q[:, :2] * 0.5, atol=1e-12)
        # the same way round as it was: its normal up
        for a, b, c in I:
            self.assertGreater(np.cross(Q[b] - Q[a], Q[c] - Q[a])[2], 0)
        area = sum(0.5 * np.linalg.norm(np.cross(Q[b] - Q[a], Q[c] - Q[a])) for a, b, c in I)
        whole = 0.5 * np.linalg.norm(np.cross(P[1] - P[0], P[2] - P[0]))
        self.assertAlmostEqual(area, 0.75 * whole)

    def test_every_structure_ends_at_its_ground_line(self):
        p = dp.Place("t_line", 1)
        for name, e in p.kit.items():
            self.assertEqual(abs(e["min"][1]), 0.0, name)


class Calibration(unittest.TestCase):
    """A kit material's colour map scaled to what such a surface reflects (derelict_kit colour_map)."""

    TEX = os.path.join(dp.KITDIR, "textures")

    def test_a_map_is_scaled_to_its_albedo_and_keeps_its_colours_and_grain(self):
        img = (np.random.default_rng(3).random((64, 64, 3)) * 0.35).astype(np.float32)
        img[0, 0] = (0.95, 0.85, 0.75)   # a bright fleck, past the shoulder once scaled
        out = kit.calibrated(img, 0.2)
        lin_in, lin_out = kit.to_linear(img), kit.to_linear(out)
        self.assertAlmostEqual(float((lin_out @ kit.LUMA).mean()), 0.2, places=3)
        self.assertLessEqual(float(out.max()), 1.0)
        # under the shoulder every channel of every pixel by one factor: its colours and grain as they were
        under = (lin_out < kit.SHOULDER * 0.98).all(axis=2) & (lin_in > 1e-3).all(axis=2)
        ratio = lin_out[under] / lin_in[under]
        self.assertLess(float(ratio.max() / ratio.min()), 1.001)
        self.assertGreater(float(ratio.mean()), 1.5, "brighter")
        # and in each channel no tone overtakes another, the fleck rolled off toward white
        for c in range(3):
            order = np.argsort(lin_in[..., c].ravel(), kind="stable")
            self.assertTrue((np.diff(lin_out[..., c].ravel()[order]) >= -1e-6).all())
        self.assertLessEqual(float(lin_out[0, 0].max()), 1.0)

    def test_the_copy_is_made_once_beside_the_map_and_named_by_its_albedo(self):
        from PIL import Image
        d = tempfile.mkdtemp(dir=OUT)
        Image.fromarray((np.full((32, 32, 3), (60, 45, 35))).astype(np.uint8)).save(os.path.join(d, "boards_diff_2k.jpg"))
        e = {"color": "boards_diff_2k.jpg"}
        self.assertEqual(kit.colour_map(dict(tex="boards", size=1.0), e, d), "boards_diff_2k.jpg", "no albedo: the map as it is")
        name = kit.colour_map(dict(tex="boards", size=1.0, albedo=0.15), e, d)
        self.assertEqual(name, "boards_diff_2k_a150.jpg")
        px = np.asarray(Image.open(os.path.join(d, name)).convert("RGB"), float) / 255.0
        self.assertAlmostEqual(float((kit.to_linear(px) @ kit.LUMA).mean()), 0.15, delta=0.005)
        made = os.path.getmtime(os.path.join(d, name))
        self.assertEqual(kit.colour_map(dict(tex="boards", size=1.0, albedo=0.15), e, d), name)
        self.assertEqual(os.path.getmtime(os.path.join(d, name)), made, "not made again")
        self.assertFalse([f for f in os.listdir(d) if f.endswith(".part")])

    @unittest.skipUnless(os.path.exists(os.path.join(dp.KITDIR, "textures", "index.json")), "the kit's textures are not fetched (derelict_kit.py --fetch)")
    def test_no_material_of_the_kit_is_darker_than_what_it_shows_and_its_glTFs_say_so(self):
        from PIL import Image
        with open(os.path.join(self.TEX, "index.json")) as f:
            sets = json.load(f)["sets"]
        drawn = {}
        for mat, m in kit.MATS.items():
            if "tex" not in m:
                continue
            drawn[mat] = kit.colour_map(m, sets[m["tex"]], self.TEX)
            # (whole: a smaller copy averages in sRGB and reads a map of strong contrast darker)
            px = np.asarray(Image.open(os.path.join(self.TEX, drawn[mat])).convert("RGB"), np.float32) / 255.0
            mean = float((kit.to_linear(px) @ kit.LUMA).mean())
            self.assertGreater(mean, 0.09, mat)
            if "albedo" in m:
                self.assertAlmostEqual(mean, m["albedo"], delta=0.01, msg=mat)
        self.assertGreaterEqual(kit.MATS["planks"]["albedo"], 0.15, "weathered wood reflects 15-25%")
        # every glTF of the kit names the map its material is drawn with now (derelict_kit.py --recolour)
        names = {n for n in drawn.values()}
        for fname in os.listdir(dp.KITDIR):
            if not fname.endswith(".gltf"):
                continue
            with open(os.path.join(dp.KITDIR, fname)) as f:
                doc = json.load(f)
            for mat in doc.get("materials", []):
                ref = mat.get("pbrMetallicRoughness", {}).get("baseColorTexture")
                if mat.get("name") in drawn and ref is not None:
                    uri = doc["images"][doc["textures"][ref["index"]]["source"]]["uri"]
                    self.assertEqual(os.path.basename(uri), drawn[mat["name"]], fname + " " + mat["name"])
                    self.assertIn(os.path.basename(uri), names)


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]])
