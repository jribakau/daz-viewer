// Turns the current viewer scene into what the native RTX renderer (vk_gltf_renderer) loads: a
// GLB for the model, floor and sun, a Radiance .hdr when the environment is the built-in studio,
// and renderer parameters for camera, exposure and environment.
//
// The live scene is never modified permanently: export materials are swapped in for the duration
// of GLTFExporter.parseAsync and swapped back afterwards. GLTFExporter writes geometry, skinning
// and animation; a DAZ surface's material is written from its Surface (gltf.ts) by the plugin
// below, which resolves the texture slots it asks for into images. Materials from other formats
// go through the stock conversion.
//
// Every exported node, material and mesh primitive carries `extras.fvId`, the uuid of the viewer
// object it came from (for a primitive: its geometry). Live edits (sync.ts) address them by it.
//
// For the RTX renderer, textures from the compressed cache aren't decoded and re-encoded: the
// glTF points at their cooked BC7 KTX2 files (KHR_texture_basisu), which the renderer reads from
// disk. Their rows are stored bottom-up, as GLTFExporter writes a flipY texture's image, so the
// file is used as is. Where GLTFExporter would convert pixels, the cooker keeps a converted
// variant instead: normal maps with green inverted (meshes without tangents), roughness maps as
// metallic-roughness, bump maps as normal maps. Only merges of two images (alpha into base colour,
// separate metalness and roughness maps) decode the source images.

import * as THREE from 'three/webgpu'
import { GLTFExporter, type GLTFExporterPlugin, type GLTFWriter } from 'three/addons/exporters/GLTFExporter.js'
import { decompress } from 'three/addons/utils/WebGPUTextureUtils.js'
import { prepareMaterial } from './material'
import { forGlb, surfaceFor, toGltf, type GltfMaterial, type SlotInfo, type TextureSlot } from './gltf'
import type { Surface } from '../materials/surface'
import type { MakeupLayer } from '../materials/layers'
import { physicalEmission } from '../loaders/dson/emission'
import type { Viewer, ToneMap } from '../viewer/Viewer'
import type { LightingState } from '../viewer/Lighting'
import { sourceTexture } from '../viewer/Textures'
import { cachedKtx2, cookedBytes, isStreamed, type CookedVariant } from '../viewer/TextureStreamer'

export { setSkinMode, type SkinMode } from './gltf'

// ------------------------------------------------------------------ materials

/** glTF has no separate alpha map: bake `alphaMap` (green channel) into the base colour's alpha. */
async function mergeAlpha(color: THREE.Texture | null, alpha: THREE.Texture): Promise<THREE.Texture> {
  const aImg = alpha.image as CanvasImageSource & { width: number; height: number }
  const cImg = color?.image as (CanvasImageSource & { width: number; height: number }) | undefined
  const w = Math.max(aImg.width, cImg?.width ?? 0)
  const h = Math.max(aImg.height, cImg?.height ?? 0)
  const canvas = new OffscreenCanvas(w, h)
  const g = canvas.getContext('2d', { willReadFrequently: true })!
  // three's flipY convention differs per loader; draw both the same way so they stay aligned
  if (cImg) g.drawImage(cImg, 0, 0, w, h)
  else {
    g.fillStyle = '#ffffff'
    g.fillRect(0, 0, w, h)
  }
  const rgb = g.getImageData(0, 0, w, h)
  g.clearRect(0, 0, w, h)
  g.drawImage(aImg, 0, 0, w, h)
  const a = g.getImageData(0, 0, w, h)
  for (let i = 0; i < rgb.data.length; i += 4) rgb.data[i + 3] = a.data[i + 1]
  g.putImageData(rgb, 0, 0)
  const tex = new THREE.Texture(canvas.transferToImageBitmap())
  tex.colorSpace = THREE.SRGBColorSpace
  tex.flipY = color ? color.flipY : alpha.flipY
  tex.wrapS = (color ?? alpha).wrapS
  tex.wrapT = (color ?? alpha).wrapT
  tex.channel = (color ?? alpha).channel
  tex.userData.mimeType = 'image/png'
  tex.needsUpdate = true
  return tex
}

/** Slope per unit of height difference between neighbouring texels; the same as texcache.rs. */
const BUMP_NORMAL_SLOPE = 10

/**
 * A normal map from a bump map's pixels, for textures the cooker doesn't serve. The same
 * derivation as texcache.rs `bump_to_normal`: in file orientation, the normal leans away from
 * rising height, in glTF's convention for a mesh without tangents (three's derivative frame with
 * green inverted). Keeps the bump map's flipY, so GLTFExporter writes the image the same way up
 * as the cooker. Null when the image has no drawable pixels.
 */
