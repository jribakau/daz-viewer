// The glTF material for a Surface, as the RTX renderer (our vk_gltf_renderer fork) or another
// tool reads it. Built from the Surface alone, never from the real-time material, so the raster
// view's compromises stay there. Pure: textures come out as slots (what to make from which
// texture) that the exporter resolves into glTF texture infos, and live edits send the same
// material with the slots left out.

import * as THREE from 'three/webgpu'
import { rtxSkinRole, specularLobes, fallbackTranslucencyColor, hairTranslucency } from '../materials/lobes'
import { surfaceOf, type Subsurface, type Surface } from '../materials/surface'
import { isSkin } from '../materials/skin'
import { presetSurface } from '../materials/parse/preset'
import type { MakeupLayer } from '../materials/layers'
import { temperatureTint } from '../loaders/dson/emission'
import { strandStrength } from './hairAnisotropy'

/** How skin is sent to the path tracer. Volume is the converged look; thin is the preview while the camera moves. */
export type SkinMode = 'thin' | 'volume'
let skinMode: SkinMode = 'volume'
export function setSkinMode(mode: SkinMode) {
  skinMode = mode
}
export const getSkinMode = () => skinMode

export interface GltfOptions {
  /** 'rtx': our renderer, with its extensions. 'file': a GLB for other tools, which get plain PBR skin and MASK cutouts. */
  target: 'rtx' | 'file'
  skinMode?: SkinMode
  /** Emissive strength: an Iray emitter's physical brightness, 1 for a plain glow. */
  emission?: number
  /** Hair: the anisotropy rotation measured from the cards (anisotropyRotationOf), in the renderer's convention. */
  anisotropyRotation?: number
}

/** A texture the exporter has to make: from which textures, and how. */
export type TextureSlot =
  | { op: 'plain'; texture: THREE.Texture }
  /** A normal map in glTF's convention for a mesh without tangents (green inverted). */
  | { op: 'normal'; texture: THREE.Texture }
  /** A normal map derived from a bump (height) map, in the same convention. */
  | { op: 'bump-normal'; texture: THREE.Texture }
  /** The normal map and the bump map blended into one tangent-space normal. `bumpStrength` is baked into the image. */
  | { op: 'normal-bump'; normal: THREE.Texture; bump: THREE.Texture; bumpStrength: number }
  /** Roughness in green and metalness in blue, from separate maps; either may be missing. */
  | { op: 'metal-rough'; roughness: THREE.Texture | null; metalness: THREE.Texture | null }
  /** A colour map times `factor`, with a cutout map in its alpha and makeup laid over it; one of the maps is set. */
  | { op: 'base'; color: THREE.Texture | null; factor: THREE.Color; alpha: THREE.Texture | null; makeup: MakeupLayer | null }

/** A glTF textureInfo before resolution: the slot plus what glTF puts next to the index. */
export interface SlotInfo {
  slot: TextureSlot
  texCoord: number
  scale?: number
  extensions?: Record<string, unknown>
}

export type GltfMaterial = Record<string, unknown>

const rgb = (c: THREE.Color): [number, number, number] => [c.r, c.g, c.b]
const white = () => new THREE.Color(1, 1, 1)

/** Lets a material edited into skin in the inspector export as one: its maps under the skin preset. */
export function surfaceFor(m: THREE.Material): Surface | null {
  return surfaceOf(m) ?? (isSkin(m) ? presetSurface('skin', m as unknown as THREE.MeshStandardMaterial) : null)
}

/**
 * A texture info for a slot. `transform` tiles the texture through KHR_texture_transform.
 */
function info(slot: TextureSlot, texCoord: number, extra?: { scale?: number; tiles?: [number, number]; offset?: [number, number] }): SlotInfo {
  const out: SlotInfo = { slot, texCoord }
  if (extra?.scale !== undefined) out.scale = extra.scale
  const tiles = extra?.tiles, offset = extra?.offset
  if (tiles && offset && (tiles[0] !== 1 || tiles[1] !== 1 || offset[0] !== 0 || offset[1] !== 0)) {
    out.extensions = { KHR_texture_transform: { scale: tiles, offset } }
  }
  return out
}

