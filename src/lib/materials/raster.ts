// The real-time material for a Surface. This is the one place the real-time view's compromises
// live: wrap-lighting skin instead of subsurface scattering, a sheen standing in for peach fuzz,
// refractive surfaces made nearly invisible because raster transmission is approximate, cutouts
// hashed because sorting is not. The RTX export derives its own material from the same Surface
// (rtx/), so none of this has to be undone there.

import * as THREE from 'three/webgpu'
import { createSkinMaterial } from './skin'
import { applyLayers } from './layers'
import { setSurface, type Surface } from './surface'
import { DAZ_BUMP_SCALE } from './constants'
import { temperatureTint } from '../loaders/dson/emission'

const clamp = THREE.MathUtils.clamp

/**
 * Builds the real-time material. `from` is an existing material to rework in place (an FBX
 * material under a name preset), which keeps fields the surface doesn't carry, such as vertex
 * colours; without it the material is new.
 */
export function toRaster(s: Surface, from?: THREE.MeshStandardMaterial): THREE.Material {
  const m = (from ?? new THREE.MeshPhysicalMaterial()) as THREE.MeshPhysicalMaterial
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
  m.roughness = s.glossy.roughness.value
  m.roughnessMap = s.glossy.roughness.map

  // Specular at normal incidence. Reflectivity 0.5 is a plain dielectric (4%), which is three's
  // specularIntensity 1. The glossy layer and the broader of the two dual lobes add up into the
  // main lobe; the tighter dual lobe becomes a clearcoat, the one extra lobe three has, so skin
  // keeps Iray's sharp wet highlight over its broad one.
  const glossF = s.glossy.weight * s.glossy.reflectivity * 2
  type Lobe = { r: number; map: THREE.Texture | null; share: number }
  let dualF = 0
  let lobes: { tight: Lobe; broad: Lobe } | null = null
  if (s.dual) {
    const l1: Lobe = { r: s.dual.lobe1.value, map: s.dual.lobe1.map, share: s.dual.ratio }
    const l2: Lobe = { r: s.dual.lobe2.value, map: s.dual.lobe2.map, share: 1 - s.dual.ratio }
    lobes = l1.r <= l2.r ? { tight: l1, broad: l2 } : { tight: l2, broad: l1 }
    dualF = s.dual.weight * s.dual.reflectivity * 2
  }
  m.specularIntensity = clamp(glossF + dualF * (1 - (lobes?.tight.share ?? 0)), 0, 1)
  if (lobes && glossF <= 0.01 && dualF > 0) {
    // no glossy layer: the main lobe is the broad dual lobe
    m.roughness = lobes.broad.r
    m.roughnessMap = lobes.broad.map
  }
  if (lobes) {
    const tightF = dualF * lobes.tight.share
    if (tightF > 0.01 && lobes.tight.r < m.roughness - 0.05) {
      m.clearcoat = Math.min(1, tightF)
      m.clearcoatRoughness = lobes.tight.r
      m.clearcoatRoughnessMap = lobes.tight.map
    }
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
  if (s.shader === 'preset' && s.kind === 'hair') {
    // FBX hair carries no sheen of its own; a little gives it its anisotropic shine
    m.sheen = 0.5
    m.sheenRoughness = 0.35
    m.sheenColor.copy(m.color).multiplyScalar(0.8)
  }

  const transW = s.translucency?.weight ?? 0
  const notSkin = s.kind === 'other' || s.kind === 'hair' || s.kind === 'lashes'
  if ((transW > 0.15 && !notSkin) || s.kind === 'skin' || (s.shader === 'pbrskin' && !notSkin && s.kind !== 'cornea')) {
    const tint = s.translucency?.color ?? null
    const skin = createSkinMaterial(m, tint ? { sssColor: `#${tint.getHexString()}`, sssScale: 2 + transW * 3 } : {}, s.translucency?.map ?? null)
    // the Iray values themselves, for the RTX export, which models the translucency as Iray does
    if (s.translucency) {
      skin.userData.iray = { weight: transW, color: (tint ?? new THREE.Color(1, 1, 1)).clone().multiply(s.translucency.reflectanceTint), map: s.translucency.map }
    }
    if (s.detail || s.makeup) applyLayers(skin, { detail: s.detail, makeup: s.makeup })
    setSurface(skin, s)
    return skin
  }
  if (s.kind === 'eye') m.roughness = Math.min(m.roughness, 0.35)
  m.userData.surface = s.kind
  setSurface(m, s)
  return m
}