function bumpToNormal(bump: THREE.Texture): THREE.Texture | null {
  const img = bump.image as (CanvasImageSource & { width: number; height: number; data?: unknown }) | null
  if (!img || img.data !== undefined || !(img.width > 0) || !(img.height > 0)) return null
  const w = img.width, h = img.height
  const canvas = new OffscreenCanvas(w, h)
  const g = canvas.getContext('2d', { willReadFrequently: true })!
  g.drawImage(img, 0, 0, w, h)
  const px = g.getImageData(0, 0, w, h)
  const d = px.data
  const height = new Float32Array(w * h)
  for (let i = 0; i < w * h; i++) height[i] = (d[i * 4] * 0.299 + d[i * 4 + 1] * 0.587 + d[i * 4 + 2] * 0.114) / 255
  const sy = bump.flipY ? -1 : 1
  for (let y = 0; y < h; y++) {
    const y0 = (y + h - 1) % h, y1 = (y + 1) % h
    for (let x = 0; x < w; x++) {
      const x0 = (x + w - 1) % w, x1 = (x + 1) % w
      const nx = -(height[y * w + x1] - height[y * w + x0]) * 0.5 * BUMP_NORMAL_SLOPE
      const ny = sy * (height[y1 * w + x] - height[y0 * w + x]) * 0.5 * BUMP_NORMAL_SLOPE
      const len = Math.hypot(nx, ny, 1)
      const o = (y * w + x) * 4
      d[o] = Math.round(((nx / len) * 0.5 + 0.5) * 255)
      d[o + 1] = Math.round(((ny / len) * 0.5 + 0.5) * 255)
      d[o + 2] = Math.round(((1 / len) * 0.5 + 0.5) * 255)
      d[o + 3] = 255
    }
  }
  g.putImageData(px, 0, 0)
  const tex = new THREE.Texture(canvas.transferToImageBitmap())
  tex.colorSpace = THREE.NoColorSpace
  tex.flipY = bump.flipY
  tex.wrapS = bump.wrapS
  tex.wrapT = bump.wrapT
  tex.channel = bump.channel
  tex.needsUpdate = true
  return tex
}

/** Whether a texture's image can be drawn on a canvas (not GPU-compressed levels or raw data). */
const drawable = (img: unknown): img is CanvasImageSource =>
  img instanceof ImageBitmap || img instanceof HTMLImageElement || img instanceof HTMLCanvasElement || img instanceof OffscreenCanvas

/** A texture's pixels at `w` x `h`, drawn as mergeAlpha draws them, or null without a drawable image. */
function pixelsOf(t: THREE.Texture | null, w: number, h: number): Uint8ClampedArray<ArrayBuffer> | null {
  const img = t?.image
  if (!drawable(img)) return null
  const canvas = new OffscreenCanvas(w, h)
  const g = canvas.getContext('2d', { willReadFrequently: true })!
  g.drawImage(img, 0, 0, w, h)
  return g.getImageData(0, 0, w, h).data
}

const SRGB_TO_LINEAR = Float32Array.from({ length: 256 }, (_, i) => THREE.ColorManagement.colorSpaceToWorking(new THREE.Color(i / 255, 0, 0), THREE.SRGBColorSpace).r)
const linearToSrgb8 = (v: number) => Math.round(THREE.MathUtils.clamp(v <= 0.0031308 ? 12.92 * v : 1.055 * Math.pow(v, 1 / 2.4) - 0.055, 0, 1) * 255)

/**
 * PBRSkin's makeup baked into the base colour, as the real-time view blends it (layers.ts): the
 * colour times its map, mixed in linear light towards the makeup colour times its map by the
 * weight times its mask. glTF has one base colour. The material's colour factor is baked in, so
 * the result goes with a white factor. Plain colours with no maps give a colour and no texture.
 */
function bakeMakeup(base: THREE.Texture | null, color: THREE.Color, mk: MakeupLayer, mkMap: THREE.Texture | null, mkWeight: THREE.Texture | null): { map: THREE.Texture | null; color: THREE.Color } {
  const sized = [base, mkMap, mkWeight].map((t) => t?.image as { width?: number; height?: number } | undefined).filter((i) => drawable(i) && (i!.width ?? 0) > 0)
  if (!sized.length) return { map: null, color: color.clone().lerp(mk.color, mk.weight) }
  const w = Math.max(...sized.map((i) => i!.width!))
  const h = Math.max(...sized.map((i) => i!.height!))
  const b = pixelsOf(base, w, h), p = pixelsOf(mkMap, w, h), k = pixelsOf(mkWeight, w, h)
  const out = new ImageData(w, h)
  const d = out.data
  const lut = SRGB_TO_LINEAR
  for (let i = 0; i < d.length; i += 4) {
    const wt = k ? (k[i] / 255) * mk.weight : mk.weight
    for (let c = 0; c < 3; c++) {
      const from = (b ? lut[b[i + c]] : 1) * (c === 0 ? color.r : c === 1 ? color.g : color.b)
      const to = (p ? lut[p[i + c]] : 1) * (c === 0 ? mk.color.r : c === 1 ? mk.color.g : mk.color.b)
      d[i + c] = linearToSrgb8(from + (to - from) * wt)
    }
    d[i + 3] = b ? b[i + 3] : 255
  }
  const canvas = new OffscreenCanvas(w, h)
  canvas.getContext('2d')!.putImageData(out, 0, 0)
  const tex = new THREE.Texture(canvas.transferToImageBitmap())
  const like = base ?? mkMap ?? mkWeight!
  tex.colorSpace = THREE.SRGBColorSpace
  tex.flipY = like.flipY
  tex.wrapS = like.wrapS
  tex.wrapT = like.wrapT
  tex.channel = like.channel
  tex.needsUpdate = true
  return { map: tex, color: new THREE.Color(1, 1, 1) }
}