/**
 * The glTF material. Every extension the surface uses is present with explicit values; see
 * `forGlb` and `forLive` for what a file and a live edit keep of them.
 */
export function toGltf(s: Surface, opts: GltfOptions): GltfMaterial {
  const target = opts.target
  const rtx = target === 'rtx'
  const mode = opts.skinMode ?? skinMode
  const lobes = specularLobes(s)
  const role = rtxSkinRole(s)
  const refractive = !!s.refraction && s.refraction.weight > 0.05
  const ext: Record<string, unknown> = {}
  const out: GltfMaterial = { name: s.name }
  const e = s.edits ?? {}
  const baseColor = e.color ?? s.base.color

  // base colour: cutouts ride in its alpha, PBRSkin makeup is baked into it (glTF has one base
  // colour), blended in linear light as the real-time view blends it
  const makeup = s.makeup ?? hairTranslucency(s)
  const anyMap = !!(s.base.map || s.opacity.map || makeup?.map || makeup?.weightMap)
  const factor = makeup ? (anyMap ? white() : baseColor.clone().lerp(makeup.color, makeup.weight)) : baseColor.clone()
  // glTF tints transmitted light by the base colour; Iray's refraction doesn't (the eye moisture's
  // grey diffuse colour, passed through twice, left a quarter of the light to reach the iris)
  if (refractive && !anyMap) factor.lerp(white(), s.refraction!.weight)
  // Cutouts: the real-time view hashes them; the RTX renderer's any-hit shader skips a hit with
  // probability 1 - alpha, which is alpha hashing by another name, so they go out as BLEND and
  // keep their soft edges. Other tools sort blended surfaces, so a file gets MASK. Refractive
  // surfaces (corneas) are nearly invisible in the raster view; a path tracer refracts them, so
  // they go out opaque with transmission doing the work.
  const hashed = !!s.opacity.map || (s.opacity.value < 1 && !refractive) || (s.shader === 'preset' && (s.kind === 'hair' || s.kind === 'lashes'))
  let alphaMode: 'OPAQUE' | 'MASK' | 'BLEND' = hashed ? (rtx ? 'BLEND' : 'MASK') : 'OPAQUE'
  let opacity = e.opacity ?? s.opacity.value
  if (refractive && !s.opacity.map && e.opacity === undefined) {
    alphaMode = 'OPAQUE'
    opacity = 1
  }
  // an inspector edit of the alpha mode: hashed and blended alike are BLEND for our renderer
  if (e.alphaMode) alphaMode = e.alphaMode === 'opaque' ? 'OPAQUE' : e.alphaMode === 'cutout' ? 'MASK' : rtx ? 'BLEND' : e.alphaMode === 'hash' ? 'MASK' : 'BLEND'
  const pbr: Record<string, unknown> = {
    baseColorFactor: [...rgb(anyMap && makeup ? white() : factor), opacity],
    metallicFactor: e.metalness ?? s.metallic.value,
  }
  if (anyMap) {
    const map = s.base.map ?? makeup?.map ?? makeup?.weightMap ?? s.opacity.map!
    pbr.baseColorTexture =
      s.opacity.map || makeup
        ? info({ op: 'base', color: s.base.map, factor: baseColor, alpha: s.opacity.map, makeup }, map.channel)
        : info({ op: 'plain', texture: s.base.map! }, map.channel)
  }

  // roughness and metalness: one lobe from Iray's layers, with the real-time view's limits
  let roughness = lobes.roughness.value
  if (refractive) roughness = Math.min(roughness, 0.1)
  else if (s.kind === 'eye') roughness = Math.min(roughness, 0.35)
  pbr.roughnessFactor = e.roughness ?? roughness
  if (lobes.roughness.map || s.metallic.map) {
    pbr.metallicRoughnessTexture = info({ op: 'metal-rough', roughness: lobes.roughness.map, metalness: s.metallic.map }, (lobes.roughness.map ?? s.metallic.map)!.channel)
  }
  out.pbrMetallicRoughness = pbr
  out.alphaMode = alphaMode
  if (alphaMode === 'MASK') out.alphaCutoff = 0.5
  out.doubleSided = e.doubleSided ?? (hashed || !!s.twoSided)

  // normal: the normal map and the bump map together when a surface has both (glTF has one slot),
  // else whichever one it has. DAZ skin keeps pores in the bump map. All in glTF's convention for
  // a mesh without tangents. The bump strength is baked into the blend; the normal map's strength
  // stays the glTF scale.
  let normal: SlotInfo | null = null
  if (s.normal && s.bump) {
    const bumpStrength = THREE.MathUtils.clamp(e.bumpStrength ?? s.bump.strength, 0, 2)
    normal = info({ op: 'normal-bump', normal: s.normal.map, bump: s.bump.map, bumpStrength }, s.normal.map.channel, { scale: e.normalStrength ?? s.normal.strength })
  } else if (s.normal) normal = info({ op: 'normal', texture: s.normal.map }, s.normal.map.channel, { scale: e.normalStrength ?? s.normal.strength })
  else if (s.bump) normal = info({ op: 'bump-normal', texture: s.bump.map }, s.bump.map.channel, { scale: THREE.MathUtils.clamp(e.bumpStrength ?? s.bump.strength, 0, 2) })
  if (normal) out.normalTexture = normal

  // emission: an Iray emitter at its physical brightness
  if (s.emission) {
    out.emissiveFactor = rgb(s.emission.color.color.clone().multiply(temperatureTintCached(s.emission.temperature)))
    if (s.emission.color.map) out.emissiveTexture = info({ op: 'plain', texture: s.emission.color.map }, s.emission.color.map.channel)
    ext.KHR_materials_emissive_strength = { emissiveStrength: opts.emission ?? 1 }
  }
  // an emissive colour given in the inspector to a surface that had none
  if (e.emissive && !s.emission && (e.emissive.r > 0 || e.emissive.g > 0 || e.emissive.b > 0)) {
    out.emissiveFactor = rgb(e.emissive)
    ext.KHR_materials_emissive_strength = { emissiveStrength: e.emissiveIntensity ?? 1 }
  }

  // A top coat occupies the only clearcoat slot, so a tight lobe that would have been the coat stays in the base specular.
  const specular = s.topCoat && lobes.clearcoat ? Math.min(1, lobes.intensity + lobes.clearcoat.weight) : lobes.intensity
  ext.KHR_materials_specular = { specularFactor: e.specular ?? specular, specularColorFactor: [1, 1, 1] }

  // clearcoat: Iray's top coat, else the tighter dual lobe, on the same surface detail as the base
  const coat = s.topCoat ? { weight: s.topCoat.weight, roughness: { value: s.topCoat.roughness, map: null } } : lobes.clearcoat
  if (coat || e.clearcoat) {
    const cc: Record<string, unknown> = { clearcoatFactor: e.clearcoat ?? coat?.weight ?? 0, clearcoatRoughnessFactor: e.clearcoatRoughness ?? coat?.roughness.value ?? 0.1 }
    if (coat?.roughness.map) cc.clearcoatRoughnessTexture = info({ op: 'plain', texture: coat.roughness.map }, coat.roughness.map.channel)
    if (normal) cc.clearcoatNormalTexture = { ...normal }
    ext.KHR_materials_clearcoat = cc
  }

  // refraction
  let transmission = 0
  if (refractive) {
    transmission = s.refraction!.weight
    ext.KHR_materials_ior = { ior: s.refraction!.ior }
  }

  // Refraction wins over skin: a cornea with a translucency weight stays glass.
  if (!refractive && role && rtx) {
    // Translucency, as Iray Uber lays skin out: only (1 - Translucency Weight) of the diffuse
    // light reflects off the Base Color; the rest enters through the Translucency Color and
    // scatters back out. Genesis base colour maps are painted pale for that, and rendered as plain
    // diffuse they look grey.
    const t = s.translucency
    // Flesh without a translucency channel still scatters. Nails and teeth scatter only at their own weight.
    const weight = t ? t.weight : role === 'flesh' ? 0.5 : 0
    const tint = t?.color ?? null
    // what comes back out: the translucency colour and map under the SSS reflectance tint; or,
    // without Iray data, the base map lightly tinted towards a flesh tone
    const hue = fallbackTranslucencyColor()
    hue.multiplyScalar(1 / Math.max(hue.r, hue.g, hue.b, 1e-4))
    const scatterColor = t ? (tint ?? white()).clone().multiply(t.reflectanceTint) : white().lerp(hue, 0.25)
    // the base map: a Translucency Color map is often a pale scattering map that washes the skin
    // out lit from the front (as in the real-time view, raster.ts)
    const scatterMap = s.base.map ?? t?.map ?? null
    const scatterTexture = (color: THREE.Color) =>
      scatterMap ? info(makeup ? { op: 'base', color: scatterMap, factor: color, alpha: null, makeup } : { op: 'plain', texture: scatterMap }, scatterMap.channel) : null
    // The same albedo for both modes. A map or makeup already carries the colour, so the factor stays white
    // and the shader does not apply it twice. Volume reads this where the walk enters.
    const bakedFactor = makeup ? (scatterMap || makeup.map || makeup.weightMap ? white() : scatterColor.clone().lerp(makeup.color, makeup.weight)) : scatterColor
    const albedoTexture = () => {
      const tex = scatterTexture(scatterColor)
      if (tex) return tex
      if (makeup && (makeup.map || makeup.weightMap)) return info({ op: 'base', color: null, factor: scatterColor, alpha: null, makeup }, (makeup.map ?? makeup.weightMap)!.channel)
      return null
    }
    if (role === 'flesh' && mode === 'volume') {
      // Volumetric subsurface scattering, Iray's way: the translucent share enters (transmission =
      // weight) and random-walks through a medium with Iray's own scattering and absorption per
      // channel, which is where the warmth comes from (red is scattered and barely absorbed, blue
      // is taken out within a millimetre); the light leaves through the skin map as a diffuse
      // exit (the renderer's ptVolumeDiffuseExit), which also serves the share that reflects as
      // plain diffuse. The map is not the walk's albedo: a medium this dense and back-scattering
      // returns the light after an event or two, where an albedo fitted to the many-event diffusion
      // regime stays white.
      const v = volumeMedium(t?.subsurface ?? null)
      transmission = Math.min(0.95, weight)
      ext.KHR_materials_ior = { ior: 1.4 }
      ext.KHR_materials_volume = { thicknessFactor: 1, attenuationDistance: v.distance, attenuationColor: rgb(v.attenuation) }
      ext.KHR_materials_scatter = { scatterStrengthFactor: 1, multiscatterColorFactor: rgb(v.multiscatter), scatterAnisotropy: v.anisotropy }
      // the translucency tint (Translucency Color under the SSS reflectance tint) on the share that scatters
      const tint = white().lerp(scatterColor, transmission)
      const base = pbr.baseColorFactor as number[]
      pbr.baseColorFactor = [base[0] * tint.r, base[1] * tint.g, base[2] * tint.b, base[3]]
    } else if (weight > 0) {
      // Thin-walled scattering: the weight goes out as transmission with no volume, and
      // KHR_materials_scatter at full strength turns that share into a Lambertian lobe coloured by
      // the base map, which the renderer evaluates at the surface: no random walk, so open eye
      // sockets and mouths stay clean. Anisotropy -0.8 sends a tenth of it on through, so backlit
      // ears and fingers glow, and the rest is not lost inside the body. Makeup lies over
      // the whole skin, so the light that scatters back leaves through it too: it is baked into the
      // scatter colour as into the base colour.
      transmission = Math.min(0.95, weight)
      ext.KHR_materials_volume = { thicknessFactor: 0, attenuationColor: [1, 1, 1] }
      const sc: Record<string, unknown> = { scatterStrengthFactor: 1, multiscatterColorFactor: rgb(bakedFactor), scatterAnisotropy: -0.8 }
      const tex = albedoTexture()
      if (tex) sc.multiscatterColorTexture = tex
      ext.KHR_materials_scatter = sc
    }
  }
  if (transmission > 0) {
    ext.KHR_materials_transmission = { transmissionFactor: transmission }
    ext.KHR_materials_volume ??= { thicknessFactor: 0, attenuationColor: [1, 1, 1] }
  }

  // PBRSkin's detail layer, for our renderer: a tiled normal map in glTF's convention bending the
  // normal on top of the normal map, with a roughness multiplier, under a weight
  if (s.detail && rtx) {
    const d = s.detail
    const tiled = { tiles: d.tiles, offset: d.offset }
    const de: Record<string, unknown> = {
      detailNormalTexture: info(d.mode === 'height' ? { op: 'bump-normal', texture: d.map } : { op: 'normal', texture: d.map }, d.map.channel, { scale: d.strength, ...tiled }),
      detailWeightFactor: d.weight,
      detailRoughnessFactor: d.roughness,
    }
    if (d.weightMap) de.detailWeightTexture = info({ op: 'plain', texture: d.weightMap }, d.weightMap.channel)
    if (d.roughnessMap) de.detailRoughnessTexture = info({ op: 'plain', texture: d.roughnessMap }, d.roughnessMap.channel, tiled)
    ext.FV_materials_detail = de
  }

  // Hair cards: the highlight stretches across the strands, a band. The rotation is measured from
  // the mesh (hairAnisotropy.ts) in the renderer's convention, which turns the other way from the
  // spec's, so other tools get it negated. An authored Glossy Anisotropy of 0 keeps it round.
  const rotation = opts.anisotropyRotation
  const strength = s.kind === 'hair' && rotation !== undefined ? strandStrength(s, pbr.roughnessFactor as number, lobes.glossyShare) : null
  if (rotation !== undefined && strength !== null) {
    ext.KHR_materials_anisotropy = { anisotropyStrength: strength, anisotropyRotation: rtx ? rotation : -rotation }
  }

  out.extensions = ext
  return out
}

