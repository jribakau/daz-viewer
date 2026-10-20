// One set of rules for how a viewer material looks to the native RTX renderer. The GLB export
// (export.ts) and the live material edits (sync.ts) both go through `prepareMaterial`, so the two
// cannot drift apart.

import * as THREE from 'three/webgpu'
import { isSkin, readSkin } from '../materials/skin'
import { DAZ_BUMP_SCALE } from '../materials/constants'
import { layersOf } from '../materials/layers'
import { physicalEmission } from '../loaders/dson/emission'

/** glTF extensions the stock GLTFExporter has no writer for; RtxMaterialsPlugin writes them. */
export interface RtxExtras {
  scatter?: { strength: number; color: [number, number, number]; texture: THREE.Texture | null; anisotropy: number }
  diffuseTransmission?: { factor: number; color: [number, number, number]; texture: THREE.Texture | null }
  /**
   * PBRSkin's detail layer as FV_materials_detail (the RTX renderer fork): a tiled normal map in
   * glTF's convention (export.ts converts the layer's map), bending the surface's normal under a
   * weight, with a roughness multiplier.
   */
  detail?: {
    normal: THREE.Texture
    scale: number
    tiles: [number, number]
    offset: [number, number]
    weight: number
    weightTexture: THREE.Texture | null
    roughness: number
    roughnessTexture: THREE.Texture | null
  }
}

/** How skin is sent to the path tracer: thin translucency (robust) or volumetric scattering. */
export type SkinMode = 'thin' | 'volume'
let skinMode: SkinMode = 'thin'
export function setSkinMode(mode: SkinMode) {
  skinMode = mode
}

const COPY_KEYS = [
  'color',
  'map',
  'emissive',
  'emissiveMap',
  'emissiveIntensity',
  'normalMap',
  'normalScale',
  'roughness',
  'roughnessMap',
  'metalness',
  'metalnessMap',
  'aoMap',
  'aoMapIntensity',
  'opacity',
  'transparent',
  'alphaTest',
  'side',
  'vertexColors',
  'clearcoat',
  'clearcoatRoughness',
  'clearcoatMap',
  'clearcoatRoughnessMap',
  'clearcoatNormalMap',
  'clearcoatNormalScale',
  'sheen',
  'sheenColor',
  'sheenRoughness',
  'sheenColorMap',
  'transmission',
  'transmissionMap',
  'thickness',
  'thicknessMap',
  'attenuationColor',
  'attenuationDistance',
  'ior',
  'specularIntensity',
  'specularColor',
  'specularIntensityMap',
  'specularColorMap',
  'iridescence',
  'iridescenceIOR',
  'anisotropy',
  'anisotropyRotation',
  'dispersion',
] as const

function copyProps(from: THREE.Material, to: THREE.MeshPhysicalMaterial) {
  const src = from as unknown as Record<string, unknown>
  const dst = to as unknown as Record<string, unknown>
  for (const k of COPY_KEYS) {
    if (!(k in src) || src[k] === undefined || src[k] === null) continue
    const v = src[k]
    const d = dst[k] as { copy?: (x: unknown) => void } | undefined
    if (d && typeof d === 'object' && typeof d.copy === 'function') d.copy(v)
    else dst[k] = v
  }
}

/**
 * glTF normal scale for a bump map exported as a derived normal map (export.ts): the DAZ bump
 * strength, whose unit slope the texture cooker builds in. Null without a bump map.
 */
export function bumpNormalScale(m: THREE.Material): number | null {
  const s = m as THREE.MeshStandardMaterial
  if (!s.bumpMap) return null
  return THREE.MathUtils.clamp(s.bumpScale / DAZ_BUMP_SCALE, 0, 2)
}

/** The glTF normal scale a material exports with: its normal map's, else its bump map's. */
export function normalScaleOf(m: THREE.Material): number | null {
  const s = m as THREE.MeshStandardMaterial
  if (s.normalMap) return Math.abs(s.normalScale.x)
  return bumpNormalScale(m)
}

/**
 * The viewer material as a plain MeshPhysicalMaterial plus extension data, with the RTX rules
 * applied: hashed and cut-out alpha become MASK, refractive surfaces become opaque, skin gets
 * thin-walled or volume scattering. Textures are shared references; the alpha-map merge and the
 * bump-to-normal conversion (which make new textures) are the exporter's job. `target` 'file'
 * (a GLB for other tools) leaves skin a plain PBR material: its scattering would read as glass
 * elsewhere.
 */
