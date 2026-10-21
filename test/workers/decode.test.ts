// Images decoded in the decode workers come back as three's loaders would make them on the page:
// HDR and EXR environments with the same pixels and texture settings, and TIFFs as bitmaps of the
// same pixels, scaled to the load's size limit.

import { afterEach, describe, expect, it, vi } from 'vitest'
import * as THREE from 'three/webgpu'
import { HDRLoader } from 'three/addons/loaders/HDRLoader.js'
import { EXRLoader } from 'three/addons/loaders/EXRLoader.js'
import { EXRExporter } from 'three/addons/exporters/EXRExporter.js'
import { decodeEnvironment, decodeTiff } from '../../src/lib/workers/decode'

const W = 64, H = 32

/** A sky gradient with a bright sun, RGBA floats. */
function sky(): Float32Array {
  const out = new Float32Array(W * H * 4)
  for (let y = 0; y < H; y++)
    for (let x = 0; x < W; x++) {
      const i = (y * W + x) * 4
      const sun = Math.exp(-((x - 20) ** 2 + (y - 8) ** 2) / 6) * 200
      out.set([0.3 + x / W + sun, 0.5 + y / H + sun, 0.9 + sun, 1], i)
    }
  return out
}

/** `px` as a Radiance file with run-length encoded scanlines. */
function hdrFile(px: Float32Array): ArrayBuffer {
  const head = new TextEncoder().encode(`#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y ${H} +X ${W}\n`)
  const out: number[] = [...head]
  for (let y = 0; y < H; y++) {
    const rgbe = new Uint8Array(W * 4)
    for (let x = 0; x < W; x++) {
      const i = (y * W + x) * 4
      const m = Math.max(px[i], px[i + 1], px[i + 2])
      const e = Math.ceil(Math.log2(m))
      for (let c = 0; c < 3; c++) rgbe[x * 4 + c] = Math.min(255, Math.floor((px[i + c] / 2 ** e) * 256))
      rgbe[x * 4 + 3] = e + 128
    }
    out.push(2, 2, W >> 8, W & 255)
    for (let c = 0; c < 4; c++) {
      out.push(W)
      for (let x = 0; x < W; x++) out.push(rgbe[x * 4 + c])
    }
  }
  return new Uint8Array(out).buffer
}

const SETTINGS = ['width', 'height', 'type', 'format', 'colorSpace', 'flipY', 'generateMipmaps', 'minFilter', 'magFilter', 'wrapS', 'wrapT', 'anisotropy'] as const
const settings = (t: THREE.DataTexture) => Object.fromEntries(SETTINGS.map((k) => [k, k === 'width' || k === 'height' ? t.image[k] : t[k]]))

afterEach(() => vi.unstubAllGlobals())

describe('decode workers', () => {
  it('make environments as three’s loaders do', async () => {
    const exr = (await new EXRExporter().parse(new THREE.DataTexture(sky(), W, H, THREE.RGBAFormat, THREE.FloatType), { type: THREE.HalfFloatType })) as Uint8Array
    const files = [
      { kind: 'hdr' as const, bytes: hdrFile(sky()), loader: new HDRLoader() },
      { kind: 'exr' as const, bytes: exr.slice().buffer, loader: new EXRLoader() },
    ]
    for (const { kind, bytes, loader } of files) {
      const want = loader.createDataTexture(bytes.slice(0))
      const got = await decodeEnvironment(bytes, kind)
      expect(got).toBeInstanceOf(THREE.DataTexture)
      expect(settings(got), kind).toEqual(settings(want))
      expect(got.image.data, kind).toEqual(want.image.data)
      // the sun is in there
      expect((want.image.data as Uint16Array).some((v) => THREE.DataUtils.fromHalfFloat(v) > 50)).toBe(true)
    }
  })

  it('turns a TIFF into a bitmap of its pixels, scaled to the size limit', async () => {
    // no ImageData or createImageBitmap under Node: stand-ins that record what they were given
    class FakeImageData {
      constructor(
        public data: Uint8ClampedArray,
        public width: number,
        public height: number,
      ) {}
    }
    const made: { image: FakeImageData; opts: ImageBitmapOptions }[] = []
    vi.stubGlobal('ImageData', FakeImageData)
    vi.stubGlobal('createImageBitmap', async (image: FakeImageData, opts: ImageBitmapOptions) => {
      made.push({ image, opts })
      return { width: opts.resizeWidth ?? image.width, height: opts.resizeHeight ?? image.height }
    })
    const { TIFFLoader } = await import('three/addons/loaders/TIFFLoader.js')
    const tif = tiffFile(40, 20)
    const ref = new TIFFLoader().parse(tif.slice(0))
    const full = await decodeTiff(tif.slice(0), 4096)
    expect([full.width, full.height]).toEqual([40, 20])
    expect(Array.from(made[0].image.data)).toEqual(Array.from(ref.data!))
    expect(made[0].opts.premultiplyAlpha).toBe('none')
    const small = await decodeTiff(tif.slice(0), 10)
    expect([small.width, small.height]).toEqual([10, 5])
    expect(made[1].opts.resizeQuality).toBe('high')
  })
})

/** An uncompressed 8-bit RGB TIFF of a w x h gradient. */
function tiffFile(w: number, h: number): ArrayBuffer {
  const pixels = new Uint8Array(w * h * 3).map((_, i) => (i * 7) % 256)
  const entries: [number, number, number, number][] = [
    [256, 3, 1, w], // width
    [257, 3, 1, h], // height
    [258, 3, 1, 8], // bits per sample (one value read for all three)
    [259, 3, 1, 1], // no compression
    [262, 3, 1, 2], // RGB
    [273, 4, 1, 0], // strip offset, filled below
    [277, 3, 1, 3], // samples per pixel
    [278, 3, 1, h], // rows per strip
    [279, 4, 1, pixels.length], // strip bytes
  ]
  const ifd = 8, dataAt = ifd + 2 + entries.length * 12 + 4
  entries[5][3] = dataAt
  const buf = new ArrayBuffer(dataAt + pixels.length)
  const dv = new DataView(buf)
  dv.setUint16(0, 0x4949)
  dv.setUint16(2, 42, true)
  dv.setUint32(4, ifd, true)
  dv.setUint16(ifd, entries.length, true)
  entries.forEach(([tag, type, count, value], k) => {
    const o = ifd + 2 + k * 12
    dv.setUint16(o, tag, true)
    dv.setUint16(o + 2, type, true)
    dv.setUint32(o + 4, count, true)
    if (type === 3) dv.setUint16(o + 8, value, true)
    else dv.setUint32(o + 8, value, true)
  })
  new Uint8Array(buf, dataAt).set(pixels)
  return buf
}