type Rgb = [number, number, number]

/** Jensen's skin1 (2001), per metre: reduced scattering and absorption. Red scatters furthest and is barely absorbed. */
const SKIN_SIGMA_S_M: Rgb = [740, 880, 1010]
const SKIN_SIGMA_A_M: Rgb = [32, 170, 480]

/** What a volume skin is made of, for the renderer. */
export interface VolumeMedium {
  /** attenuationDistance: puts the densest channel at exp(-1), above the shader's 0.001 log floor. */
  distance: number
  /** attenuationColor = exp(-distance * sigma_t) per channel. */
  attenuation: THREE.Color
  /** Henyey-Greenstein g (SSS Direction). */
  anisotropy: number
  /** Single-scatter albedo sigma_s / sigma_t per channel: what the walk keeps at each event. */
  albedo: Rgb
  /** multiscatterColorFactor: what the renderer's albedo inversion turns back into `albedo`. */
  multiscatter: THREE.Color
}

/**
 * The medium under a volume skin, from Iray's measurements when the surface has them (Transmitted
 * Color over its distance as absorption, SSS Color over its distance as scattering, centimetres
 * converted to metres, SSS Direction as g), otherwise Jensen's skin1. The renderer takes the
 * extinction as KHR_materials_volume attenuation and the per-event albedo through
 * KHR_materials_scatter's multiscatter colour, which its material evaluation inverts (van de Hulst
 * with the similarity correction for g) back into the single-scatter albedo; `multiscatter` is
 * chosen so that inversion lands on Iray's albedo.
 */
