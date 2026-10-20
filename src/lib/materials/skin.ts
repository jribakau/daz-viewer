// Skin: three's MeshSSSNodeMaterial (wrap + back-scatter translucency, Barré-Brisebois 2011).
// It extends MeshPhysicalNodeMaterial, so the path tracer still reads its colour, maps and
// roughness; only the scattering term is raster-only.

import * as THREE from 'three/webgpu'
import { texture, uniform, vec3 } from 'three/tsl'

export interface SkinParams {
  sssColor: string
  sssScale: number
  sssPower: number
  sssDistortion: number
  sssAmbient: number
  sssAttenuation: number
}

export const defaultSkin: SkinParams = {
  sssColor: '#ff5a3c',
  sssScale: 3,
  sssPower: 2,
  sssDistortion: 0.15,
  sssAmbient: 0.06,
  sssAttenuation: 0.6,
}

/** Uniform handles kept on the material so the inspector edits them without recompiling. */
export interface SkinUniforms {
  color: { value: THREE.Color }
  scale: { value: number }
  power: { value: number }
  distortion: { value: number }
  ambient: { value: number }
  attenuation: { value: number }
}

/**
 * The Iray Uber translucency a DAZ skin was built from, for a renderer that models it itself (the
 * RTX export). Iray reflects only (1 - weight) of the diffuse light off the Base Color; the rest
 * enters through the Translucency Color and scatters back out.
 */
export interface IraySkin {
  /** Translucency Weight, 0..1. */
  weight: number
  /** Translucency Color times SSS Reflectance Tint, linear. */
  color: THREE.Color
  /** Translucency Color map, or null for a plain colour. */
  map: THREE.Texture | null
}

export type SkinMaterial = THREE.MeshSSSNodeMaterial & { userData: { kind: 'skin'; sss: SkinUniforms; iray?: IraySkin } }

export function isSkin(m: THREE.Material): m is SkinMaterial {
  return m.userData?.kind === 'skin'
}

const COPY = ['map', 'normalMap', 'bumpMap', 'roughnessMap', 'alphaMap', 'aoMap', 'emissiveMap', 'clearcoatNormalMap', 'clearcoatRoughnessMap'] as const

/**
 * Builds a skin material from an existing PBR material, copying maps and base values.
 * `translucencyMap` (DAZ "Translucency Color" / SSS map) tints the scatter when present;
 * otherwise the diffuse map does, which reads as believable flesh for most figures.
 */
export function createSkinMaterial(
  from: THREE.MeshStandardMaterial,
  params: Partial<SkinParams> = {},
  translucencyMap: THREE.Texture | null = null,
): SkinMaterial {
  const p = { ...defaultSkin, ...params }
  const m = new THREE.MeshSSSNodeMaterial() as SkinMaterial
  m.name = from.name
  m.color.copy(from.color)
  for (const key of COPY) {
    const t = (from as unknown as Record<string, THREE.Texture | null>)[key]
    if (t) (m as unknown as Record<string, THREE.Texture | null>)[key] = t
  }
  m.normalScale.copy(from.normalScale)
  m.bumpScale = from.bumpScale
  m.roughness = THREE.MathUtils.clamp(from.roughness, 0.35, 0.65)
  m.metalness = 0
  m.side = from.side
  m.alphaTest = from.alphaTest
  m.transparent = from.transparent
  m.opacity = from.opacity
  // a little sheen gives the peach-fuzz rim that skin has at grazing angles
  m.sheen = 0.25
  m.sheenRoughness = 0.6
  m.sheenColor.set('#ffd9c9')
  // the surface's own specular: the DSON loader derives it from Iray's glossy and dual-lobe
  // layers, with the tighter dual lobe as a clearcoat
  const phys = from as THREE.MeshPhysicalMaterial
  m.specularIntensity = phys.isMeshPhysicalMaterial ? phys.specularIntensity : 0.7
  if (phys.isMeshPhysicalMaterial) {
    m.specularColor.copy(phys.specularColor)
    m.clearcoat = phys.clearcoat
    m.clearcoatRoughness = phys.clearcoatRoughness
    m.clearcoatNormalScale.copy(phys.clearcoatNormalScale)
  }

  const u: SkinUniforms = {
    color: uniform(new THREE.Color(p.sssColor)) as unknown as SkinUniforms['color'],
    scale: uniform(p.sssScale) as unknown as SkinUniforms['scale'],
    power: uniform(p.sssPower) as unknown as SkinUniforms['power'],
    distortion: uniform(p.sssDistortion) as unknown as SkinUniforms['distortion'],
    ambient: uniform(p.sssAmbient) as unknown as SkinUniforms['ambient'],
    attenuation: uniform(p.sssAttenuation) as unknown as SkinUniforms['attenuation'],
  }

  const tint = translucencyMap ?? m.map
  const colorNode = u.color as unknown as ReturnType<typeof vec3>
  m.thicknessColorNode = tint ? texture(tint).rgb.mul(colorNode) : colorNode
  m.thicknessScaleNode = u.scale as never
  m.thicknessPowerNode = u.power as never
  m.thicknessDistortionNode = u.distortion as never
  m.thicknessAmbientNode = u.ambient as never
  m.thicknessAttenuationNode = u.attenuation as never

  m.userData = { ...from.userData, kind: 'skin', sss: u }
  return m
}

export function readSkin(m: SkinMaterial): SkinParams {
  const u = m.userData.sss
  return {
    sssColor: `#${u.color.value.getHexString()}`,
    sssScale: u.scale.value,
    sssPower: u.power.value,
    sssDistortion: u.distortion.value,
    sssAmbient: u.ambient.value,
    sssAttenuation: u.attenuation.value,
  }
}

export function writeSkin(m: SkinMaterial, p: Partial<SkinParams>) {
  const u = m.userData.sss
  if (p.sssColor !== undefined) u.color.value.set(p.sssColor)
  if (p.sssScale !== undefined) u.scale.value = p.sssScale
  if (p.sssPower !== undefined) u.power.value = p.sssPower
  if (p.sssDistortion !== undefined) u.distortion.value = p.sssDistortion
  if (p.sssAmbient !== undefined) u.ambient.value = p.sssAmbient
  if (p.sssAttenuation !== undefined) u.attenuation.value = p.sssAttenuation
}
