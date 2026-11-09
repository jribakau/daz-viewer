"""Measures Genesis 9's expression units as MediaPipe's face points see them, for face capture's
landmark fit (src/lib/faceFit.ts, docs/face-capture.md), and writes public/models/face_units.json.

    python -I scripts/face-units.py render --mediapipe <dir> --out <work dir>
    python -I scripts/face-units.py build --mediapipe <dir> --out <work dir>

`render` renders, headless (scripts/fv.py: the renderer and texserve built), Elena 9's face at rest
and with each unit at 1, then a set of characters' resting faces, each framed on the face by a wide
render first. `build` reads every render's 478 points with MediaPipe's Face Landmarker (the app's
model, public/models/face_landmarker.task), aligns them onto MediaPipe's canonical face by its own
steady points, and writes each unit's movement (its two sides made mirror images of each other),
the ways the characters' resting faces differ (their main components), and a resting face to read
against: the canonical face, an average of real faces, with its lips closed.

<dir> holds the mediapipe Python package (pip install mediapipe==0.10.21 --target <dir>).
"""

import argparse
import json
import struct
import sys
import time
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
MODEL = REPO / "public" / "models" / "face_landmarker.task"
OUT_JSON = REPO / "public" / "models" / "face_units.json"
UNIT_FIGURE = "People/Genesis 9/Characters/Elena 9.duf"
CHARACTERS = ["Elena 9", "Fabrice for Genesis 9", "Ty for Genesis 9", "Victoria 9", "Mirel", "Amala for Genesis 9", "Deva9", "Jenny 9",
              "Laura for Genesis 9", "Leyla 9", "Mia 9", "RKS Ali 9", "Scarla 9", "Kat for Genesis 9"]

# The fit's units: the tracker's value each stands for (or one of Genesis 9's that ARKit lacks), the
# Genesis 9 dial that makes it, and what using it costs against the others. Left out: the nose's
# sneer and the jaw's forward push, which move MediaPipe's points too little to read.
SIDED = {
    "browDown": "facs_bs_BrowDown", "browInnerUp": "facs_bs_BrowInnerUp", "browOuterUp": "facs_bs_BrowOuterUp", "browSqueeze": "facs_bs_BrowSqueeze",
    "cheekSquint": "facs_bs_CheekSquint", "cheekPuff": "facs_bs_CheekPuff", "eyeBlink": "facs_bs_EyeBlink", "eyeSquint": "facs_bs_EyeSquint",
    "eyeWide": "facs_ctrl_EyeWide", "mouthDimple": "facs_bs_MouthDimple", "mouthFrown": "facs_bs_MouthFrown", "mouthLowerDown": "facs_bs_MouthLowerDown",
    "mouthPress": "facs_ctrl_MouthPress", "mouthSmile": "facs_bs_MouthSmile", "mouthStretch": "facs_bs_MouthStretch", "mouthUpperUp": "facs_bs_MouthUpperUp",
    "noseSneerUpper": "facs_bs_NoseSneerUpper",
}
SINGLE = {
    "jawOpen": "facs_bs_JawOpen", "jawLeft": "facs_bs_JawLeft", "jawRight": "facs_bs_JawRight", "mouthFunnel": "facs_ctrl_MouthFunnel",
    "mouthPucker": "facs_ctrl_MouthPucker", "mouthLeft": "facs_bs_MouthLeft", "mouthRight": "facs_bs_MouthRight", "mouthRollLower": "facs_ctrl_MouthRollLower",
    "mouthRollUpper": "facs_ctrl_MouthRollUpper", "mouthShrugLower": "facs_ctrl_MouthShrugLower", "mouthShrugUpper": "facs_ctrl_MouthShrugUpper",
}
# seldom made in earnest, and alike in their movement to a common unit
RARE = ("mouthFunnel", "mouthPucker", "mouthRoll", "mouthLeft", "mouthRight", "jawLeft", "jawRight", "mouthDimple", "cheekPuff", "mouthShrugUpper")
RARE_COST = 5.0
FIT = {"depthWeight": 0.3, "shapeLimit": 3, "shapeCost": 1, "unitCost": 0.03, "sideTie": 0.5, "unitLimit": 2}
SHAPES = 4


def units():
    out = {}
    for stem, dial in SIDED.items():
        for side in ("Left", "Right"):
            out[stem + side] = {dial + side: 1}
    for name, dial in SINGLE.items():
        out[name] = {dial: 1}
    return out


# --- render