export function volumeMedium(sss: Subsurface | null): VolumeMedium {
  const measured = measuredCoefficients(sss)
  const sigmaS = measured?.sigmaS ?? SKIN_SIGMA_S_M
  const sigmaA = measured?.sigmaA ?? SKIN_SIGMA_A_M
  const anisotropy = measured ? sss!.direction : 0
  const sigma = [0, 1, 2].map((i) => sigmaS[i] + sigmaA[i]) as Rgb
  const peak = Math.max(...sigma)
  const distance = peak > 0 ? 1 / peak : 1
  const albedo = sigma.map((s, i) => (s > 0 ? sigmaS[i] / s : 0)) as Rgb
  return {
    distance,
    attenuation: new THREE.Color(...sigma.map((s) => Math.exp(-distance * s))),
    anisotropy,
    albedo,
    multiscatter: new THREE.Color(...albedo.map((a) => multiscatterForAlbedo(a, anisotropy))),
  }
}

/** Iray's scattering and absorption coefficients per channel (per metre), or null when the surface measures neither. */
function measuredCoefficients(sss: Subsurface | null): { sigmaS: Rgb; sigmaA: Rgb } | null {
  if (!sss) return null
  const cm = 0.01
  const dt = sss.transmittedDistance > 0 ? sss.transmittedDistance * cm : Infinity
  const ds = sss.scatterDistance > 0 ? sss.scatterDistance * cm : Infinity
  if (dt === Infinity && ds === Infinity) return null
  const transmitted = sss.transmittedColor.toArray()
  const scatter = sss.scatterColor.toArray()
  const sigmaA = [0, 1, 2].map((i) => (dt < Infinity ? -Math.log(Math.max(1e-4, transmitted[i])) / dt : 0)) as Rgb
  const sigmaS = [0, 1, 2].map((i) => (ds < Infinity ? scatter[i] / ds : 0)) as Rgb
  return Math.max(...sigmaA, ...sigmaS) > 0 ? { sigmaS, sigmaA } : null
}

