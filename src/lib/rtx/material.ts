// Materials from formats other than DAZ, as the RTX renderer sees them, and the live edit of any
// material. The GLB export (export.ts) and the live edits (sync.ts) share these rules.

import * as THREE from 'three/webgpu'
import { physicalEmission } from '../loaders/dson/emission'
import { forLive, surfaceFor, toGltf } from './gltf'
import { anisotropyRotationOf } from './hairAnisotropy'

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
 * A material from another format (glTF, OBJ, FBX without DAZ surfaces) as the RTX renderer should
 * see it: the stock glTF conversion of a copy, with the rules a path tracer needs. Hashed alpha
 * goes out as BLEND (the renderer's any-hit traces it stochastically, which is alpha hashing) or
 * as MASK in a file for other tools; refractive surfaces go out opaque, since their raster alpha
 * only stands in for transmission; emitters at their physical brightness. DAZ surfaces don't come
 * here: their material is written from the Surface (gltf.ts).
 */
export function prepareMaterial(src: THREE.Material, target: 'rtx' | 'file' = 'rtx'): THREE.MeshPhysicalMaterial {
  const m = new THREE.MeshPhysicalMaterial({ name: src.name })
  copyProps(src, m)
  m.emissiveIntensity = physicalEmission(src)
  const s = src as THREE.MeshPhysicalMaterial
  if (s.alphaHash) {
    m.transparent = target === 'rtx'
    m.alphaTest = target === 'rtx' ? 0 : 0.5
  }
  if (s.alphaMap && !m.transparent && m.alphaTest === 0) m.alphaTest = 0.5
  if (m.transmission > 0 && !s.alphaMap) {
    m.transparent = false
    m.opacity = 1
    m.alphaTest = 0
  }
  // glTF sheen has no intensity, only a colour, and GLTFExporter writes three's sheenColor without
  // its `sheen` weight: the weight goes into the colour
  if (m.sheen > 0) {
    m.sheenColor.multiplyScalar(Math.min(1, m.sheen))
    m.sheen = 1
  }
  return m
}

const rgb = (c: THREE.Color): [number, number, number] => [c.r, c.g, c.b]

/**
 * The factors of a viewer material as a partial glTF material, for the renderer's live
 * `set_material`: the same material the export wrote, without its textures, which the renderer
 * keeps. A DAZ surface's comes from toGltf; another format's mirrors the stock conversion, with
 * explicit "off" values so switching a feature off reaches the renderer too.
 */
export function liveMaterial(src: THREE.Material): Record<string, unknown> {
  const surface = surfaceFor(src)
  if (surface) return forLive(toGltf(surface, { target: 'rtx', emission: physicalEmission(src), anisotropyRotation: anisotropyRotationOf(src) }))
  const m = prepareMaterial(src)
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
  }
  const out: Record<string, unknown> = {
    pbrMetallicRoughness: { baseColorFactor: [...rgb(m.color), m.opacity], metallicFactor: m.metalness, roughnessFactor: m.roughness },
    emissiveFactor: rgb(m.emissive),
    alphaMode,
    alphaCutoff: alphaMode === 'MASK' ? m.alphaTest : 0.5,
    doubleSided: m.side === THREE.DoubleSide,
    extensions: ext,
  }
  if (m.normalMap) out.normalTexture = { scale: Math.abs(m.normalScale.x) }
  m.dispose()
  return out
}