def render(args):
    sys.path.insert(0, str(REPO / "scripts"))
    sys.path.insert(0, args.mediapipe)
    import fv

    detect = landmarker()
    out = Path(args.out)
    (out / "units").mkdir(parents=True, exist_ok=True)
    (out / "rests").mkdir(parents=True, exist_ok=True)

    def done(s):
        st = s.cmd("render.status")
        return not st.get("texturesCooking") and (st.get("converged") or (st.get("still") is False and st.get("complete")))

    def still(s, path):
        time.sleep(0.3)
        t0 = time.monotonic()
        while not done(s) and time.monotonic() - t0 < 300:
            time.sleep(0.1)
        s.cmd("render.save", {"path": Path(path).resolve().as_posix()})

    # metres a pixel at the frame's middle, 1024 square: 85 mm at 0.7 m, and 50 mm at 1.5 m
    close = 0.000262
    wide = close * (1.5 / 0.7) * (85 / 50)

    def face_row(path):
        pts = detect(path)
        return None if pts is None else (pts[168][1] + pts[1][1]) / 2  # the nose, in pixels down

    def frame(s, path):
        y = 1.4
        s.cmd("camera.goto", {"position": [0, y, 1.5], "target": [0, y, 0], "up": [0, 1, 0], "focalLength": 50})
        still(s, path)
        row = face_row(path)
        if row is None:
            raise RuntimeError(f"no face in the wide view {path}")
        y -= (row - 512) * wide
        for _ in range(2):
            s.cmd("camera.goto", {"position": [0, y, 0.7], "target": [0, y, 0], "up": [0, 1, 0], "focalLength": 85})
            still(s, path)
            row = face_row(path)
            if row is None or abs(row - 512) < 20:
                break
            y -= (row - 512) * close

    with fv.Session(size=(1024, 1024)) as s:
        figure = s.load(UNIT_FIGURE)
        frame(s, out / "units" / "rest.png")
        last = {}
        for name, dials in units().items():
            s.set_dial(figure, {**{k: 0 for k in last}, **dials})
            last = dials
            still(s, out / "units" / f"{name}.png")
            print(name, flush=True)
        for c in CHARACTERS:
            s.cmd("scene.clear")
            s.load(f"People/Genesis 9/Characters/{c}.duf")
            frame(s, out / "rests" / f"{c}.png")
            print(c, flush=True)


# --- build


def landmarker():
    import mediapipe as mp
    from mediapipe.tasks.python import BaseOptions
    from mediapipe.tasks.python.vision import FaceLandmarker, FaceLandmarkerOptions, RunningMode

    lm = FaceLandmarker.create_from_options(FaceLandmarkerOptions(base_options=BaseOptions(model_asset_path=str(MODEL)), running_mode=RunningMode.IMAGE, num_faces=1))

    def detect(path):
        im = mp.Image.create_from_file(str(path))
        r = lm.detect(im)
        if not r.face_landmarks:
            return None
        # pixels, as the app reads them: x right, y down, z over the width
        return [(p.x * im.width, p.y * im.height, p.z * im.width) for p in r.face_landmarks[0]]

    return detect


def _varint(b, i):
    v = s = 0
    while True:
        c = b[i]
        i += 1
        v |= (c & 0x7F) << s
        s += 7
        if c < 0x80:
            return v, i


def _fields(b):
    i, out = 0, []
    while i < len(b):
        key, i = _varint(b, i)
        f, t = key >> 3, key & 7
        if t == 0:
            v, i = _varint(b, i)
        elif t == 1:
            v, i = b[i:i + 8], i + 8
        elif t == 2:
            n, i = _varint(b, i)
            v, i = b[i:i + n], i + n
        elif t == 5:
            v, i = b[i:i + 4], i + 4
        else:
            raise ValueError(t)
        out.append((f, t, v))
    return out


def canonical():
    """MediaPipe's canonical face (cm, y up, z toward the viewer) and its Procrustes basis, from the
    model's geometry_pipeline_metadata_landmarks.binarypb: field 1 the mesh (its vertex_buffer, 5
    floats a vertex), field 2 the basis' weighted points."""
    import zipfile
    import numpy as np

    with zipfile.ZipFile(MODEL) as z:
        meta = z.read("geometry_pipeline_metadata_landmarks.binarypb")
    basis, floats = [], []
    for f, t, v in _fields(meta):
        if f == 2:
            d = {ff: vv for ff, tt, vv in _fields(v)}
            basis.append((d.get(1, 0), struct.unpack("<f", d[2])[0] if 2 in d else 0.0))
        if f == 1:
            for ff, tt, vv in _fields(v):
                if ff == 3 and tt == 5:
                    floats.append(struct.unpack("<f", vv)[0])
    mesh = np.array(floats).reshape(-1, 5)[:468, :3]
    return mesh, np.array([b[0] for b in basis]), np.array([b[1] for b in basis])