/**
 * The renderer's multiToSingleScatterAlbedo (pbr_material_eval.h.slang): the single-scatter
 * albedo a semi-infinite medium needs for a multiple-scattering albedo `rho`, van de Hulst's fit
 * with the similarity correction for g.
 */
export function singleScatterAlbedo(rho: number, g: number): number {
  const s = 4.09712 + 4.20863 * rho - Math.sqrt(9.59217 + 41.6808 * rho + 17.7126 * rho * rho)
  return Math.min(1, Math.max(0, (1 - s * s) / (1 - g * s * s)))
}

/** The multiscatter colour channel whose inversion gives the single-scatter `albedo`; the fit is monotonic, so by bisection. */
export function multiscatterForAlbedo(albedo: number, g: number): number {
  if (albedo >= singleScatterAlbedo(1, g)) return 1
  if (albedo <= singleScatterAlbedo(0, g)) return 0
  let lo = 0
  let hi = 1
  for (let i = 0; i < 48; i++) {
    const mid = (lo + hi) / 2
    if (singleScatterAlbedo(mid, g) < albedo) lo = mid
    else hi = mid
  }
  return (lo + hi) / 2
}

const tints = new Map<number, THREE.Color>()
function temperatureTintCached(kelvin: number): THREE.Color {
  let c = tints.get(kelvin)
  if (!c) tints.set(kelvin, (c = temperatureTint(kelvin)))
  return c
}