/** A normal map with green inverted, for textures the cooker doesn't serve (its `ng` variant). */
function invertGreen(t: THREE.Texture): THREE.Texture | null {
  const img = t.image as { width?: number; height?: number } | null
  const w = img?.width ?? 0, h = img?.height ?? 0
  const px = w > 0 ? pixelsOf(t, w, h) : null
  if (!px) return null
  for (let i = 1; i < px.length; i += 4) px[i] = 255 - px[i]
  const canvas = new OffscreenCanvas(w, h)
  canvas.getContext('2d')!.putImageData(new ImageData(px, w, h), 0, 0)
  const tex = new THREE.Texture(canvas.transferToImageBitmap())
  tex.colorSpace = THREE.NoColorSpace
  tex.flipY = t.flipY
  tex.wrapS = t.wrapS
  tex.wrapT = t.wrapT
  tex.channel = t.channel
  tex.needsUpdate = true
  return tex
}

/** PNG where alpha matters and for normal maps, whose red and green are a direction: JPEG's chroma
 * subsampling smears them, which a path tracer shows as surface noise under specular light.
 * Everything else JPEG, which encodes far faster at 4K. Only textures written into the GLB are
 * affected; cached ones go out as BC7.
 */
function tagMimeTypes(m: THREE.MeshPhysicalMaterial) {
  const keepAlpha = m.transparent || m.alphaTest > 0
  for (const key of ['map', 'emissiveMap', 'normalMap', 'clearcoatNormalMap', 'roughnessMap', 'metalnessMap', 'aoMap', 'sheenColorMap', 'clearcoatMap'] as const) {
    const t = m[key]
    if (!t || t.userData.mimeType) continue
    const lossless = (key === 'map' && keepAlpha) || key === 'normalMap' || key === 'clearcoatNormalMap'
    t.userData.mimeType = lossless ? 'image/png' : 'image/jpeg'
  }
}

/** Swaps a texture for an uncompressed one when it came from the texture cache; otherwise as is. */
type Uncompress = (t: THREE.Texture) => Promise<THREE.Texture>

/** What a stand-in material stands for: the surface the plugin writes, with its emitter brightness. */
const standIns = new WeakMap<THREE.Material, { surface: Surface; emission: number }>()

/**
 * The material GLTFExporter converts in place of a viewer material. A surface's material is a bare
 * stand-in: the exporter writes its name and extras, the plugin everything else from the Surface.
 * Materials from other formats go through the generic rules (prepareMaterial) and the stock
 * conversion, with their cutout map merged into the base colour, which glTF has no slot for.
 */
async function toExportMaterial(src: THREE.Material, scratch: THREE.Texture[], uncompress: Uncompress, passThrough: boolean): Promise<THREE.Material> {
  const surface = surfaceFor(src)
  if (surface) {
    const m = new THREE.MeshStandardMaterial({ name: src.name })
    m.userData = { fvId: src.uuid }
    standIns.set(m, { surface, emission: physicalEmission(src) })
    return m
  }
  const m = prepareMaterial(src, passThrough ? 'rtx' : 'file')
  const s = src as THREE.MeshPhysicalMaterial
  // a metalness map merged with roughness (or a blank) into one image needs pixels
  const merged = m.metalnessMap && m.metalnessMap !== m.roughnessMap ? [m.metalnessMap, m.roughnessMap] : []
  const keep = (t: THREE.Texture) => passThrough && isStreamed(t) && !merged.includes(t)
  const slots = m as unknown as Record<string, unknown>
  for (const [key, value] of Object.entries(slots)) {
    const t = value as THREE.Texture | null
    if (t?.isTexture && !keep(t)) slots[key] = await uncompress(t)
  }
  if (s.alphaMap) {
    m.map = await mergeAlpha(s.map ? await uncompress(s.map) : null, await uncompress(s.alphaMap))
    scratch.push(m.map)
  }
  m.userData = { fvId: src.uuid }
  tagMimeTypes(m)
  return m
}