# the lips, upper and lower, ring by ring from the mouth's inside out, each upper point over its lower one
LIP_RINGS = [
    ([78, 191, 80, 81, 82, 13, 312, 311, 310, 415, 308], [78, 95, 88, 178, 87, 14, 317, 402, 318, 324, 308]),
    ([62, 183, 42, 41, 38, 12, 268, 271, 272, 407, 292], [62, 96, 89, 179, 86, 15, 316, 403, 319, 325, 292]),
    ([76, 184, 74, 73, 72, 11, 302, 303, 304, 408, 306], [76, 77, 90, 180, 85, 16, 315, 404, 320, 307, 306]),
]


def closed_lips(face):
    """The canonical face's lips are parted 5 mm at the middle: each ring's upper and lower points
    move toward each other by the inner ring's gap there, half each."""
    f = face.copy()
    up, lo = LIP_RINGS[0]
    gap = [face[u, 1] - face[l, 1] for u, l in zip(up, lo)]
    for ring_up, ring_lo in LIP_RINGS:
        for i, (u, l) in enumerate(zip(ring_up, ring_lo)):
            if u != l:
                f[u, 1] -= gap[i] / 2
                f[l, 1] += gap[i] / 2
    return f


def build(args):
    sys.path.insert(0, args.mediapipe)
    import numpy as np

    canon, ids, weights = canonical()
    detect = landmarker()
    out = Path(args.out)

    def aligned(path):
        pts = detect(path)
        if pts is None:
            raise RuntimeError(f"no face in {path}")
        P = np.array([(x, -y, -z) for x, y, z in pts[:468]])
        Q = canon
        W = weights / weights.sum()
        mp_, mq = (W[:, None] * P[ids]).sum(0), (W[:, None] * Q[ids]).sum(0)
        Pc, Qc = P[ids] - mp_, Q[ids] - mq
        U, S, Vt = np.linalg.svd((W[:, None] * Pc).T @ Qc)
        D = np.diag([1, 1, np.sign(np.linalg.det(Vt.T @ U.T))])
        R = Vt.T @ D @ U.T
        s = (S * np.diag(D)).sum() / (W[:, None] * Pc ** 2).sum()
        return (s * (R @ (P - mp_).T)).T + mq

    rest = aligned(out / "units" / "rest.png")
    names = list(units())
    delta = {n: aligned(out / "units" / f"{n}.png") - rest for n in names}
    # a unit's two sides as mirror images, and a middle one even: the render's small unevenness out
    mirror = np.array([np.argmin(((canon - canon[i] * [-1, 1, 1]) ** 2).sum(1)) for i in range(468)])
    flip = lambda d: d[mirror] * [-1, 1, 1]
    for n in names:
        partner = n[:-4] + "Right" if n.endswith("Left") else n[:-5] + "Left" if n.endswith("Right") else None
        if partner in delta and n.endswith("Left"):
            l, r = delta[n], delta[partner]
            delta[n], delta[partner] = (l + flip(r)) / 2, (r + flip(l)) / 2
        elif partner is None:
            delta[n] = (delta[n] + flip(delta[n])) / 2

    rests = np.stack([aligned(p).reshape(-1) for p in sorted((out / "rests").glob("*.png"))])
    sw = np.tile([1, 1, np.sqrt(FIT["depthWeight"])], 468)
    U, S, Vt = np.linalg.svd((rests - rests.mean(0)) * sw, full_matrices=False)
    shapes = (Vt[:SHAPES] / sw) * (S[:SHAPES] / np.sqrt(len(rests)))[:, None]

    r4 = lambda a: [round(float(x), 3) for x in np.asarray(a).reshape(-1)]
    doc = {
        "version": 1,
        "basis": {"ids": [int(i) for i in ids], "weights": r4(weights), "points": r4(canon[ids])},
        "ids": list(range(468)),
        "rest": r4(closed_lips(canon)),
        **FIT,
        "units": [{"name": n, "delta": r4(delta[n]), "cost": RARE_COST if n.startswith(RARE) else 1} for n in names],
        "shapes": [r4(s) for s in shapes],
    }
    OUT_JSON.write_text(json.dumps(doc, separators=(",", ":")), encoding="utf-8")
    print(f"{OUT_JSON}: {len(names)} units, {len(shapes)} face shapes from {len(rests)} characters, {OUT_JSON.stat().st_size // 1024} KB")


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("step", choices=["render", "build"])
    ap.add_argument("--mediapipe", required=True, help="a folder holding the mediapipe package")
    ap.add_argument("--out", required=True, help="the work folder the renders go to")
    a = ap.parse_args()
    render(a) if a.step == "render" else build(a)