export function prepareMaterial(src: THREE.Material, target: 'rtx' | 'file' = 'rtx'): { material: THREE.MeshPhysicalMaterial; extras: RtxExtras } {
  const m = new THREE.MeshPhysicalMaterial({ name: src.name })
  copyProps(src, m)
  // Iray emitters at their physical brightness; the real-time view shows a plain glow
  m.emissiveIntensity = physicalEmission(src)
  const s = src as THREE.MeshPhysicalMaterial

  // alpha: hashed (DAZ hair, lashes) goes to the RTX renderer as BLEND, whose any-hit shader
  // ignores a hit with probability 1 - alpha: alpha hashing by another name, so the soft strand
  // edges survive. MASK would cut them at the threshold. A GLB for other tools gets MASK, since
  // their blending sorts rather than hashes. Cutouts become MASK, blended stays BLEND.
  if (s.alphaHash) {
    m.transparent = target === 'rtx'
    m.alphaTest = target === 'rtx' ? 0 : 0.5
  }
  if (s.alphaMap && !m.transparent && m.alphaTest === 0) m.alphaTest = 0.5
  // Refractive surfaces (corneas, eye moisture, glass) are made nearly invisible for the raster
  // view, whose transmission is approximate. A path tracer refracts them properly, and BLEND alpha
  // would let most rays pass without meeting the surface: the eyes lose their highlight and the
  // cornea its bulge. They go out opaque, with transmission doing the work.
  if (m.transmission > 0 && !s.alphaMap) {
    m.transparent = false
    m.opacity = 1
    m.alphaTest = 0
  }
  // glTF sheen has no intensity, only a colour, and GLTFExporter writes three's sheenColor without
  // its `sheen` weight. Skin's faint 0.25 peach sheen would arrive at full strength and tint the
  // whole figure pink, so the weight goes into the colour.
  if (m.sheen > 0) {
    m.sheenColor.multiplyScalar(Math.min(1, m.sheen))
    m.sheen = 1
  }
  // bump maps have no glTF equivalent; normal maps carry through

  const extras: RtxExtras = {}
  if (isSkin(src)) {
    const p = readSkin(src)
    const tint = new THREE.Color(p.sssColor)
    const iray = src.userData.iray
    m.roughness = Math.max(m.roughness, 0.35)
    // The raster skin's sheen is a stand-in for peach fuzz under rasterised lighting. A path
    // tracer's sheen lobe also takes energy from the diffuse layer, which darkened RTX skin by
    // about a tenth, so it stays raster-only.
    m.sheen = 0
    if (target === 'file') {
      // plain PBR skin for other tools
    } else if (skinMode === 'volume') {
      // Volumetric subsurface scattering (KHR_materials_volume + _scatter): light refracts in,
      // random-walks through a medium coloured by the skin texture, and exits. Physically the
      // better model, but it needs closed meshes: through eye sockets and mouth openings the walk
      // escapes and leaves dark blotches.
      m.transmission = 1
      m.ior = 1.4
      m.thickness = 1 // mesh units: DAZ figures are in centimetres under a 0.01 scale
      // sigma_t = -ln(attenuationColor) / attenuationDistance: about a millimetre of mean free
      // path, longer for red than blue. The real-time "Strength" slider widens it.
      m.attenuationDistance = 0.001 * (0.5 + Math.min(p.sssScale, 12) / 4) // metres
      m.attenuationColor.setRGB(0.35, 0.12, 0.08)
      extras.scatter = {
        strength: 1,
        color: [0.6 + 0.4 * tint.r, 0.6 + 0.4 * tint.g, 0.6 + 0.4 * tint.b],
        texture: iray?.map ?? s.map ?? null,
        anisotropy: 0,
      }
    } else {
      // Thin-walled scattering, as Iray Uber lays skin out: only (1 - Translucency Weight) of
      // the diffuse light reflects off the Base Color; the rest enters through the Translucency
      // Color and scatters back out of the skin. Genesis base colour maps are painted pale for
      // that, and rendered as plain diffuse they look grey. Here the weight goes out as
      // transmission with no volume (thickness 0), and KHR_materials_scatter at full strength
      // turns that share into a Lambertian lobe coloured by the Translucency Color map, which the
      // renderer's thin-walled mode evaluates at the surface: no random walk, so open eye sockets
      // and mouths stay clean. Anisotropy -0.8 sends a tenth of it on through, so backlit ears
      // and fingers glow, and the rest is not lost inside the body. Without Iray values (FBX
      // figures) half the light scatters off the base map, lightly tinted towards the SSS colour.
      const hue = tint.clone().multiplyScalar(1 / Math.max(tint.r, tint.g, tint.b, 1e-4))
      const weight = iray ? iray.weight : 0.5
      const color = iray ? iray.color : new THREE.Color(1, 1, 1).lerp(hue, 0.25)
      if (weight > 0) {
        m.transmission = Math.min(0.95, weight)
        m.thickness = 0
        extras.scatter = {
          strength: 1,
          color: [color.r, color.g, color.b],
          texture: iray?.map ?? s.map ?? null,
          anisotropy: -0.8,
        }
      }
    }
  }
  return { material: m, extras }
}