type Writer = {
  json: { images?: Record<string, unknown>[]; textures?: Record<string, unknown>[] }
  cache: { textures: Map<THREE.Texture, number> }
  extensionsUsed: Record<string, boolean>
  processTextureAsync(t: THREE.Texture): Promise<number>
  processSampler(t: THREE.Texture): number
  processBufferViewImage(blob: Blob): Promise<number>
  buildNormalMapTextureAsync(map: THREE.Texture, flipX: boolean, flipY: boolean): Promise<THREE.Texture>
  buildMetalRoughTextureAsync(metalness: THREE.Texture | null, roughness: THREE.Texture | null): Promise<THREE.Texture>
}

/**
 * A stand-in GLTFExporter writes in place of a converted image: the cooker's variant of `source`.
 * Registered by the plugin for the conversions it intercepts, or carried in a stand-in texture's
 * `userData.rtxVariant` (the bump-derived normal map).
 */
type Variant = { source: THREE.Texture; channels: CookedVariant }

/** What the exporter needs while it writes materials. */
interface MaterialContext {
  forRtx: boolean
  uncompress: Uncompress
  /** Export-only textures to close afterwards. */
  scratch: THREE.Texture[]
}

/**
 * Writes the material of every stand-in that has a Surface (toGltf), resolving its texture slots
 * into images, and with `ktx`, textures from the compressed cache as their cooked KTX2.
 */
class RtxMaterialsPlugin implements GLTFExporterPlugin {
  private slots = new Map<string, Promise<number | null>>()

  constructor(
    private writer: GLTFWriter,
    private ctx: MaterialContext,
    ktx?: { cap: number; written: Set<THREE.Texture> },
  ) {
    if (ktx) this.passThrough(writer as unknown as Writer, ktx.cap, ktx.written)
  }

  private passThrough(w: Writer, cap: number, written: Set<THREE.Texture>) {
    const variants = new WeakMap<THREE.Texture, Variant>()
    const byKey = new Map<string, THREE.Texture>()
    const variant = (source: THREE.Texture, channels: Variant['channels']) => {
      const key = `${source.uuid}:${channels}`
      let t = byKey.get(key)
      if (!t) {
        // sampler, name, UV channel and transform come from the source
        t = new THREE.Texture().copy(source)
        variants.set(t, { source, channels })
        byKey.set(key, t)
      }
      return t
    }
    const normal = w.buildNormalMapTextureAsync.bind(w)
    w.buildNormalMapTextureAsync = async (map, flipX, flipY) => (isStreamed(map) && !flipX && flipY ? variant(map, 'ng') : normal(map, flipX, flipY))
    const metalRough = w.buildMetalRoughTextureAsync.bind(w)
    w.buildMetalRoughTextureAsync = async (metalness, roughness) =>
      !metalness && roughness && isStreamed(roughness) ? variant(roughness, 'mr') : metalRough(metalness, roughness)

    const stock = w.processTextureAsync.bind(w)
    const pending = new Map<THREE.Texture, Promise<number>>()
    w.processTextureAsync = (map) => {
      const v = variants.get(map) ?? (map.userData.rtxVariant as Variant | undefined)
      if (!v && !isStreamed(map)) return stock(map)
      let p = pending.get(map)
      if (!p) {
        p = (async () => {
          const ktx = await cachedKtx2(v?.source ?? map, cap, v?.channels)
          if (!ktx) return stock(map)
          const image: Record<string, unknown> = { mimeType: 'image/ktx2' }
          // the renderer resolves an absolute path as is
          if ('path' in ktx) image.uri = encodeURI(ktx.path)
          else image.bufferView = await w.processBufferViewImage(new Blob([ktx.bytes]))
          const images = (w.json.images ??= [])
          const textureDef: Record<string, unknown> = {
            sampler: w.processSampler(map),
            extensions: { KHR_texture_basisu: { source: images.push(image) - 1 } },
          }
          if (map.name) textureDef.name = map.name
          w.extensionsUsed.KHR_texture_basisu = true
          const index = (w.json.textures ??= []).push(textureDef) - 1
          w.cache.textures.set(map, index)
          written.add(v?.source ?? map)
          return index
        })()
        pending.set(map, p)
      }
      return p
    }
  }


  /** Whether a texture goes out as its cooked KTX2 from disk, untouched here. */
  private keep(t: THREE.Texture) {
    return this.ctx.forRtx && isStreamed(t)
  }

  /** A stand-in for the cooker's variant of a streamed texture; the pass-through resolves it. */
  private variant(source: THREE.Texture, channels: CookedVariant): THREE.Texture {
    const t = new THREE.Texture().copy(source)
    t.userData = { rtxVariant: { source, channels } satisfies Variant }
    return t
  }

  /** A texture made here, closed with the export. */
  private made(t: THREE.Texture | null, mimeType: string): THREE.Texture | null {
    if (!t) return null
    t.userData.mimeType = mimeType
    this.ctx.scratch.push(t)
    return t
  }

