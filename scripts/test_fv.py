"""scripts/fv.py against a fake host: the ops send the host's commands and wait for their jobs, and
save writes a scene file as the app records one.

    python -I scripts/test_fv.py
"""

import json
import sys
import tempfile
import threading
import time
import unittest
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import urlparse

sys.path.insert(0, str(Path(__file__).resolve().parent))
import fv  # noqa: E402


class FakeHost:
    """/cmd answers from `answers` (a function of the command, or a value), and records each; /events
    sends every topic as a snapshot, then each `publish` as it comes."""

    def __init__(self):
        self.sent = []
        self.answers = {}
        self.topics = {}
        self.cv = threading.Condition()
        self.events = []
        host = self

        class Handler(BaseHTTPRequestHandler):
            def log_message(self, *a):
                pass

            def do_POST(self):
                body = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
                name, args = body["cmd"], body["args"]
                host.sent.append((name, args))
                answer = host.answers.get(name)
                if callable(answer):
                    answer = answer(args)
                out = answer if isinstance(answer, dict) and "ok" in answer else {"ok": True, "result": answer}
                data = json.dumps(out).encode()
                self.send_response(200)
                self.send_header("Content-Length", str(len(data)))
                self.end_headers()
                self.wfile.write(data)

            def do_GET(self):
                if urlparse(self.path).path != "/events":
                    self.send_response(404)
                    self.end_headers()
                    return
                self.send_response(200)
                self.send_header("Content-Type", "text/event-stream")
                self.end_headers()
                with host.cv:
                    first = [{"kind": "snapshot", "topic": k, "data": v} for k, v in host.topics.items()]
                    seen = len(host.events)
                try:
                    for e in first:
                        self.wfile.write(f"data: {json.dumps(e)}\n\n".encode())
                    self.wfile.flush()
                    while True:
                        with host.cv:
                            host.cv.wait_for(lambda: len(host.events) > seen, timeout=0.5)
                            new, seen = host.events[seen:], len(host.events)
                        for e in new:
                            self.wfile.write(f"data: {json.dumps(e)}\n\n".encode())
                        self.wfile.flush()
                except (ConnectionError, OSError):
                    pass

        self.server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self.server.daemon_threads = True
        threading.Thread(target=self.server.serve_forever, daemon=True).start()

    def publish(self, topic, data, kind="patch"):
        with self.cv:
            self.events.append({"kind": kind, "topic": topic, "data": data})
            self.cv.notify_all()

    def later(self, seconds, topic, data):
        threading.Timer(seconds, lambda: self.publish(topic, data)).start()

    def client(self):
        r = fv.Renderer(self.server.server_address[1], "token")
        threading.Thread(target=r.events_loop, daemon=True).start()
        return r

    def close(self):
        self.server.shutdown()
        self.server.server_close()