/** Extensions and fields at their glTF defaults, which a file leaves out. */
const DEFAULTS: Record<string, Record<string, unknown>> = {
  KHR_materials_specular: { specularFactor: 1, specularColorFactor: [1, 1, 1] },
  KHR_materials_emissive_strength: { emissiveStrength: 1 },
}

const same = (a: unknown, b: unknown) => JSON.stringify(a) === JSON.stringify(b)

/** The material as written into a GLB: extensions at their defaults left out, as GLTFExporter leaves them. */
export function forGlb(m: GltfMaterial): GltfMaterial {
  const out = { ...m }
  const ext = { ...(m.extensions as Record<string, unknown>) }
  for (const [name, def] of Object.entries(DEFAULTS)) if (ext[name] && same(ext[name], def)) delete ext[name]
  if (Object.keys(ext).length) out.extensions = ext
  else delete out.extensions
  const pbr = { ...(m.pbrMetallicRoughness as Record<string, unknown>) }
  if (same(pbr.baseColorFactor, [1, 1, 1, 1])) delete pbr.baseColorFactor
  out.pbrMetallicRoughness = pbr
  if (out.alphaMode === 'OPAQUE') delete out.alphaMode
  if (!out.doubleSided) delete out.doubleSided
  if (same(out.emissiveFactor, [0, 0, 0])) delete out.emissiveFactor
  return out
}