  /** The texture a slot asks for, as GLTFExporter will write it; null when it can't be made. */
  private async slotTexture(slot: TextureSlot): Promise<THREE.Texture | null> {
    const w = this.writer as unknown as Writer
    const un = this.ctx.uncompress
    const tag = (t: THREE.Texture, mimeType: string) => {
      if (!this.keep(t) && !t.userData.mimeType) t.userData.mimeType = mimeType
      return t
    }
    switch (slot.op) {
      case 'plain': {
        const t = slot.texture
        return this.keep(t) ? t : tag(await un(t), 'image/jpeg')
      }
      case 'normal': {
        const t = slot.texture
        return this.keep(t) ? this.variant(t, 'ng') : this.made(invertGreen(await un(t)), 'image/png')
      }
      case 'bump-normal': {
        const t = slot.texture
        return this.keep(t) ? this.variant(t, 'bn') : this.made(bumpToNormal(await un(t)), 'image/png')
      }
      case 'metal-rough': {
        if (!slot.metalness && slot.roughness && this.keep(slot.roughness)) return this.variant(slot.roughness, 'mr')
        const metal = slot.metalness ? await un(slot.metalness) : null
        const rough = slot.roughness ? await un(slot.roughness) : null
        return this.made(await w.buildMetalRoughTextureAsync(metal, rough), 'image/jpeg')
      }
      case 'base': {
        if (!slot.alpha && !slot.makeup) return slot.color ? (this.keep(slot.color) ? slot.color : tag(await un(slot.color), 'image/jpeg')) : null
        const color = slot.color ? await un(slot.color) : null
        let baked: THREE.Texture | null = null
        if (slot.makeup) {
          const mk = slot.makeup
          baked = this.made(bakeMakeup(color, slot.factor, mk, mk.map ? await un(mk.map) : null, mk.weightMap ? await un(mk.weightMap) : null).map, 'image/jpeg')
        }
        if (!slot.alpha) return baked
        return this.made(await mergeAlpha(baked ?? color, await un(slot.alpha)), 'image/png')
      }
    }
  }

  /** The glTF texture index for a slot, shared by every material asking for the same one. */
  private slotIndex(slot: TextureSlot): Promise<number | null> {
    const id = (t: THREE.Texture | null | undefined) => t?.uuid ?? '-'
    const key =
      slot.op === 'metal-rough'
        ? `mr:${id(slot.roughness)}:${id(slot.metalness)}`
        : slot.op === 'base'
          ? `base:${id(slot.color)}:${slot.factor.getHex()}:${id(slot.alpha)}:${id(slot.makeup?.map)}:${id(slot.makeup?.weightMap)}:${slot.makeup?.weight ?? ''}:${slot.makeup?.color.getHex() ?? ''}`
          : `${slot.op}:${slot.texture.uuid}`
    let p = this.slots.get(key)
    if (!p) {
      p = (async () => {
        const t = await this.slotTexture(slot)
        return t ? (this.writer as unknown as Writer).processTextureAsync(t) : null
      })()
      this.slots.set(key, p)
    }
    return p
  }

  /** Replaces every slot info in a material with a glTF texture info, dropping slots that can't be made. */
  private async resolve(value: unknown): Promise<unknown> {
    if (Array.isArray(value)) return Promise.all(value.map((v) => this.resolve(v)))
    if (!value || typeof value !== 'object') return value
    const o = value as Record<string, unknown>
    if ('slot' in o) {
      const si = o as unknown as SlotInfo
      const index = await this.slotIndex(si.slot)
      if (index === null) return undefined
      const out: Record<string, unknown> = { index, texCoord: si.texCoord }
      if (si.scale !== undefined) out.scale = si.scale
      if (si.extensions) {
        out.extensions = si.extensions
        for (const name of Object.keys(si.extensions)) (this.writer as unknown as Writer).extensionsUsed[name] = true
      }
      return out
    }
    const out: Record<string, unknown> = {}
    for (const [k, v] of Object.entries(o)) {
      const r = await this.resolve(v)
      if (r !== undefined) out[k] = r
    }
    return out
  }

  async writeMaterialAsync(material: THREE.Material, materialDef: Record<string, unknown>) {
    const stand = standIns.get(material)
    if (!stand) return
    const json = (await this.resolve(forGlb(toGltf(stand.surface, { target: this.ctx.forRtx ? 'rtx' : 'file', emission: stand.emission })))) as GltfMaterial
    // the stock conversion of the bare stand-in wrote only the defaults the surface replaces
    delete materialDef.pbrMetallicRoughness
    Object.assign(materialDef, json)
    for (const name of Object.keys((json.extensions as Record<string, unknown> | undefined) ?? {})) (this.writer as unknown as Writer).extensionsUsed[name] = true
  }
}

// ------------------------------------------------------------------ scene

/** What went into the GLB, by viewer uuid (the `extras.fvId` the renderer resolves edits by). */
export interface RtxIdentity {
  nodes: Set<string>
  materials: Set<string>
  /** Geometry uuid of each exported mesh; all primitives of the mesh share it. */
  geometries: Set<string>
  sunId: string | null
  floorId: string | null
  floorMaterialId: string | null
}

