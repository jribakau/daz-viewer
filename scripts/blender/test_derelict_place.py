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
                on_ground = [i for i in p.items if i["z"] == 0.0 and p.kit[i["name"]].get("kind") != "apartments"]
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
                    self.assertTrue(os.path.exists(q["source"]["path"][:-5] + ".bin"))
                    self.assertAlmostEqual(sum(v * v for v in q["transform"]["r"]), 1.0, places=4)
                    self.assertEqual(q["parent"], "g:0")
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


class Structures(unittest.TestCase):
    def test_every_building_says_where_plants_take_hold(self):
        p = dp.Place("t_spots", 1)
        for name, e in p.kit.items():
            if name.endswith("_post"):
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


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]])
