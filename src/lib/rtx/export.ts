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
// Textures from the compressed cache aren't decoded and re-encoded here: for the RTX renderer the
// glTF points at their cooked BC7 KTX2 files (KHR_texture_basisu), which it reads from disk. Their
// rows are stored bottom-up, as GLTFExporter writes a flipY texture's image, so the file is used
// as is. A normal map goes out as the viewer cooked it, its reference marked FV_texture_flip_green
// so the renderer inverts green (meshes without tangents) rather than reading a second cook. Every
// other conversion the export needs is the cooker's (texcache.rs): roughness maps as
// metallic-roughness, bump maps as normal maps (blended onto a normal map, that one's green
// inverted in the cook), cutout maps merged into the base colour's alpha, makeup baked over it.
// A GLB for
// other tools gets the same cooked images, decompressed and encoded by GLTFExporter. Textures that
// don't come from the cache (a model opened from a plain folder, the web build) get only what
// GLTFExporter converts itself: normal maps and metal-roughness.

import * as THREE from 'three/webgpu'
import { GLTFExporter, type GLTFExporterPlugin, type GLTFWriter } from 'three/addons/exporters/GLTFExporter.js'
import { decompress } from 'three/addons/utils/WebGPUTextureUtils.js'
import { prepareMaterial } from './material'
import { forGlb, surfaceFor, toGltf, type GltfMaterial, type GltfOptions, type SlotInfo, type TextureSlot } from './gltf'
import { anisotropyRotationOf, assignHairStrands } from './hairAnisotropy'
import type { Surface } from '../materials/surface'
import { physicalEmission } from '../loaders/dson/emission'
import type { Viewer, ToneMap } from '../viewer/Viewer'
import type { LightingState } from '../viewer/Lighting'
import { isPlaceholder, sourceTexture, texturesSettled } from '../viewer/Textures'
import { cachedKtx2, cookedBytes, isStreamed, type CookOps } from '../viewer/TextureStreamer'
import { parseCachedKtx2 } from '../viewer/Textures'

export { setSkinMode, type SkinMode } from './gltf'

// ------------------------------------------------------------------ materials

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

/**
 * Our renderer's texture-info extension (vk_gltf_renderer `tinygltf_utils.hpp`): the normal map's
 * green points down, so the shader negates Y. The RTX export uses it to hand over the normal map
 * the viewer already cooked instead of a green-inverted second cook.
 */
const FLIP_GREEN = 'FV_texture_flip_green'

/** Swaps a texture for an uncompressed one when it came from the texture cache; otherwise as is. */
type Uncompress = (t: THREE.Texture) => Promise<THREE.Texture>

const warned = new Set<string>()
function warnOnce(msg: string) {
  if (warned.has(msg)) return
  warned.add(msg)
  console.warn(`[export] ${msg}`)
}

/** What a stand-in material stands for: the surface the plugin writes, its emitter brightness and its hair strand. */
const standIns = new WeakMap<THREE.Material, { surface: Surface; emission: number; anisotropyRotation?: number }>()

/**
 * The material GLTFExporter converts in place of a viewer material. A surface's material is a bare
 * stand-in: the exporter writes its name and extras, the plugin everything else from the Surface.
 * Materials from other formats go through the generic rules (prepareMaterial) and the stock
 * conversion, with their cutout map merged into the base colour, which glTF has no slot for.
 */