export interface ExportResult {
  glb: ArrayBuffer
  seconds: number
  identity: RtxIdentity
  /** Exported although hidden in the viewer; hide them in the renderer after loading. */
  hiddenIds: string[]
  /** GPU memory of the cached BC7 textures the renderer loads from disk. */
  textureBytes: number
}

export interface SceneExportOptions {
  /**
   * 'rtx' (default): floor, sun, hidden objects and viewer ids go along, for live editing in the
   * RTX renderer. 'file': only the visible model, for saving to disk.
   */
  target?: 'rtx' | 'file'
  /** Long-edge cap for embedded textures. Default 4096. */
  maxTextureSize?: number
}

/**
 * Exports the viewer's model, floor and sun as a GLB. Animations go along so the renderer can
 * play them; the current pose and morph weights are what it shows when paused.
 */
export function exportScene(viewer: Viewer, onProgress?: (msg: string) => void, opts: SceneExportOptions = {}): Promise<ExportResult> {
  // one at a time: an export swaps the live materials while it runs, so a second one started
  // meanwhile (a model change reloading RTX as it starts) would export the first one's
  // stand-ins, whose images are closed when it finishes
  const run = exporting.then(() => exportNow(viewer, onProgress, opts))
  exporting = run.catch(() => {})
  return run
}

let exporting: Promise<unknown> = Promise.resolve()