const rgb = (c: THREE.Color): [number, number, number] => [c.r, c.g, c.b]

/** The scatter colour factor as exported: makeup is baked into it as into the base colour (export.ts). */
function scatterColor(src: THREE.Material, sc: NonNullable<RtxExtras['scatter']>): [number, number, number] {
  const mk = layersOf(src)?.makeup
  if (!mk) return sc.color
  if (sc.texture || mk.map || mk.weightMap) return [1, 1, 1]
  return rgb(new THREE.Color(...sc.color).lerp(mk.color, mk.weight))
}

/**
 * The factors of a viewer material as a partial glTF material, for the renderer's live
 * `set_material`. Mirrors what GLTFExporter writes for the same material, with explicit "off"
 * values so switching a feature off reaches the renderer too. Texture slots are left alone.
 */
export function liveMaterial(src: THREE.Material): Record<string, unknown> {
  const { material: m, extras } = prepareMaterial(src)
  const s = src as THREE.MeshPhysicalMaterial
  const alphaMode = m.transparent ? 'BLEND' : m.alphaTest > 0 ? 'MASK' : 'OPAQUE'
  const ext: Record<string, unknown> = {
    KHR_materials_emissive_strength: { emissiveStrength: m.emissiveIntensity },
    KHR_materials_clearcoat: { clearcoatFactor: m.clearcoat, clearcoatRoughnessFactor: m.clearcoatRoughness },
    KHR_materials_sheen: m.sheen > 0 ? { sheenColorFactor: rgb(m.sheenColor), sheenRoughnessFactor: m.sheenRoughness } : { sheenColorFactor: [0, 0, 0] },
    KHR_materials_transmission: { transmissionFactor: m.transmission },
    KHR_materials_volume:
      m.transmission > 0
        ? { thicknessFactor: m.thickness, attenuationDistance: Number.isFinite(m.attenuationDistance) ? m.attenuationDistance : null, attenuationColor: rgb(m.attenuationColor) }
        : { thicknessFactor: 0 },
    KHR_materials_ior: { ior: m.ior },
    KHR_materials_specular: { specularFactor: m.specularIntensity, specularColorFactor: rgb(m.specularColor) },
    KHR_materials_diffuse_transmission: extras.diffuseTransmission
      ? { diffuseTransmissionFactor: extras.diffuseTransmission.factor, diffuseTransmissionColorFactor: extras.diffuseTransmission.color }
      : { diffuseTransmissionFactor: 0 },
    KHR_materials_scatter: extras.scatter
      ? { scatterStrengthFactor: extras.scatter.strength, multiscatterColorFactor: scatterColor(src, extras.scatter), scatterAnisotropy: extras.scatter.anisotropy }
      : null,
  }
  // PBRSkin makeup is baked into the exported base colour with the colour factor (export.ts), so
  // the factor that went out is white, or the blended colour when nothing needed a texture
  const mk = layersOf(src)?.makeup
  const base = !mk ? m.color : s.map || mk.map || mk.weightMap ? new THREE.Color(1, 1, 1) : m.color.clone().lerp(mk.color, mk.weight)
  const out: Record<string, unknown> = {
    pbrMetallicRoughness: { baseColorFactor: [...rgb(base), m.opacity], metallicFactor: m.metalness, roughnessFactor: m.roughness },
    emissiveFactor: rgb(m.emissive),
    alphaMode,
    alphaCutoff: alphaMode === 'MASK' ? m.alphaTest : 0.5,
    doubleSided: m.side === THREE.DoubleSide,
    extensions: ext,
  }
  const normalScale = normalScaleOf(src)
  if (normalScale !== null) out.normalTexture = { scale: normalScale }
  m.dispose()
  return out
}