class FvClient(unittest.TestCase):
    def setUp(self):
        self.host = FakeHost()
        self.r = self.host.client()

    def tearDown(self):
        self.r.running = False
        self.host.close()

    def names(self):
        return [n for n, _ in self.host.sent]

    def test_a_load_waits_for_its_job_and_the_add_ons_then_gives_the_prop(self):
        def load(args):
            # the figure's job ends, and the add-ons it set off run on a while after
            self.host.later(0.1, "jobs", {"1": {"state": "done", "prop": "p1"}, "2": {"state": "running"}})
            self.host.later(0.6, "jobs", {"2": {"state": "done"}})
            return {"job": 1}

        self.host.answers["load"] = load
        t = time.perf_counter()
        self.assertEqual(self.r.load("People/Mirel.duf"), "p1")
        self.assertGreater(time.perf_counter() - t, 0.5)
        self.assertEqual(self.host.sent, [("load", {"rel": "People/Mirel.duf"})])

    def test_a_failed_job_is_an_error(self):
        self.host.answers["wear"] = lambda args: (self.host.later(0.1, "jobs", {"4": {"state": "failed", "error": "no such file"}}), {"job": 4})[1]
        with self.assertRaisesRegex(RuntimeError, "no such file"):
            self.r.wear("p1", "Clothing/Nothing.duf")

    def test_a_refused_command_is_an_error(self):
        self.host.answers["morph.set"] = {"ok": False, "error": "no prop p9"}
        with self.assertRaisesRegex(RuntimeError, "morph.set: no prop p9"):
            self.r.set_dial("p9", "body_bs_Heavy", 0.4)

    def test_dials_and_bones_go_as_the_panel_sends_them(self):
        self.r.set_dial("p1", "body_bs_Heavy", 0.4)
        self.r.set_dial("p1", {"a": 1, "b": 0})
        self.r.pose("p1", {"l_upperarm/rotation/z": -60})
        self.r.ride("p2", "p1", "head")
        self.r.ride("p2")
        self.assertEqual(self.host.sent, [("morph.set", {"prop": "p1", "values": {"body_bs_Heavy": 0.4}}),
                                          ("morph.set", {"prop": "p1", "values": {"a": 1, "b": 0}}),
                                          ("pose.set", {"prop": "p1", "values": {"l_upperarm/rotation/z": -60}}),
                                          ("prop.set", {"prop": "p2", "parent": "p1", "bone": "head"}),
                                          ("prop.set", {"prop": "p2", "parent": None, "bone": None})])

    def test_an_undo_that_loads_a_prop_back_waits_for_it(self):
        self.host.answers["history.undo"] = lambda args: (self.host.later(0.2, "jobs", {"7": {"state": "done"}}), {"label": "Remove Mirel", "job": 7})[1]
        self.host.answers["history.redo"] = {"label": None}
        t = time.perf_counter()
        self.assertEqual(self.r.undo(), "Remove Mirel")
        self.assertGreater(time.perf_counter() - t, 0.15)
        self.assertIsNone(self.r.redo())

    def test_an_undo_with_problems_is_an_error(self):
        self.host.answers["history.undo"] = {"label": "Open scene", "problems": ["Hat: the file is gone"]}
        with self.assertRaisesRegex(RuntimeError, "Hat: the file is gone"):
            self.r.undo()

    def test_a_group_ends_even_when_its_body_fails(self):
        with self.assertRaises(ValueError):
            with self.r.group("Dress up"):
                self.r.set_dial("p1", "x", 1)
                raise ValueError
        self.assertEqual(self.names(), ["history.begin", "morph.set", "history.end"])
        self.assertEqual(self.host.sent[0][1], {"label": "Dress up"})

    def test_save_writes_the_scene_as_the_app_records_it(self):
        h = self.host
        h.topics["scene"] = {"order": ["p3", "p1"], "props": {
            "p1": {"kind": "figure", "name": "Mirel", "parent": None, "visible": True,
                   "transform": {"t": [0.123456789, 0, 0], "r": [0, 0.70710678118, 0, 0.70710678118], "e": [0, 90, 0], "s": [1, 1, 1]}},
            "p2": {"kind": "model", "name": "Chair", "parent": "p1", "bone": "head", "visible": False, "transform": {"t": [1, 0, 0], "r": [0, 0, 0, 1], "s": [2, 2, 2]}},
            "p3": {"kind": "camera", "name": "Camera 1", "parent": None, "visible": True, "transform": {"t": [0, 1, 3], "r": [0, 0, 0, 1], "s": [1, 1, 1]},
                   "camera": {"focalLength": 85}}}}
        h.topics["camera"] = {"position": [0, 1.6, 0.5], "target": [0, 1.6, 0], "focalLength": 85, "view": "p3",
                              "free": {"position": [0, 1, 3], "target": [0, 1, 0], "up": [0, 1, 0], "focalLength": 50}}
        h.topics["render"] = {"mode": "rtx", "skin": "volume"}
        h.topics["jobs"] = {}
        states = {"p1": {"source": {"rel": "People/Mirel.duf"}, "worn": [{"rel": "Hair/Bob.duf", "visible": True, "label": "Bob", "id": 3}],
                         "morphs": {"body_bs_Heavy": 0.4}, "pose": [{"bone": "l_upperarm", "kind": "rotation", "axis": "z", "value": -60}],
                         "materials": {"Head": {"bumpStrength": 0.5}}, "materialPresets": [], "eyes": None},
                  "p2": {"source": {"path": "C:/models/Chair.GLB"}, "materials": {}}}
        h.answers["scene.state"] = lambda args: states[args["prop"]]
        self.r = h.client()  # the topics as a new client gets them
        self.r.subdivision = 1
        for _ in range(50):
            if self.r.topic("scene"):
                break
            time.sleep(0.02)
        with tempfile.TemporaryDirectory() as d:
            doc = json.loads(self.r.save(Path(d) / "out" / "mirel.fvscene").read_text(encoding="utf-8"))
        self.assertEqual((doc["version"], doc["app"], doc["subdivision"]), (2, "Figure Viewer", 1))
        # the scene's order, then a prop the order leaves out
        self.assertEqual([p["id"] for p in doc["props"]], ["p3", "p1", "p2"])
        cam, mirel, chair = doc["props"]
        self.assertEqual(cam["camera"], {"focalLength": 85})
        self.assertNotIn("source", cam)
        self.assertEqual(mirel["transform"]["t"], [0.12346, 0, 0])
        self.assertEqual(mirel["transform"]["r"], [0, 0.7071068, 0, 0.7071068])
        self.assertEqual(mirel["source"], {"path": None, "rel": "People/Mirel.duf", "format": "duf"})
        f = mirel["figure"]
        self.assertEqual(f["worn"][0]["id"], 3)
        self.assertEqual(f["materials"], {"Head": {"edits": {"bumpStrength": 0.5}}})
        self.assertIsNone(f["eyes"])  # chosen: the character's own
        self.assertNotIn("skin", f)  # never chosen
        self.assertEqual((chair["parent"], chair["bone"], chair["visible"]), ("p1", "head", False))
        self.assertNotIn("bone", mirel)
        self.assertEqual(chair["transform"]["e"], [0, 0, 0])
        self.assertEqual(chair["source"]["format"], "glb")
        self.assertEqual(chair["model"], {"materials": {}})
        # looking through the camera prop; the free view where it was left, at the app's default lens
        self.assertEqual(doc["view"]["active"], "p3")
        self.assertEqual(doc["view"]["free"]["position"], [0, 1, 3])
        self.assertEqual(doc["view"]["free"]["lens"], {**fv.DEFAULT_LENS, "focalLength": 50})
        self.assertEqual(doc["render"], {"mode": "rtx", "rtxSkinMode": "volume"})
        # the lighting and the Render tab's options stay the app's
        self.assertNotIn("lighting", doc)
        self.assertNotIn("raster", doc)


if __name__ == "__main__":
    unittest.main()