async function exportNow(viewer: Viewer, onProgress: ((msg: string) => void) | undefined, opts: SceneExportOptions): Promise<ExportResult> {
  const t0 = performance.now()
  const forRtx = (opts.target ?? 'rtx') === 'rtx'
  const model = viewer.model
  const root = new THREE.Group()
  root.name = 'FigureViewerExport'

  onProgress?.('Preparing materials')
  const swaps: { mesh: THREE.Mesh; material: THREE.Material | THREE.Material[] }[] = []
  const hidden: THREE.Object3D[] = []
  const cache = new Map<THREE.Material, THREE.Material>()
  const scratch: THREE.Texture[] = [] // export-only textures (merged alpha, decoded cache textures)
  // textures from the BC7 cache are decoded from their source images: GLTFExporter needs pixels,
  // and decompress() would start a WebGPU device per texture
  const plain = new Map<THREE.Texture, Promise<THREE.Texture>>()
  const uncompress: Uncompress = (t) => {
    let p = plain.get(t)
    if (!p) {
      p = sourceTexture(t, opts.maxTextureSize ?? 4096).then((s) => {
        if (!s) return t
        scratch.push(s)
        return s
      })
      plain.set(t, p)
    }
    return p
  }
  const ktxCap = opts.maxTextureSize ?? 4096
  const written = new Set<THREE.Texture>()
  const conv = async (m: THREE.Material) => {
    let out = cache.get(m)
    if (!out) {
      out = await toExportMaterial(m, scratch, uncompress, forRtx)
      cache.set(m, out)
    }
    return out
  }

  const parents: { obj: THREE.Object3D; parent: THREE.Object3D | null }[] = []
  const shown: THREE.Object3D[] = [] // hidden in the viewer, made visible for the export
  const tagged: { userData: Record<string, unknown> }[] = []
  const identity: RtxIdentity = { nodes: new Set(), materials: new Set(), geometries: new Set(), sunId: null, floorId: null, floorMaterialId: null }
  const hiddenIds: string[] = []
  try {
    if (model) {
      const meshes: THREE.Mesh[] = []
      model.root.traverse((o) => {
        const mesh = o as THREE.Mesh
        if (mesh.isMesh) meshes.push(mesh)
        // toon outline shells would box the model in; the path tracer here has no use for them
        if (o.userData.outlineHull) {
          if (o.visible) {
            o.visible = false
            hidden.push(o)
          }
          return
        }
        // everything else goes out, hidden or not, so showing it later needs no re-export
        if (!o.visible && forRtx) {
          o.visible = true
          shown.push(o)
          hiddenIds.push(o.uuid)
        }
      })
      for (const mesh of meshes) {
        swaps.push({ mesh, material: mesh.material })
        for (const m of Array.isArray(mesh.material) ? mesh.material : [mesh.material]) identity.materials.add(m.uuid)
        mesh.material = Array.isArray(mesh.material) ? await Promise.all(mesh.material.map(conv)) : await conv(mesh.material)
      }
      parents.push({ obj: model.root, parent: model.root.parent })
      root.add(model.root)
    }

    // floor: a disc in the same place and colour as the raster floor, fading out towards its rim
    // like the raster floor's alpha map. Always exported (hidden when off) and tagged with the
    // viewer floor's ids, so toggling it stays live.
    const floor = forRtx ? (viewer.scene.getObjectByName('Floor') as THREE.Mesh | undefined) : undefined
    if (floor) {
      const floorMat = floor.material as THREE.MeshStandardMaterial
      const disc = new THREE.Mesh(
        floorDisc(),
        new THREE.MeshStandardMaterial({ name: 'Floor', color: floorMat.color, roughness: 0.9, transparent: true }),
      )
      disc.name = 'Floor'
      disc.userData.fvId = floor.uuid
      disc.geometry.userData.fvId = floor.geometry.uuid
      ;(disc.material as THREE.Material).userData.fvId = floorMat.uuid
      disc.position.copy(floor.position)
      disc.quaternion.copy(floor.quaternion)
      disc.scale.copy(floor.scale)
      root.add(disc)
      identity.floorId = floor.uuid
      identity.floorMaterialId = floorMat.uuid
      if (!floor.visible) hiddenIds.push(floor.uuid)
    }

    // sun: always exported, at zero intensity when off, so switching it on stays live
    const sun = viewer.lighting.sun
    if (forRtx) {
      const light = new THREE.DirectionalLight(sun.color, sun.visible && !viewer.sceneLightsOnly ? sun.intensity : 0)
      light.name = 'Sun'
      light.userData.fvId = sun.uuid
      light.position.copy(sun.position)
      light.target.position.copy(sun.target.position)
      // glTF directional lights shine down their node's -Z; lookAt orients the node that way
      light.lookAt(sun.target.position)
      root.add(light)
      root.add(light.target)
      identity.sunId = sun.uuid
    }

    // ids: every node by its uuid, every geometry by its uuid (lands on its primitives)
    root.traverse((o) => {
      if (!forRtx || o === root || o.userData.outlineHull) return
      if (o.userData.fvId === undefined) {
        o.userData.fvId = o.uuid
        tagged.push(o)
      }
      identity.nodes.add(o.userData.fvId as string)
      const g = (o as THREE.Mesh).geometry
      if ((o as THREE.Mesh).isMesh && g) {
        if (g.userData.fvId === undefined) {
          g.userData.fvId = g.uuid
          tagged.push(g)
        }
        identity.geometries.add(g.userData.fvId as string)
      }
    })
    if (identity.floorId) identity.nodes.add(identity.floorId)

    onProgress?.('Encoding textures')
    const exporter = new GLTFExporter()
    exporter.register((writer) => new RtxMaterialsPlugin(writer, { forRtx, uncompress, scratch }, forRtx ? { cap: ktxCap, written } : undefined))
    // KTX2 / Basis textures are GPU-compressed; decode them on a private renderer (not the
    // viewer's, which decompress() would resize)
    exporter.setTextureUtils({ decompress: (t: THREE.Texture, max?: number) => decompress(t, max) })
    const glb = (await exporter.parseAsync(root, {
      binary: true,
      onlyVisible: true,
      animations: model?.animations ?? [],
      maxTextureSize: opts.maxTextureSize ?? 4096,
    })) as ArrayBuffer
    return { glb, seconds: (performance.now() - t0) / 1000, identity, hiddenIds, textureBytes: cookedBytes(written, ktxCap) }
  } finally {
    for (const t of tagged) delete t.userData.fvId
    for (const o of shown) o.visible = false
    for (const { obj, parent } of parents) {
      if (parent) parent.add(obj)
      else root.remove(obj)
    }
    for (const { mesh, material } of swaps) mesh.material = material
    for (const o of hidden) o.visible = true
    for (const t of scratch) {
      ;(t.image as ImageBitmap).close?.()
      t.dispose()
    }
    for (const m of cache.values()) m.dispose()
    root.clear()
  }
}

/** A unit disc whose vertex alpha fades from 1 at 0.55 of the radius to 0 at the rim. */
function floorDisc(): THREE.BufferGeometry {
  const g = new THREE.RingGeometry(0, 1, 96, 16)
  const pos = g.attributes.position
  const color = new Float32Array(pos.count * 4)
  for (let i = 0; i < pos.count; i++) {
    const r = Math.hypot(pos.getX(i), pos.getY(i))
    color.set([1, 1, 1, Math.min(1, Math.max(0, (1 - r) / 0.45))], i * 4)
  }
  g.setAttribute('color', new THREE.BufferAttribute(color, 4))
  return g
}

// ------------------------------------------------------------------ environment

