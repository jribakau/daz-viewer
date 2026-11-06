"""The renderer drawn from the command line, for the scripts that measure its images (golden-gate.py,
noise-vs-reference.py): a few fixed views, how they are drawn, and the files they come back in.

A headless run reads no saved settings, so the code's defaults and COMMON are all a view depends on.
It ends once its samples are in and no image is still decoding, so two runs of one build give the
same bits. The Python standard library only.
"""

import array
import struct
import subprocess
import time
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
EXE = ROOT / "native" / "vk_gltf_renderer" / "_bin" / "Release" / "vk_gltf_renderer.exe"

# What every view is drawn with: the app's walk (rtx.ts sends ptVolumeDiffuseExit), and nothing that
# depends on timing or on a denoiser. The ray tracing pipeline, as the app runs. A photographed dome,
# not the default physical sky: two runs of one build under the sky differed in every pixel (by about
# 0.6% rms, where the sky lights the edges most), and its bake took a minute of each run.
DOME = ROOT / "samples" / "hdri" / "brown_photostudio_02_2k.hdr"
COMMON = ["--ptTechnique", "1", "--dlssEnable", "0", "--optixEnable", "0", "--oidnEnable", "0", "--ptAdaptiveStop", "0",
          "--ptVolumeDiffuseExit", "1", "--ptCameraMedium", "0", "--envSystem", "1", "--hdrfile", str(DOME)]

# name, scene (from the repository), what it is there for
VIEWS = [
    ("helmet", "samples/khronos/DamagedHelmet.glb", "textures, normal maps, emission, metal"),
    ("chair", "samples/khronos/SheenChair.glb", "sheen, fabric"),
    ("alpha", "samples/khronos/AlphaBlendModeTest.glb", "blended and masked cutouts"),
    ("mirel", "samples/khronos/Mirel.glb", "a DAZ figure: skin, eyes, hair"),
]


def views(only=None):
    """The views, or those named in `only` (comma-separated)."""
    return [v for v in VIEWS if not only or v[0] in only.split(",")]


def flags(settings):
    """["--name", "value", ...] from ["name=value", ...]"""
    out = []
    for s in settings:
        name, _, value = s.partition("=")
        out += [f"--{name}", value]
    return out


def render(exe, scene, out_path, size, samples, extra=(), output_samples=None, timeout=1800):
    """Draw `scene` headless to out_path (.pfm: every bit of the floats). With output_samples, also
    <stem>_<n>spp<ext> at each of those counts. Returns the seconds the run took."""
    cmd = [str(exe), "--headless", "--size", str(size[0]), str(size[1]), "--scenefile", str(ROOT / scene), *COMMON, *extra,
           "--frames", "0", "--ptMaxSamples", str(samples), "--output", str(out_path)]
    if output_samples:
        cmd += ["--outputSamples", ",".join(str(n) for n in output_samples)]
    t0 = time.monotonic()
    result = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout)
    if result.returncode != 0 or not Path(out_path).exists():
        print(result.stdout[-2000:], result.stderr[-2000:])
        raise RuntimeError(f"render failed: {' '.join(cmd)}")
    return time.monotonic() - t0


def read_pfm(path):
    """(width, height, the floats as bytes), from a PF (RGB) file as the renderer writes it: rows bottom first."""
    data = Path(path).read_bytes()
    parts, at = [], 0
    while len(parts) < 4:  # PF, width, height, scale: whitespace-separated, one whitespace after the scale
        while data[at:at + 1].isspace():
            at += 1
        end = at
        while not data[end:end + 1].isspace():
            end += 1
        parts.append(data[at:end].decode())
        at = end
    at += 1
    if parts[0] != "PF":
        raise ValueError(f"{path}: not an RGB float map ({parts[0]})")
    width, height = int(parts[1]), int(parts[2])
    pixels = data[at:]
    if len(pixels) != width * height * 12:
        raise ValueError(f"{path}: {len(pixels)} bytes of pixels for {width}x{height}")
    return width, height, pixels


def floats(pixels):
    a = array.array("f")
    a.frombytes(pixels)  # little-endian (scale -1), as this machine is
    return a


def write_png(path, width, height, rgb):
    """An 8-bit RGB PNG from rows top first (rgb: bytes, 3 a pixel)."""
    raw = b"".join(b"\0" + rgb[y * width * 3:(y + 1) * width * 3] for y in range(height))

    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body) & 0xFFFFFFFF)

    Path(path).write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
                           + chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b""))


def display(value):
    """A linear value as a byte, for a map's background: Reinhard, then gamma 2.2."""
    v = max(0.0, value)
    return int(255 * min(1.0, (v / (1 + v)) ** (1 / 2.2)))


def gpu_busy():
    """The GPU's utilisation in percent, None when nvidia-smi can't say: timings need it idle."""
    try:
        out = subprocess.run(["nvidia-smi", "--query-gpu=utilization.gpu", "--format=csv,noheader,nounits"], capture_output=True,
                             text=True, timeout=10).stdout
        return int(out.split()[0])
    except Exception:
        return None
