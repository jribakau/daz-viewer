// Loading plumbing shared by every loader: one LoadingManager per load whose URL modifier
// repairs broken texture paths (DAZ FBX exports reference absolute Windows paths), plus a
// post-pass that downsizes oversized textures before they reach the GPU.

import * as THREE from 'three/webgpu'
import { decodeTiff } from '../workers/decode'
import { FolderSource, type AssetSource } from '../ipc'
import { surfaceOf } from '../materials/surface'

export interface LoadContext {
  manager: THREE.LoadingManager
  /** Resolves once every item the manager started has finished or failed. */
  settled(): Promise<void>
  warnings: string[]
}

const IMAGE_RE = /\.(png|jpe?g|tiff?|bmp|tga|webp|exr|hdr)$/i

/** Load contexts with textures still on their way: what texturesSettled() waits for. */
const loading = new Set<LoadContext>()

/**
 * Resolves once every texture load started so far has finished or failed. A model is shown
 * before its textures arrive; whatever needs their pixels (the exports, the path tracer's
 * atlas) waits here first.
 */
export async function texturesSettled(): Promise<void> {
  await Promise.all([...loading].map((c) => c.settled()))
}

/** What a texture stands in for until its image arrives (see placeholderImage). */
export type PlaceholderKind = 'color' | 'normal' | 'data' | 'cutout'

const placeholders = new Map<PlaceholderKind, OffscreenCanvas>()

/**
 * A 1x1 image that draws like the material without the map, for a texture still loading:
 * colour maps a light grey, normal maps flat, other data maps white (the material's own factors
 * apply as they are), cutout maps transparent, so hair cards don't show as sheets. An unloaded
 * texture would otherwise sample zero: a black figure with a mirror finish and bent normals.
 * Null where there is no OffscreenCanvas (tests).
 */
export function placeholderImage(kind: PlaceholderKind): OffscreenCanvas | null {
  if (typeof OffscreenCanvas === 'undefined') return null
  let c = placeholders.get(kind)
  if (!c) {
    c = new OffscreenCanvas(1, 1)
    const g = c.getContext('2d')!
    g.fillStyle = { color: '#c8c8c8', normal: '#8080ff', data: '#ffffff', cutout: '#000000' }[kind]
    g.fillRect(0, 0, 1, 1)
    placeholders.set(kind, c)
  }
  return c
}

/** Gives `t` its placeholder until the real image arrives. */
export function setPlaceholder(t: THREE.Texture, kind: PlaceholderKind) {
  const img = placeholderImage(kind)
  if (!img) return
  t.image = img
  t.userData.placeholder = true
  t.needsUpdate = true
}

/** Whether `t` still shows its placeholder: its image never arrived, or not yet. */
export const isPlaceholder = (t: THREE.Texture) => !!t.userData.placeholder

/**
 * Readies a texture for the image that replaces its placeholder: the GPU copy of the 1x1 can't
 * take a larger image or another format, so it is created again.
 */
export function releasePlaceholder(t: THREE.Texture) {
  if (!t.userData.placeholder) return
  delete t.userData.placeholder
  t.dispose()
}