/** Radiance RGBE (.hdr) encoding of a float RGBA equirect, as written by the built-in studio. */
export function encodeHdr(tex: THREE.DataTexture): Uint8Array {
  const { width, height, data } = tex.image as { width: number; height: number; data: Float32Array | Uint16Array }
  const isHalf = data instanceof Uint16Array
  const read = (i: number) => (isHalf ? THREE.DataUtils.fromHalfFloat(data[i]) : data[i])
  const header = new TextEncoder().encode(`#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y ${height} +X ${width}\n`)
  const out = new Uint8Array(header.length + width * height * 4)
  out.set(header)
  let o = header.length
  // .hdr rows run top-down. A DataTexture's first row is the bottom of the image (v = 0) unless
  // flipY is set, which makes it the top (the built-in studio is written that way).
  for (let row = 0; row < height; row++) {
    const y = tex.flipY ? row : height - 1 - row
    for (let x = 0; x < width; x++) {
      const i = (y * width + x) * 4
      const r = read(i), g = read(i + 1), b = read(i + 2)
      const v = Math.max(r, g, b)
      if (v < 1e-32) {
        out[o++] = 0, out[o++] = 0, out[o++] = 0, out[o++] = 0
      } else {
        const e = Math.ceil(Math.log2(v))
        const s = 256 / 2 ** e
        out[o++] = Math.min(255, Math.floor(r * s))
        out[o++] = Math.min(255, Math.floor(g * s))
        out[o++] = Math.min(255, Math.floor(b * s))
        out[o++] = e + 128
      }
    }
  }
  return out
}

// ------------------------------------------------------------------ parameters

const TONEMAP: Record<ToneMap, number> = { filmic: 0, aces: 3, agx: 4, neutral: 5 }

export function cameraString(viewer: Viewer): string {
  const c = viewer.camera
  const e = c.position
  const t = viewer.controls.target
  const u = c.up
  const f = (n: number) => +n.toFixed(5)
  return `{${f(e.x)}, ${f(e.y)}, ${f(e.z)}}, {${f(t.x)}, ${f(t.y)}, ${f(t.z)}}, {${f(u.x)}, ${f(u.y)}, ${f(u.z)}}, {${f(c.fov)}}, {${f(c.near)}, ${f(c.far)}}`
}

/**
 * Depth of field as renderer parameters, matching the web path tracer's thin lens. The renderer
 * offsets rays by sqrt(rand · ptAperture), so ptAperture is the lens radius squared, in metres:
 * radius = focal length / (2 · f-stop).
 */
export function dofParameters(viewer: Viewer): Record<string, unknown> {
  const c = viewer.cameraOptions
  if (!c.dof) return { ptAperture: 0 }
  const radius = (viewer.camera.getFocalLength() / (2 * c.fStop)) * 1e-3
  return {
    ptAperture: radius * radius,
    // the renderer's auto focus is the eye-to-target distance, the same as 'target' mode here
    ptAutoFocus: c.focusMode === 'target',
    ptFocalDistance: Math.max(1e-3, viewer.camera.focusDistance),
  }
}

/**
 * The renderer's background blur for three's `backgroundBlurriness`. three blurs by roughness, so
 * about `blurriness` radians whatever the image size; the renderer picks a mip level as a fraction
 * of the mip chain, so the same value blurs a small image far more than a large one. This picks
 * the fraction whose level has texels about `blurriness` radians wide for this image.
 */
function hdrBlur(blurriness: number, env: THREE.Texture | null): number {
  if (blurriness <= 0) return 0
  const img = env?.image as { width?: number; height?: number } | undefined
  const w = img?.width ?? 2048
  const levels = Math.floor(Math.log2(Math.max(w, img?.height ?? w / 2)))
  // one level sharper: matched by eye against three's blur on the built-in studio
  const level = Math.log2((blurriness * w) / (2 * Math.PI)) - 1
  return THREE.MathUtils.clamp(level / levels, 0, 1)
}

/** Renderer parameters mirroring the viewer's exposure, tone mapping and environment. */
export function lookParameters(viewer: Viewer, L: LightingState): Record<string, unknown> {
  const r = viewer.raster
  // three rotates the environment about +Y; the renderer takes a glTF-order quaternion
  const q = new THREE.Quaternion().setFromAxisAngle(new THREE.Vector3(0, 1, 0), THREE.MathUtils.degToRad(L.envRotation))
  const bg = new THREE.Color(L.backgroundColor) // linear working colour
  // a scene that lights itself (Iray "Scene Only") renders with no environment
  const dark = viewer.sceneLightsOnly
  return {
    envSystem: 1,
    hdrIntensity: dark ? 0 : L.envIntensity,
    envRotation: [q.x, q.y, q.z, q.w],
    hdrBlur: L.background === 'blurred' ? hdrBlur(L.backgroundBlur, viewer.scene.environment) : 0,
    useSolidBackground: dark || L.background === 'color',
    solidBackgroundColor: dark ? [0, 0, 0] : [bg.r, bg.g, bg.b],
    tmMethod: TONEMAP[r.toneMap],
    // three's ACES divides by 0.6 before the same curve fit; the renderer's doesn't
    tmExposure: r.toneMap === 'aces' ? r.exposure / 0.6 : r.exposure,
    tmActive: 1,
    // fixed exposure, as in the viewer: the renderer's auto-exposure meters the frame to middle grey,
    // so a bright backdrop darkens the figure and the viewer's exposure only nudges the result
    tmAutoExposure: 0,
  }
}
