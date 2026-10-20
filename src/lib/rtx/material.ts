// One set of rules for how a viewer material looks to the native RTX renderer. The GLB export
// (export.ts) and the live material edits (sync.ts) both go through `prepareMaterial`, so the two
// cannot drift apart.

import * as THREE from 'three/webgpu'
import { isSkin, readSkin } from '../materials/skin'
import { physicalEmission } from '../loaders/dson/emission'

/** glTF extensions the stock GLTFExporter has no writer for; RtxMaterialsPlugin writes them. */
export interface RtxExtras {
  scatter?: { strength: number; color: [number, number, number]; texture: THREE.Texture | null; anisotropy: number }
  diffuseTransmission?: { factor: number; color: [number, number, number]; texture: THREE.Texture | null }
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
 * The viewer material as a plain MeshPhysicalMaterial plus extension data, with the RTX rules
 * applied: hashed and cut-out alpha become MASK, skin gets translucency or volume scattering.
 * Textures are shared references; the alpha-map merge (which makes a new texture) is the
 * exporter's job.
 */
export function prepareMaterial(src: THREE.Material): { material: THREE.MeshPhysicalMaterial; extras: RtxExtras } {
  const m = new THREE.MeshPhysicalMaterial({ name: src.name })
  copyProps(src, m)
  // Iray emitters at their physical brightness; the real-time view shows a plain glow
  m.emissiveIntensity = physicalEmission(src)
  const s = src as THREE.MeshPhysicalMaterial

  // alpha: hashed (DAZ hair, lashes) and cutouts become MASK, blended stays BLEND
  if (s.alphaHash) {
    m.alphaTest = 0.5
    m.transparent = false
  }
  if (s.alphaMap && !m.transparent && m.alphaTest === 0) m.alphaTest = 0.5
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
    m.roughness = Math.max(m.roughness, 0.35)
    // The raster skin's sheen is a stand-in for peach fuzz under rasterised lighting. A path
    // tracer's sheen lobe also takes energy from the diffuse layer, which darkened RTX skin by
    // about a tenth, so it stays raster-only.
    m.sheen = 0
    if (skinMode === 'volume') {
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
        texture: s.map ?? null,
        anisotropy: 0,
      }
    } else {
      // Thin translucency (KHR_materials_diffuse_transmission): part of the diffuse light passes
      // through the surface, tinted by the skin texture and the scatter colour. No volume, so it
      // works on open meshes; backlit ears, nostrils and fingers glow as in DAZ's Iray skin.
      // A figure is a closed shell, so transmitted light enters the body and is mostly absorbed
      // there: a strong factor or a deep red tint makes front-lit skin dark and orange. Kept to
      // about a tenth, tinted only lightly towards the scatter colour.
      const hue = tint.clone().multiplyScalar(1 / Math.max(tint.r, tint.g, tint.b, 1e-4))
      const c = new THREE.Color(1, 1, 1).lerp(hue, 0.25)
      extras.diffuseTransmission = {
        factor: Math.min(0.3, 0.03 * p.sssScale),
        color: [c.r, c.g, c.b],
        texture: s.map ?? null,
      }
    }
  }
  return { material: m, extras }
}

const rgb = (c: THREE.Color): [number, number, number] => [c.r, c.g, c.b]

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
      ? { scatterStrengthFactor: extras.scatter.strength, multiscatterColorFactor: extras.scatter.color, scatterAnisotropy: extras.scatter.anisotropy }
      : null,
  }
  const out: Record<string, unknown> = {
    pbrMetallicRoughness: { baseColorFactor: [...rgb(m.color), m.opacity], metallicFactor: m.metalness, roughnessFactor: m.roughness },
    emissiveFactor: rgb(m.emissive),
    alphaMode,
    alphaCutoff: alphaMode === 'MASK' ? m.alphaTest : 0.5,
    doubleSided: m.side === THREE.DoubleSide,
    extensions: ext,
  }
  if (s.normalMap) out.normalTexture = { scale: Math.abs(m.normalScale.x) }
  m.dispose()
  return out
}