function baseName(url: string): string {
  const clean = decodeURIComponent(url.split(/[?#]/)[0])
  return clean.split(/[\\/]/).pop() ?? clean
}

// ------------------------------------------------------------------ image decoding

// Decodes run on the browser's image threads, several at once. Each holds its full-size pixels
// while it decodes, so the limit is on pixels in flight as well as count: about 1 GB of RGBA,
// i.e. fifteen 4K maps or three 8K ones together.
const MAX_DECODES = Math.max(6, Math.min(32, globalThis.navigator?.hardwareConcurrency ?? 6))
const MAX_DECODE_PIXELS = 256 * 1024 * 1024
let decoding = 0
let decodingPixels = 0
const decodeQueue: { pixels: number; start: () => void }[] = []

const fits = (pixels: number) => decoding === 0 || (decoding < MAX_DECODES && decodingPixels + pixels <= MAX_DECODE_PIXELS)

async function withDecodeSlot<T>(pixels: number, fn: () => Promise<T>): Promise<T> {
  // a waiting decode's slot is reserved by whoever wakes it
  if (decodeQueue.length || !fits(pixels)) await new Promise<void>((start) => decodeQueue.push({ pixels, start }))
  else {
    decoding++
    decodingPixels += pixels
  }
  try {
    return await fn()
  } finally {
    decoding--
    decodingPixels -= pixels
    // in order, so a large map waiting for room isn't starved by small ones
    while (decodeQueue.length && fits(decodeQueue[0].pixels)) {
      const next = decodeQueue.shift()!
      decoding++
      decodingPixels += next.pixels
      next.start()
    }
  }
}

/** Width and height from a PNG, JPEG, WebP or BMP header, or null when it can't tell. */
export function imageSize(b: Uint8Array): { width: number; height: number } | null {
  const dv = new DataView(b.buffer, b.byteOffset, b.byteLength)
  // PNG: IHDR is always the first chunk
  if (b.length >= 24 && b[0] === 0x89 && b[1] === 0x50 && b[2] === 0x4e && b[3] === 0x47) return { width: dv.getUint32(16), height: dv.getUint32(20) }
  // JPEG: walk the markers to the first start-of-frame
  if (b.length >= 4 && b[0] === 0xff && b[1] === 0xd8) {
    let i = 2
    while (i + 9 < b.length) {
      if (b[i] !== 0xff) return null
      const marker = b[i + 1]
      if (marker === 0xff) {
        i++
        continue
      }
      const len = dv.getUint16(i + 2)
      const sof = marker >= 0xc0 && marker <= 0xcf && marker !== 0xc4 && marker !== 0xc8 && marker !== 0xcc
      if (sof) return { height: dv.getUint16(i + 5), width: dv.getUint16(i + 7) }
      i += 2 + len
    }
    return null
  }
  // WebP: lossy (VP8), lossless (VP8L) and extended (VP8X)
  if (b.length >= 30 && b[0] === 0x52 && b[1] === 0x49 && b[8] === 0x57 && b[9] === 0x45) {
    const kind = String.fromCharCode(b[12], b[13], b[14], b[15])
    if (kind === 'VP8 ') return { width: dv.getUint16(26, true) & 0x3fff, height: dv.getUint16(28, true) & 0x3fff }
    if (kind === 'VP8L') {
      const bits = dv.getUint32(21, true)
      return { width: (bits & 0x3fff) + 1, height: ((bits >> 14) & 0x3fff) + 1 }
    }
    if (kind === 'VP8X') return { width: 1 + (b[24] | (b[25] << 8) | (b[26] << 16)), height: 1 + (b[27] | (b[28] << 8) | (b[29] << 16)) }
    return null
  }
  // BMP
  if (b.length >= 26 && b[0] === 0x42 && b[1] === 0x4d) return { width: Math.abs(dv.getInt32(18, true)), height: Math.abs(dv.getInt32(22, true)) }
  return null
}

/**
 * Decodes an image into an ImageBitmap no larger than `maxSize` on its long edge. Decoding runs
 * on the browser's image threads rather than the main thread, and when the header gives the size,
 * the image is scaled while it decodes, so the full-size pixels never reach JS.
 */
export async function decodeImage(bytes: ArrayBuffer, maxSize: number, mimeType?: string): Promise<ImageBitmap> {
  const opts: ImageBitmapOptions = { premultiplyAlpha: 'none', colorSpaceConversion: 'none' }
  const blob = new Blob([bytes], mimeType ? { type: mimeType } : undefined)
  const size = imageSize(new Uint8Array(bytes, 0, Math.min(bytes.byteLength, 64 * 1024)))
  // an unreadable header counts as a 4K map
  return withDecodeSlot(size ? size.width * size.height : 4096 * 4096, async () => {
    const long = size ? Math.max(size.width, size.height) : 0
    if (size && long > maxSize) {
      const s = maxSize / long
      return createImageBitmap(blob, { ...opts, resizeWidth: Math.max(1, Math.round(size.width * s)), resizeHeight: Math.max(1, Math.round(size.height * s)), resizeQuality: 'high' })
    }
    const bmp = await createImageBitmap(blob, opts)
    if (Math.max(bmp.width, bmp.height) <= maxSize) return bmp
    // header we couldn't read: scale the decoded bitmap
    const s = maxSize / Math.max(bmp.width, bmp.height)
    const out = await createImageBitmap(bmp, { ...opts, resizeWidth: Math.max(1, Math.round(bmp.width * s)), resizeHeight: Math.max(1, Math.round(bmp.height * s)), resizeQuality: 'high' })
    bmp.close()
    return out
  })
}

/**
 * Fetches a file through the manager (so the URL modifier and progress apply), then turns the
 * bytes into a texture. Returns the texture right away and fills it in later, like
 * THREE.TextureLoader, keeping the load pending until decoding finishes so callers awaiting
 * settled() see the image.
 */
abstract class BytesTextureLoader extends THREE.Loader<THREE.Texture> {
  constructor(
    manager: THREE.LoadingManager,
    protected maxSize: number,
  ) {
    super(manager)
  }

  protected abstract decode(bytes: ArrayBuffer, url: string): Promise<ImageBitmap>

  load(url: string, onLoad?: (t: THREE.Texture) => void, onProgress?: (e: ProgressEvent) => void, onError?: (e: unknown) => void): THREE.Texture {
    const texture = new THREE.Texture()
    const file = new THREE.FileLoader(this.manager)
    file.setResponseType('arraybuffer')
    file.setPath(this.path)
    const decodeKey = `${url}#decode`
    file.load(
      url,
      (buf) => {
        this.manager.itemStart(decodeKey)
        this.decode(buf as ArrayBuffer, url)
          .then((bmp) => {
            texture.image = bmp
            texture.needsUpdate = true
            onLoad?.(texture)
          })
          .catch((e) => {
            onError?.(e)
            this.manager.itemError(url)
          })
          .finally(() => this.manager.itemEnd(decodeKey))
      },
      onProgress,
      onError,
    )
    return texture
  }
}

/** PNG, JPEG, WebP and BMP, decoded off the main thread and capped at the load's max texture size. */
export class BitmapTextureLoader extends BytesTextureLoader {
  protected decode(bytes: ArrayBuffer) {
    return decodeImage(bytes, this.maxSize)
  }
}

/**
 * Browsers can't decode TIFF, which DAZ uses for many normal and bump maps. This decodes it in
 * JS, in a worker, into an ImageBitmap, so the texture behaves like any other image texture
 * (flipY, resizing).
 */
export class TiffTextureLoader extends BytesTextureLoader {
  protected decode(bytes: ArrayBuffer) {
    return decodeTiff(bytes, this.maxSize)
  }
}

// ------------------------------------------------------------------ compressed texture cache

const KTX2_ID = [0xab, 0x4b, 0x54, 0x58, 0x20, 0x32, 0x30, 0xbb, 0x0d, 0x0a, 0x1a, 0x0a]
const VK_FORMAT_BC7_UNORM = 145
const VK_FORMAT_BC7_SRGB = 146

interface CompressedLevels {
  width: number
  height: number
  mipmaps: { data: Uint8Array; width: number; height: number }[]
}

/** Reads the BC7 KTX2 files the Rust texture cache writes: no supercompression, levels in order. */
export function parseCachedKtx2(buf: ArrayBuffer): CompressedLevels {
  const b = new Uint8Array(buf)
  if (b.length < 80 || KTX2_ID.some((v, i) => b[i] !== v)) throw new Error('not a KTX2 file')
  const dv = new DataView(buf)
  const vkFormat = dv.getUint32(12, true)
  if (vkFormat !== VK_FORMAT_BC7_UNORM && vkFormat !== VK_FORMAT_BC7_SRGB) throw new Error(`unexpected KTX2 format ${vkFormat}`)
  if (dv.getUint32(44, true) !== 0) throw new Error('supercompressed KTX2')
  const width = dv.getUint32(20, true)
  const height = dv.getUint32(24, true)
  const count = dv.getUint32(40, true)
  const mipmaps = []
  for (let i = 0; i < count; i++) {
    const at = 80 + i * 24
    const offset = Number(dv.getBigUint64(at, true))
    const length = Number(dv.getBigUint64(at + 8, true))
    mipmaps.push({ data: new Uint8Array(buf, offset, length), width: Math.max(1, width >> i), height: Math.max(1, height >> i) })
  }
  return { width, height, mipmaps }
}

/** Where a texture loaded from the cache came from, for exporters that need the original image. */
interface CacheSource {
  url: string
  flipY: boolean
}

const cacheSources = new WeakMap<THREE.Texture, CacheSource>()

/**
 * Fills `texture` from the Rust compressed texture cache: BC7 with a full mip chain, cooked on
 * first use. Materials already hold the texture, so it becomes a CompressedTexture in place
 * rather than being replaced (its placeholder, if it has one, is released first). If the cache
 * can't produce the file, `fallback` loads the source image into it the usual way. Tracked by `manager`, so settled() waits for it. `onLoaded` gets
 * the size of the full cooked chain, which the URL's `max` may have trimmed.
 */
export function loadCachedTexture(
  manager: THREE.LoadingManager,
  texture: THREE.Texture,
  cachedUrl: string,
  source: CacheSource,
  fallback: (into: THREE.Texture) => void,
  onLoaded?: (full: { width: number; height: number }) => void,
) {
  manager.itemStart(cachedUrl)
  fetch(cachedUrl)
    .then(async (res) => {
      if (!res.ok) throw new Error(`${res.status} ${await res.text()}`)
      const levels = parseCachedKtx2(await res.arrayBuffer())
      const [fw, fh] = (res.headers.get('X-Texture-Size') ?? '').split('x').map(Number)
      releasePlaceholder(texture)
      const t = texture as THREE.Texture & { isCompressedTexture: boolean; mipmaps: CompressedLevels['mipmaps'] }
      // a CompressedTexture in full, so clone() (the path tracer's atlas copies textures) makes one too
      Object.setPrototypeOf(t, THREE.CompressedTexture.prototype)
      t.isCompressedTexture = true
      t.mipmaps = levels.mipmaps
      t.image = { width: levels.width, height: levels.height }
      t.format = THREE.RGBA_BPTC_Format
      // the cooker stored the rows the way flipY would have uploaded them
      t.flipY = false
      t.generateMipmaps = false
      t.minFilter = THREE.LinearMipmapLinearFilter
      t.needsUpdate = true
      cacheSources.set(texture, source)
      onLoaded?.(fw && fh ? { width: fw, height: fh } : { width: levels.width, height: levels.height })
    })
    .catch((e) => {
      // a missing file is reported by the fallback load like any other
      const msg = (e as Error).message ?? String(e)
      if (!msg.startsWith('404')) console.warn(`[texcache] ${source.url.split('/').pop()}: ${msg}; loading the source image`)
      fallback(texture)
    })
    .finally(() => manager.itemEnd(cachedUrl))
}

/**
 * An uncompressed copy of a texture that came from the cache, decoded from its source image, for
 * exporters that need pixels (glTF images, canvas compositing). Null for other textures.
 */
export async function sourceTexture(texture: THREE.Texture, maxSize: number): Promise<THREE.Texture | null> {
  const src = cacheSources.get(texture)
  if (!src) return null
  const res = await fetch(src.url)
  if (!res.ok) throw new Error(`${src.url.split('/').pop()}: HTTP ${res.status}`)
  const bytes = await res.arrayBuffer()
  const bmp = /\.tiff?$/i.test(src.url) ? await decodeTiff(bytes, maxSize) : await decodeImage(bytes, maxSize)
  const t = new THREE.Texture(bmp)
  t.name = texture.name
  t.colorSpace = texture.colorSpace
  t.flipY = src.flipY
  t.wrapS = texture.wrapS
  t.wrapT = texture.wrapT
  t.channel = texture.channel
  t.anisotropy = texture.anisotropy
  t.needsUpdate = true
  return t
}

/**
 * `primary` is the folder the model came from. `fallbacks` are searched by file name when a
 * texture isn't where the model says it is, e.g. the DAZ library's Runtime/Textures.
 * Images load as ImageBitmaps no larger than `maxTextureSize`.
 */
export function createLoadContext(
  primary: AssetSource,
  fallbacks: AssetSource[],
  onProgress?: (loaded: number, total: number) => void,
  maxTextureSize = 8192,
): LoadContext {
  const manager = new THREE.LoadingManager()
  const warnings: string[] = []
  let pending = 0
  let waiters: (() => void)[] = []
  const flush = () => {
    if (pending === 0) {
      loading.delete(ctx)
      const w = waiters
      waiters = []
      w.forEach((f) => f())
    }
  }

  manager.onStart = () => {}
  manager.itemStart = ((orig) => (url: string) => {
    pending++
    loading.add(ctx)
    orig.call(manager, url)
  })(manager.itemStart)
  manager.itemEnd = ((orig) => (url: string) => {
    pending--
    orig.call(manager, url)
    flush()
  })(manager.itemEnd)
  manager.onProgress = (_url, loaded, total) => onProgress?.(loaded, total)
  manager.addHandler(/\.tiff?$/i, new TiffTextureLoader(manager, maxTextureSize))
  // GLB-embedded images don't come through here; downsizeTextures() caps those after the load
  manager.addHandler(/\.(png|jpe?g|webp|bmp)$/i, new BitmapTextureLoader(manager, maxTextureSize))
  manager.onError = (url) => {
    const name = baseName(url)
    if (!warnings.some((w) => w.includes(name))) warnings.push(`Missing file: ${name}`)
  }

  manager.setURLModifier((url) => {
    if (url.startsWith('data:') || url.startsWith('blob:')) return url
    if (!IMAGE_RE.test(url.split(/[?#]/)[0])) return url

    // a path inside the model folder that actually exists: keep it
    if (primary instanceof FolderSource) {
      const rel = primary.relOf(url)
      if (rel !== null && primary.has(rel)) return url
    }

    const name = baseName(url)
    for (const src of [primary, ...fallbacks]) {
      const hit = src.findByName(name)
      if (hit) return hit
    }
    return url
  })

  const ctx: LoadContext = {
    manager,
    warnings,
    settled: () =>
      new Promise<void>((resolve) => {
        if (pending === 0) resolve()
        else waiters.push(resolve)
      }),
  }
  return ctx
}

const TEXTURE_KEYS = [
  'map',
  'normalMap',
  'bumpMap',
  'roughnessMap',
  'metalnessMap',
  'aoMap',
  'emissiveMap',
  'alphaMap',
  'specularMap',
  'clearcoatMap',
  'clearcoatNormalMap',
  'clearcoatRoughnessMap',
  'sheenColorMap',
  'sheenRoughnessMap',
  'transmissionMap',
  'thicknessMap',
  'specularIntensityMap',
  'specularColorMap',
  'iridescenceMap',
  'anisotropyMap',
  'displacementMap',
  'lightMap',
] as const

type NodeLike = { isNode?: boolean; isTextureNode?: boolean; value?: unknown; getChildren?: () => Iterable<NodeLike> }

const addTex = (found: Set<THREE.Texture>, t: THREE.Texture | null | undefined) => {
  if (t?.isTexture) found.add(t)
}

/**
 * Maps the material's Surface holds. The detail normal lives in a shader function's closure, so
 * the node walk never sees it, and a skin's translucency map is not copied onto a slot. Both are
 * tracked by the streamer from the moment they load.
 */
function addSurfaceTextures(found: Set<THREE.Texture>, material: THREE.Material) {
  const s = surfaceOf(material)
  if (!s) return
  addTex(found, s.base.map)
  addTex(found, s.opacity.map)
  addTex(found, s.normal?.map)
  addTex(found, s.bump?.map)
  addTex(found, s.glossy.roughness.map)
  addTex(found, s.dual?.lobe1.map)
  addTex(found, s.dual?.lobe2.map)
  addTex(found, s.metallic.map)
  addTex(found, s.emission?.color.map)
  addTex(found, s.translucency?.map)
  addTex(found, s.translucency?.subsurface?.scatterMap)
  addTex(found, s.detail?.map)
  addTex(found, s.detail?.weightMap)
  addTex(found, s.detail?.roughnessMap)
  addTex(found, s.makeup?.map)
  addTex(found, s.makeup?.weightMap)
}

/**
 * Textures a material samples: its map slots, textures in its node graph, and the maps on its
 * Surface. PBRSkin detail and makeup (weight and roughness maps included), a hair translucency
 * tint and a skin translucency map are among them. A map referenced twice is listed once.
 * Disposal walks this, so those maps leave the GPU and the streaming budget with the material.
 */
export function materialTextures(material: THREE.Material): THREE.Texture[] {
  const found = new Set<THREE.Texture>()
  const m = material as unknown as Record<string, unknown>
  for (const key of TEXTURE_KEYS) addTex(found, m[key] as THREE.Texture | null)
  const seen = new Set<NodeLike>()
  const walk = (n: NodeLike) => {
    if (seen.has(n)) return
    seen.add(n)
    if (n.isTextureNode && (n.value as THREE.Texture | undefined)?.isTexture) found.add(n.value as THREE.Texture)
    if (n.getChildren) for (const child of n.getChildren()) walk(child)
  }
  for (const [key, v] of Object.entries(m)) if (key.endsWith('Node') && (v as NodeLike | null)?.isNode) walk(v as NodeLike)
  addSurfaceTextures(found, material)
  return [...found]
}

export function forEachMaterial(root: THREE.Object3D, fn: (m: THREE.Material, mesh: THREE.Mesh) => void) {
  root.traverse((o) => {
    const mesh = o as THREE.Mesh
    if (!mesh.isMesh) return
    const mats = Array.isArray(mesh.material) ? mesh.material : [mesh.material]
    mats.forEach((m) => m && fn(m, mesh))
  })
}

/** The viewer registers this so an image replaced outside the streamer is drawn. */
let textureNotifier: (() => void) | null = null

/** `Viewer` subscribes; pass null when it closes. */
export function setTextureNotifier(fn: (() => void) | null) {
  textureNotifier = fn
}

/** A texture's pixels arrived or were replaced (no cache, a cache miss, or a downsize). */
export function notifyTextureChanged() {
  textureNotifier?.()
}

/**
 * Downsizes any texture larger than `maxSize` on its long edge, in place. Saves VRAM for both
 * renderers and keeps the path tracer's texture atlas small; DAZ ships 4K-8K maps.
 */
export async function downsizeTextures(root: THREE.Object3D, maxSize: number): Promise<number> {
  const seen = new Set<THREE.Texture>()
  forEachMaterial(root, (m) => materialTextures(m).forEach((t) => seen.add(t)))
  let resized = 0
  await Promise.all(
    [...seen].map(async (tex) => {
      const img = tex.image as { width?: number; height?: number } | null
      if (!img || !img.width || !img.height) return
      const long = Math.max(img.width, img.height)
      if (long <= maxSize) return
      const s = maxSize / long
      try {
        const bmp = await createImageBitmap(img as ImageBitmapSource, {
          resizeWidth: Math.max(1, Math.round(img.width * s)),
          resizeHeight: Math.max(1, Math.round(img.height * s)),
          resizeQuality: 'high',
        })
        tex.image = bmp
        tex.needsUpdate = true
        notifyTextureChanged()
        resized++
      } catch {
        // compressed or data textures can't be resized this way; leave them as they are
      }
    }),
  )
  return resized
}

/** Collects textures for disposal. */
export function disposeObject(root: THREE.Object3D) {
  const textures = new Set<THREE.Texture>()
  const materials = new Set<THREE.Material>()
  root.traverse((o) => {
    const mesh = o as THREE.Mesh
    if (mesh.geometry) mesh.geometry.dispose()
    if (mesh.isMesh) {
      const mats = Array.isArray(mesh.material) ? mesh.material : [mesh.material]
      mats.forEach((m) => m && materials.add(m))
    }
    const sk = (o as THREE.SkinnedMesh).skeleton
    if (sk) sk.dispose()
  })
  materials.forEach((m) => {
    materialTextures(m).forEach((t) => textures.add(t))
    m.dispose()
  })
  textures.forEach((t) => {
    const img = t.image as ImageBitmap | null
    if (img && typeof (img as ImageBitmap).close === 'function') (img as ImageBitmap).close()
    t.dispose()
  })
}