async function toExportMaterial(src: THREE.Material, uncompress: Uncompress, passThrough: boolean): Promise<THREE.Material> {
  const surface = surfaceFor(src)
  if (surface) {
    const m = new THREE.MeshStandardMaterial({ name: src.name })
    m.userData = { fvId: src.uuid }
    standIns.set(m, { surface, emission: physicalEmission(src), anisotropyRotation: anisotropyRotationOf(src) })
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
  // glTF has no cutout map: the cooker merges it into the base colour's alpha
  if (s.alphaMap) {
    const primary = s.map ?? s.alphaMap
    if (passThrough && isStreamed(s.alphaMap) && isStreamed(primary)) {
      const ops: CookOps = { srgb: true, alpha: s.alphaMap }
      if (!s.map) ops.makeup = { baseIsSource: false, factor: [m.color.r, m.color.g, m.color.b], color: null, tint: [1, 1, 1], weight: null, weightFactor: 0 }
      const t = new THREE.Texture().copy(primary)
      t.userData = { rtxVariant: { source: primary, ops } satisfies Variant }
      m.map = t
      if (!s.map) m.color.set(1, 1, 1)
    } else warnOnce(`${primary.name}: a cutout map is merged into the base colour only from the texture cache`)
  }
  m.userData = { fvId: src.uuid }
  tagMimeTypes(m)
  return m
}

type Writer = {
  json: {
    images?: Record<string, unknown>[]
    textures?: Record<string, unknown>[]
    extensions?: { KHR_lights_punctual?: { lights?: { name?: string; extras?: Record<string, unknown> }[] } }
  }
  cache: { textures: Map<THREE.Texture, number> }
  extensionsUsed: Record<string, boolean>
  processTextureAsync(t: THREE.Texture): Promise<number>
  processSampler(t: THREE.Texture): number
  processBufferViewImage(blob: Blob): Promise<number>
  buildNormalMapTextureAsync(map: THREE.Texture, flipX: boolean, flipY: boolean): Promise<THREE.Texture>
  buildMetalRoughTextureAsync(metalness: THREE.Texture | null, roughness: THREE.Texture | null): Promise<THREE.Texture>
}

/**
 * A stand-in GLTFExporter writes in place of a converted image: what the cooker makes of
 * `source`. Registered by the plugin for the stock conversions it intercepts, or carried in a
 * stand-in texture's `userData.rtxVariant`.
 */
type Variant = { source: THREE.Texture; ops: CookOps }

/** What the exporter needs while it writes materials. */
interface MaterialContext {
  forRtx: boolean
  uncompress: Uncompress
  /** Long-edge cap for cooked textures. */
  cap: number
  /** Export-only textures to close afterwards. */
  scratch: THREE.Texture[]
}

/**
 * Writes the material of every stand-in that has a Surface (toGltf), resolving its texture slots
 * into images, and with `ktx`, textures from the compressed cache as their cooked KTX2.
 */
class RtxMaterialsPlugin implements GLTFExporterPlugin {
  private slots = new Map<string, Promise<number | null>>()
  /** glTF texture indices of normal maps written unflipped for the exporter's own conversion: their references need FV_texture_flip_green. */
  private flippedTextures = new Set<number>()
  /** Each stand-in's resolved material, started for all of them before the exporter writes any. */
  private prepared = new Map<THREE.Material, Promise<GltfMaterial>>()

  constructor(
    private writer: GLTFWriter,
    private ctx: MaterialContext,
    ktx?: { cap: number; written: Set<THREE.Texture> },
    /** The sun's disc radius (km) for the renderer: KHR_lights_punctual has no light size, so it goes in `extras`. */
    private sunRadiusKm?: number,
  ) {
    if (ktx) this.passThrough(writer as unknown as Writer, ktx.cap, ktx.written)
  }

  /**
   * GLTFExporter writes materials one at a time, and each one's textures are round trips to the
   * texture server; started here, all of them are in flight together. Only what the exporter will
   * write (onlyVisible skips hidden subtrees), so no texture goes into the file unused.
   */
  beforeParse(input: THREE.Object3D | THREE.Object3D[]) {
    for (const root of Array.isArray(input) ? input : [input])
      root.traverseVisible((o) => {
        const mesh = o as THREE.Mesh
        if (!mesh.isMesh) return
        for (const m of Array.isArray(mesh.material) ? mesh.material : [mesh.material]) {
          const stand = standIns.get(m)
          if (!stand || this.prepared.has(m)) continue
          const p = this.resolve(forGlb(toGltf(stand.surface, this.gltfOptions(stand)))) as Promise<GltfMaterial>
          // awaited in writeMaterialAsync; this only keeps a failure from being reported as unhandled first
          p.catch(() => {})
          this.prepared.set(m, p)
        }
      })
  }

  private gltfOptions(stand: { emission: number; anisotropyRotation?: number }): GltfOptions {
    return { target: this.ctx.forRtx ? 'rtx' : 'file', emission: stand.emission, anisotropyRotation: stand.anisotropyRotation }
  }

  /** The exporter's light extension writes no extras; the sun's size is added once the JSON is complete. */
  afterParse() {
    if (this.sunRadiusKm === undefined) return
    const lights = (this.writer as unknown as Writer).json.extensions?.KHR_lights_punctual?.lights ?? []
    for (const l of lights) if (l.name === 'Sun') l.extras = { ...l.extras, radius: this.sunRadiusKm }
  }

  private passThrough(w: Writer, cap: number, written: Set<THREE.Texture>) {
    const variants = new WeakMap<THREE.Texture, Variant>()
    const byKey = new Map<string, THREE.Texture>()
    // stand-ins for normal maps the exporter would green-invert: written as the viewer's own cook
    const unflipped = new Set<THREE.Texture>()
    const variant = (source: THREE.Texture, ch: CookOps['ch'] | 'flip') => {
      const key = `${source.uuid}:${ch}`
      let t = byKey.get(key)
      if (!t) {
        // sampler, name, UV channel and transform come from the source
        t = new THREE.Texture().copy(source)
        variants.set(t, { source, ops: ch === 'flip' ? {} : { ch } })
        if (ch === 'flip') unflipped.add(t)
        byKey.set(key, t)
      }
      return t
    }
    // the exporter inverts green for meshes without tangents; the renderer does it from the
    // reference instead (FV_texture_flip_green, added in writeMaterialAsync), so the viewer's
    // cooked normal map serves as is rather than a second, inverted cook
    const normal = w.buildNormalMapTextureAsync.bind(w)
    w.buildNormalMapTextureAsync = async (map, flipX, flipY) => (isStreamed(map) && !flipX && flipY ? variant(map, 'flip') : normal(map, flipX, flipY))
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
          const ktx = await cachedKtx2(v?.source ?? map, cap, v?.ops)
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
          if (unflipped.has(map)) this.flippedTextures.add(index)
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

  /**
   * What the cooker makes of a streamed texture. For the RTX renderer, a stand-in the
   * pass-through writes as the cooked KTX2 by reference; for a file, the cooked image itself,
   * which GLTFExporter decompresses and encodes. Null when the cooker can't (a source not
   * streamed).
   */
  private async cooked(source: THREE.Texture, ops: CookOps, srgb: boolean, mimeType: string): Promise<THREE.Texture | null> {
    if (this.ctx.forRtx) {
      const t = new THREE.Texture().copy(source)
      t.userData = { rtxVariant: { source, ops } satisfies Variant }
      return t
    }
    const ktx = await cachedKtx2(source, this.ctx.cap, ops, true)
    if (!ktx || !('bytes' in ktx)) return null
    const levels = parseCachedKtx2(ktx.bytes)
    const t = new THREE.CompressedTexture(levels.mipmaps as never, levels.width, levels.height, THREE.RGBA_BPTC_Format)
    t.name = source.name
    t.colorSpace = srgb ? THREE.SRGBColorSpace : THREE.NoColorSpace
    // rows are stored bottom-up, as GLTFExporter writes a flipY texture's image
    t.flipY = false
    t.wrapS = source.wrapS
    t.wrapT = source.wrapT
    t.channel = source.channel
    t.needsUpdate = true
    return this.made(t, mimeType)
  }

  /** A texture made here, closed with the export. */
  private made(t: THREE.Texture | null, mimeType: string): THREE.Texture | null {
    if (!t) return null
    t.userData.mimeType = mimeType
    this.ctx.scratch.push(t)
    return t
  }

  /**
   * The texture a slot asks for, as GLTFExporter will write it; null when it can't be made. A
   * conversion of a streamed texture is the cooker's; of another texture, GLTFExporter's own
   * where it has one (normal maps, metal-roughness), else the plain texture or nothing.
   */
  private async slotTexture(slot: TextureSlot): Promise<THREE.Texture | null> {
    const w = this.writer as unknown as Writer
    const un = this.ctx.uncompress
    const tag = (t: THREE.Texture, mimeType: string) => {
      if (!this.keep(t) && !t.userData.mimeType) t.userData.mimeType = mimeType
      return t
    }
    // a texture whose file never loaded (missing, or a reference that didn't resolve) is left out
    const loaded = (t: THREE.Texture) => {
      if (isStreamed(t) || (t.image && !isPlaceholder(t))) return true
      warnOnce(`${t.name}: the image never loaded, so the material goes out without it`)
      return false
    }
    const plain = async (t: THREE.Texture) => (!loaded(t) ? null : this.keep(t) ? t : tag(await un(t), 'image/jpeg'))
    switch (slot.op) {
      case 'plain':
        return plain(slot.texture)
      case 'normal': {
        const t = slot.texture
        if (!loaded(t)) return null
        // the viewer's own cooked normal map, its reference marked to flip green (flipsGreen)
        if (this.keep(t)) return t
        return isStreamed(t) ? this.cooked(t, { ch: 'ng' }, false, 'image/png') : this.made(await w.buildNormalMapTextureAsync(await un(t), false, true), 'image/png')
      }
      case 'bump-normal': {
        const t = slot.texture
        if (isStreamed(t)) return this.cooked(t, { ch: 'bn' }, false, 'image/png')
        warnOnce(`${t.name}: a bump map goes out as a normal map only from the texture cache`)
        return null
      }
      case 'normal-bump': {
        const t = slot.normal
        if (!loaded(t)) return null
        const cached = isStreamed(t) && isStreamed(slot.bump)
        if (!cached) warnOnce(`${t.name}: a normal map and a bump map are blended only from the texture cache, so the bump is left out`)
        if (!cached && this.keep(t)) return t
        if (!cached) return isStreamed(t) ? this.cooked(t, { ch: 'ng' }, false, 'image/png') : this.made(await w.buildNormalMapTextureAsync(await un(t), false, true), 'image/png')
        return this.cooked(t, { ch: 'ng', bump: slot.bump, bumpStrength: slot.bumpStrength }, false, 'image/png')
      }
      case 'metal-rough': {
        if (!slot.metalness && slot.roughness && isStreamed(slot.roughness)) return this.cooked(slot.roughness, { ch: 'mr' }, false, 'image/jpeg')
        const metal = slot.metalness && loaded(slot.metalness) ? await un(slot.metalness) : null
        const rough = slot.roughness && loaded(slot.roughness) ? await un(slot.roughness) : null
        if (!metal && !rough) return null
        return this.made(await w.buildMetalRoughTextureAsync(metal, rough), 'image/jpeg')
      }
      case 'base': {
        const { color, alpha, makeup, factor } = slot
        if (!alpha && !makeup) return color ? plain(color) : null
        const sources = [color, alpha, makeup?.map, makeup?.weightMap].filter((t): t is THREE.Texture => !!t)
        if (!sources.every(isStreamed)) {
          warnOnce(`${sources[0].name}: cutout alpha and makeup are merged only from the texture cache`)
          return color ? plain(color) : null
        }
        const primary = color ?? makeup?.map ?? makeup?.weightMap ?? alpha!
        const rgb = (c: THREE.Color): [number, number, number] => [c.r, c.g, c.b]
        const ops: CookOps = { srgb: true }
        if (alpha) ops.alpha = alpha
        // a flat base colour (no base map) is a makeup bake with nothing laid over it
        if (makeup || !color) {
          ops.makeup = {
            baseIsSource: !!color,
            factor: rgb(factor),
            color: makeup?.map ?? null,
            tint: makeup ? rgb(makeup.color) : [1, 1, 1],
            weight: makeup?.weightMap ?? null,
            weightFactor: makeup ? makeup.weight : 0,
          }
        }
        return this.cooked(primary, ops, true, alpha ? 'image/png' : 'image/jpeg')
      }
    }
  }

  /**
   * Whether slotTexture hands the renderer a normal map as the viewer cooked it, unflipped: its
   * reference then carries FV_texture_flip_green, and the renderer negates the normal's Y instead
   * of reading a green-inverted second cook. Only the RTX renderer knows the extension; a file
   * for other tools gets the cooker's inverted copy.
   */
  private flipsGreen(slot: TextureSlot): boolean {
    if (slot.op === 'normal') return this.keep(slot.texture)
    if (slot.op === 'normal-bump') return this.keep(slot.normal) && !isStreamed(slot.bump)
    return false
  }

  /** The glTF texture index for a slot, shared by every material asking for the same one. */
  private slotIndex(slot: TextureSlot): Promise<number | null> {
    const id = (t: THREE.Texture | null | undefined) => t?.uuid ?? '-'
    const key =
      slot.op === 'metal-rough'
        ? `mr:${id(slot.roughness)}:${id(slot.metalness)}`
        : slot.op === 'base'
          ? `base:${id(slot.color)}:${slot.factor.getHex()}:${id(slot.alpha)}:${id(slot.makeup?.map)}:${id(slot.makeup?.weightMap)}:${slot.makeup?.weight ?? ''}:${slot.makeup?.color.getHex() ?? ''}`
          : slot.op === 'normal-bump'
            ? `nb:${id(slot.normal)}:${id(slot.bump)}:${slot.bumpStrength}`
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
      const extensions: Record<string, unknown> = { ...si.extensions }
      if (this.flipsGreen(si.slot)) extensions[FLIP_GREEN] = {}
      if (Object.keys(extensions).length) {
        out.extensions = extensions
        for (const name of Object.keys(extensions)) (this.writer as unknown as Writer).extensionsUsed[name] = true
      }
      return out
    }
    // all at once: each slot can be a round trip to the texture server (and a cook on a miss),
    // which one at a time added up to most of a re-export
    const entries = Object.entries(o)
    const resolved = await Promise.all(entries.map(([, v]) => this.resolve(v)))
    const out: Record<string, unknown> = {}
    entries.forEach(([k], i) => {
      if (resolved[i] !== undefined) out[k] = resolved[i]
    })
    return out
  }

  async writeMaterialAsync(material: THREE.Material, materialDef: Record<string, unknown>) {
    const stand = standIns.get(material)
    if (!stand) {
      // a stock conversion: its normal map may be the unflipped stand-in (passThrough)
      const normal = materialDef.normalTexture as { index: number; extensions?: Record<string, unknown> } | undefined
      if (normal && this.flippedTextures.has(normal.index)) {
        normal.extensions = { ...normal.extensions, [FLIP_GREEN]: {} }
        ;(this.writer as unknown as Writer).extensionsUsed[FLIP_GREEN] = true
      }
      return
    }
    const json =
      (await this.prepared.get(material)) ??
      ((await this.resolve(forGlb(toGltf(stand.surface, this.gltfOptions(stand))))) as GltfMaterial)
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
  /**
   * The vertices the renderer loaded, per geometry uuid, for meshes the viewer morphs on the CPU:
   * live edits send only what differs from these (sync.ts), and keep them up to date.
   */
  vertices: Map<string, { positions: Float32Array; normals: Float32Array | null }>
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
  /**
   * Only these objects of the model (worn items just put on), for the RTX renderer to merge into
   * the scene it has (vk_gltf_add_scene) instead of loading everything again. Each goes out as a
   * root node at its local transform, with its parent's id in `extras.fvParent`; no floor, sun
   * or animations. See canExportPart for what the merge can take.
   */
  objects?: THREE.Object3D[]
}

/**
 * Why `objects` can't go to the renderer on their own, or null when they can: their parents must
 * be in the scene it loaded (`known`), and they must bring everything they use, skeletons
 * included, and no material it already has (an id must name one material).
 */
export function canExportPart(objects: THREE.Object3D[], known: RtxIdentity): string | null {
  const inside = new Set<THREE.Object3D>()
  for (const o of objects) o.traverse((d) => inside.add(d))
  for (const o of objects) {
    if (!o.parent || !known.nodes.has(o.parent.uuid)) return `${o.name} hangs from ${o.parent?.name ?? 'nothing'}, which the renderer doesn't have`
    if (known.nodes.has(o.uuid)) return `${o.name} is already in the renderer`
  }
  for (const d of inside) {
    const sk = (d as THREE.SkinnedMesh).skeleton
    if ((d as THREE.SkinnedMesh).isSkinnedMesh && sk?.bones.some((b) => !inside.has(b))) return `${d.name} is skinned to bones outside it`
    const mesh = d as THREE.Mesh
    if (!mesh.isMesh) continue
    for (const m of Array.isArray(mesh.material) ? mesh.material : [mesh.material]) if (known.materials.has(m.uuid)) return `${d.name} shares material ${m.name} with the scene`
  }
  return null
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
  // a model is shown before its textures arrive; the file needs them (streamed ones are known by
  // their cache entry only once loaded)
  onProgress?.('Waiting for textures')
  await texturesSettled()
  const forRtx = (opts.target ?? 'rtx') === 'rtx'
  const model = viewer.model
  const root = new THREE.Group()
  root.name = 'FigureViewerExport'
  // a part goes out as its own roots, left where they hang; a scene, through a root of its own
  const part = forRtx ? opts.objects : undefined
  const exported = (fn: (o: THREE.Object3D) => void) => {
    if (part) for (const o of part) o.traverse(fn)
    else root.traverse((o) => o !== root && fn(o))
  }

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
      out = await toExportMaterial(m, uncompress, forRtx)
      cache.set(m, out)
    }
    return out
  }

  const parents: { obj: THREE.Object3D; parent: THREE.Object3D | null }[] = []
  const shown: THREE.Object3D[] = [] // hidden in the viewer, made visible for the export
  const tagged: { userData: Record<string, unknown> }[] = []
  const identity: RtxIdentity = { nodes: new Set(), materials: new Set(), geometries: new Set(), vertices: new Map(), sunId: null, floorId: null, floorMaterialId: null }
  const hiddenIds: string[] = []
  try {
    if (model) {
      const meshes: THREE.Mesh[] = []
      const traverseModel = (fn: (o: THREE.Object3D) => void) => (part ? part.forEach((o) => o.traverse(fn)) : model.root.traverse(fn))
      traverseModel((o) => {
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
      // strand directions before the stand-ins are made: each takes its material's
      assignHairStrands(meshes)
      for (const mesh of meshes) {
        swaps.push({ mesh, material: mesh.material })
        for (const m of Array.isArray(mesh.material) ? mesh.material : [mesh.material]) identity.materials.add(m.uuid)
        mesh.material = Array.isArray(mesh.material) ? await Promise.all(mesh.material.map(conv)) : await conv(mesh.material)
      }
      if (part) {
        // where each one goes in the renderer's scene graph
        for (const o of part) {
          o.userData.fvParent = o.parent?.uuid
          tagged.push(o)
        }
      } else {
        parents.push({ obj: model.root, parent: model.root.parent })
        root.add(model.root)
      }
    }

    // floor: a disc in the same place and colour as the raster floor, fading out towards its rim
    // like the raster floor's alpha map. Always exported (hidden when off) and tagged with the
    // viewer floor's ids, so toggling it stays live.
    const floor = forRtx && !part ? (viewer.scene.getObjectByName('Floor') as THREE.Mesh | undefined) : undefined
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
    if (forRtx && !part) {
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
    exported((o) => {
      if (!forRtx || o.userData.outlineHull) return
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
    // what the file holds of every CPU-morphed mesh, copied right before it is written
    if (forRtx) {
      exported((o) => {
        const mesh = o as THREE.Mesh
        if (!mesh.isMesh || !mesh.geometry?.userData.fvId || mesh.geometry.morphAttributes.position?.length) return
        const pos = mesh.geometry.attributes.position as THREE.BufferAttribute
        const nrm = mesh.geometry.attributes.normal as THREE.BufferAttribute | undefined
        if (!(pos?.array instanceof Float32Array) || pos.itemSize !== 3 || !mesh.userData.cpuMorphs) return
        identity.vertices.set(mesh.geometry.userData.fvId as string, {
          positions: pos.array.slice(0, pos.count * 3),
          normals: nrm?.array instanceof Float32Array && nrm.itemSize === 3 ? nrm.array.slice(0, nrm.count * 3) : null,
        })
      })
    }
    if (identity.floorId) identity.nodes.add(identity.floorId)

    onProgress?.('Encoding textures')
    const exporter = new GLTFExporter()
    exporter.register(
      (writer) =>
        new RtxMaterialsPlugin(
          writer,
          { forRtx, uncompress, cap: ktxCap, scratch },
          forRtx ? { cap: ktxCap, written } : undefined,
          forRtx ? sunRadiusKm(viewer.lighting.state.sunShadowSoftness) : undefined,
        ),
    )
    // KTX2 / Basis textures are GPU-compressed; decode them on a private renderer (not the
    // viewer's, which decompress() would resize). One at a time: decompress() disposes a
    // module-wide renderer when it finishes, which may be the one an overlapping call is using,
    // and the plugin writes materials concurrently
    let decoding: Promise<unknown> = Promise.resolve()
    exporter.setTextureUtils({
      decompress: (t: THREE.Texture, max?: number) => {
        const run = decoding.then(() => decompress(t, max))
        decoding = run.catch(() => {})
        return run
      },
    })
    const glb = (await exporter.parseAsync(part ?? root, {
      binary: true,
      onlyVisible: true,
      animations: part ? [] : (model?.animations ?? []),
      maxTextureSize: opts.maxTextureSize ?? 4096,
    })) as ArrayBuffer
    return { glb, seconds: (performance.now() - t0) / 1000, identity, hiddenIds, textureBytes: cookedBytes(written, ktxCap) }
  } finally {
    for (const t of tagged) {
      delete t.userData.fvId
      delete t.userData.fvParent
    }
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

/** The renderer's exposure for the viewer's: three's ACES divides by 0.6 before the same curve fit; the renderer's doesn't. */
export function tmExposure(viewer: Viewer): number {
  const r = viewer.raster
  return r.toneMap === 'aces' ? r.exposure / 0.6 : r.exposure
}

/** Distance the renderer stands a directional light's disc at, in km (gltf_scene_vk.cpp). */
const SUN_DISTANCE_KM = 149597870

/**
 * The sun's disc radius for the renderer's `extras.radius` (km at the sun's distance), which gives
 * the light an angular size and soft shadows. From the Light tab's shadow softness: about 0.15° of
 * angular diameter per unit, so the default 3 is the real sun's half degree, matched by eye to the
 * raster shadow's blur; 0 is a hard-edged point.
 */
export function sunRadiusKm(shadowSoftness: number): number {
  const diameterDeg = 0.15 * Math.max(0, shadowSoftness)
  return SUN_DISTANCE_KM * Math.tan(THREE.MathUtils.degToRad(diameterDeg / 2))
}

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
    tmExposure: tmExposure(viewer),
    tmActive: 1,
    // fixed exposure, as in the viewer: the renderer's auto-exposure meters the frame to middle grey,
    // so a bright backdrop darkens the figure and the viewer's exposure only nudges the result
    tmAutoExposure: 0,
  }
}
