// The real-time material for a Surface. This is the one place the real-time view's compromises
// live: wrap-lighting skin instead of subsurface scattering, a sheen standing in for peach fuzz,
// refractive surfaces made nearly invisible because raster transmission is approximate, cutouts
// hashed because sorting is not. The RTX export derives its own material from the same Surface
// (rtx/), so none of this has to be undone there.

import * as THREE from 'three/webgpu'
import { createSkinMaterial } from './skin'
import { applyLayers } from './layers'
import { setSurface, type Surface } from './surface'
import { hairTranslucency, isSkinSurface, specularLobes } from './lobes'
import { DAZ_BUMP_SCALE } from './constants'
import { temperatureTint } from '../loaders/dson/emission'

/**
 * Builds the real-time material. `from` is an existing material to rework in place (an FBX
 * material under a name preset), which keeps fields the surface doesn't carry, such as vertex
 * colours; without it the material is new.
 */
export function toRaster(s: Surface, from?: THREE.MeshStandardMaterial): THREE.Material {
  // a node material, so PBRSkin's layers can go on it; it costs nothing until a node is set
  const m = (from ?? new THREE.MeshPhysicalNodeMaterial()) as unknown as THREE.MeshPhysicalMaterial
  m.name = s.name
  if (s.shader === 'preset') m.userData.surface = s.kind
  m.color.copy(s.base.color)
  m.map = s.base.map
  m.opacity = s.opacity.value
  m.alphaMap = s.opacity.map
  m.normalMap = s.normal?.map ?? null
  if (s.normal) m.normalScale.set(s.normal.strength, s.normal.strength)
  m.bumpMap = s.bump?.map ?? null
  // DAZ bump strength is 0..1+ with a ±mm range; three's bumpScale is in texture-height units
  if (s.bump) m.bumpScale = s.bump.strength * DAZ_BUMP_SCALE
  // one specular lobe plus a clearcoat for Iray's layers (lobes.ts)
  const lobes = specularLobes(s)
  m.roughness = lobes.roughness.value
  m.roughnessMap = lobes.roughness.map
  m.specularIntensity = lobes.intensity
  if (lobes.clearcoat) {
    m.clearcoat = lobes.clearcoat.weight
    m.clearcoatRoughness = lobes.clearcoat.roughness.value
    m.clearcoatRoughnessMap = lobes.clearcoat.roughness.map
  }

  m.metalness = s.metallic.value
  m.metalnessMap = s.metallic.map

  if (s.refraction && s.refraction.weight > 0.05) {
    m.transmission = s.refraction.weight
    m.ior = s.refraction.ior
    m.thickness = 0
    m.roughness = Math.min(m.roughness, 0.1)
    // raster transmission is approximate; keep these surfaces nearly invisible there
    m.transparent = true
    m.opacity = Math.min(m.opacity, 0.15)
    m.depthWrite = false
  }

  if (s.topCoat) {
    m.clearcoat = s.topCoat.weight
    m.clearcoatRoughness = s.topCoat.roughness
    // The top coat took the only clearcoat slot, so the tight lobe's energy goes back into the base specular.
    if (lobes.clearcoat) m.specularIntensity = Math.min(1, m.specularIntensity + lobes.clearcoat.weight)
  }
  // the extra lobe sits on the same surface detail as the main one (bump maps have no clearcoat
  // form in three; the RTX export derives one)
  if (m.clearcoat > 0 && m.normalMap) {
    m.clearcoatNormalMap = m.normalMap
    m.clearcoatNormalScale.copy(m.normalScale)
  }

  if (s.emission) {
    m.emissive.copy(s.emission.color.color).multiply(temperatureTint(s.emission.temperature))
    m.emissiveMap = s.emission.color.map
    // resolved against the scene's exposure once the model is built (emission.ts)
    if (s.emission.luminance) m.userData.emission = s.emission.luminance
  }

  if (m.alphaMap || (m.opacity < 1 && !m.transparent) || (s.shader === 'preset' && (s.kind === 'hair' || s.kind === 'lashes'))) {
    // hair, lashes, cutout clothing: alpha hashing sorts itself out and TRAA smooths it
    m.alphaHash = true
    m.transparent = false
    m.alphaTest = 0
    m.side = THREE.DoubleSide
    m.depthWrite = true
  }
  if (s.twoSided) m.side = THREE.DoubleSide
  if (s.shader === 'preset' && s.kind === 'hair') {
    // FBX hair carries no sheen of its own; a little gives it its anisotropic shine
    m.sheen = 0.5
    m.sheenRoughness = 0.35
    m.sheenColor.copy(m.color).multiplyScalar(0.8)
  }

  const transW = s.translucency?.weight ?? 0
  if (isSkinSurface(s)) {
    // the base map as it is, and the scattering tinted by it too: DAZ skin is a volume, and its
    // translucency doesn't lighten it lit from the front. The Translucency Color map is often a
    // pale, grey scattering map, which washes the skin out wherever it is laid over the base.
    const tint = s.translucency?.color ?? null
    const skin = createSkinMaterial(m, tint ? { sssColor: `#${tint.getHexString()}`, sssScale: 2 + transW * 3 } : {})
    if (s.detail || s.makeup) applyLayers(skin, { detail: s.detail, makeup: s.makeup })
    setSurface(skin, s)
    return skin
  }
  if (s.kind === 'eye') m.roughness = Math.min(m.roughness, 0.35)
  const hairTint = from ? null : hairTranslucency(s)
  if (hairTint) applyLayers(m as unknown as THREE.MeshPhysicalNodeMaterial, { detail: null, makeup: hairTint })
  m.userData.surface = s.kind
  setSurface(m, s)
  return m
}