/** Every extension a live edit can switch off: sent as null (a JSON merge patch removes it) when the material lacks it. */
const LIVE_EXTENSIONS = [
  'KHR_materials_emissive_strength',
  'KHR_materials_clearcoat',
  'KHR_materials_transmission',
  'KHR_materials_volume',
  'KHR_materials_ior',
  'KHR_materials_specular',
  'KHR_materials_scatter',
  'KHR_materials_sheen',
  'KHR_materials_anisotropy',
  'KHR_materials_diffuse_transmission',
  'FV_materials_detail',
]

/**
 * The material as a live edit: factors only, with texture slots left out (the renderer keeps the
 * textures it loaded) and absent extensions set to null so switching one off reaches it.
 */
/**
 * What the material's texture slots ask the cooker to bake into its images: each slot's operation,
 * its factors, makeup, bump strength and transform, with the textures themselves left out. Two
 * materials of the same images whose signatures agree have the same cooked images, so a live
 * `set_material` (which never carries textures) can stand in for a new export; where they differ,
 * a colour or a strength is part of an image and only an export gets it right.
 */
export function bakedSignature(m: GltfMaterial): string {
  const slots: unknown[] = []
  const walk = (v: unknown, path: string) => {
    if (Array.isArray(v)) v.forEach((x, i) => walk(x, `${path}[${i}]`))
    else if (v && typeof v === 'object') {
      const o = v as Record<string, unknown>
      if ('slot' in o) {
        slots.push([path, o.slot, o.texCoord, o.extensions])
        return
      }
      for (const [k, x] of Object.entries(o)) walk(x, `${path}.${k}`)
    }
  }
  walk(m, '')
  return JSON.stringify(slots, (_k, v) => (v?.isTexture ? 'texture' : v?.isColor ? v.getHex() : v))
}

export function forLive(m: GltfMaterial): GltfMaterial {
  const strip = (v: unknown): unknown => {
    if (Array.isArray(v)) return v.map(strip)
    if (v && typeof v === 'object') {
      const o = v as Record<string, unknown>
      if ('slot' in o) {
        const rest = { ...o }
        delete rest.slot
        delete rest.texCoord
        delete rest.extensions
        return Object.keys(rest).length ? rest : undefined
      }
      const out: Record<string, unknown> = {}
      for (const [k, x] of Object.entries(o)) {
        const y = strip(x)
        if (y !== undefined) out[k] = y
      }
      return out
    }
    return v
  }
  const out = strip(m) as GltfMaterial
  const ext = { ...((out.extensions as Record<string, unknown>) ?? {}) }
  for (const name of LIVE_EXTENSIONS) ext[name] ??= null
  out.extensions = ext
  delete out.name
  return out
}
