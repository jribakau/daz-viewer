// A surface as DAZ describes it, independent of any renderer: the values parsed from an Iray Uber,
// PBRSkin or legacy material (parse/dson.ts), or chosen for an FBX surface by its name
// (parse/preset.ts). The real-time material (raster.ts) and the RTX glTF material are both
// derived from it, each with its own compromises, so neither has to undo the other's.
//
// Colours are linear. Texture handles are shared with the materials made from the surface.

import type * as THREE from 'three/webgpu'
import type { SurfaceKind } from './daz'
import type { Emission } from '../loaders/dson/emission'
import type { DetailLayer, MakeupLayer } from './layers'

/** A colour with an optional map that multiplies it. */
export interface ColorMap {
  color: THREE.Color
  map: THREE.Texture | null
}

/** A value with an optional map that multiplies it. */
export interface ScalarMap {
  value: number
  map: THREE.Texture | null
}

/** Iray's glossy layer: a dielectric specular lobe over the diffuse base. */
export interface GlossyLayer {
  /** Glossy Layered Weight (PBRSkin has none: 0). */
  weight: number
  /** Glossy Reflectivity, Principled-style: 0.5 is a plain dielectric (4% at normal incidence). */
  reflectivity: number
  /** Glossy Roughness and its map; also the roughness of a material with no glossy layer. */
  roughness: ScalarMap
}

/** Iray's dual-lobe specular: two lobes sharing one reflectivity, split by `ratio`. */
export interface DualLobe {
  weight: number
  reflectivity: number
  lobe1: ScalarMap
  lobe2: ScalarMap
  /** Lobe 1's share of the weight (PBRSkin's Ratio, lobe 2's share, is converted on parsing). */
  ratio: number
}

/**
 * Iray's volume under the skin, for the light that enters: the colour left after travelling
 * `transmittedDistance` (Transmitted Color), and the scattering measured over `scatterDistance`
 * (SSS Color or Amount), with its direction. Distances in centimetres, DAZ's unit.
 */
export interface Subsurface {
  transmittedColor: THREE.Color
  transmittedDistance: number
  /** Scattering colour (chromatic mode) or amount as a grey (mono mode). */
  scatterColor: THREE.Color
  scatterMap: THREE.Texture | null
  scatterDistance: number
  /** SSS Direction: Henyey-Greenstein anisotropy, -1 back to 1 forward. */
  direction: number
}

/** Iray's translucency: the share of diffuse light that enters the skin instead of reflecting. */
export interface Translucency {
  weight: number
  /** Translucency Color; null when the material gives none (the renderers pick a flesh tone). */
  color: THREE.Color | null
  map: THREE.Texture | null
  /** SSS Reflectance Tint, on the light that comes back out. */
  reflectanceTint: THREE.Color
  /** What happens to the light inside; null when the material gives no measurement distances. */
  subsurface: Subsurface | null
  /**
   * The base colour map with the translucent share blended in, as the skin looks lit from the
   * front: what the real-time view shows instead of scattering. From the texture cooker; null
   * without it (the real-time view then scatters in the shader).
   */
  blendedBase: THREE.Texture | null
}

export interface Surface {
  name: string
  kind: SurfaceKind
  /** Where the values came from: an Iray Uber or PBRSkin material, legacy top-level channels, or a name preset. */
  shader: 'iray' | 'pbrskin' | 'legacy' | 'preset'
  base: ColorMap
  /** Cutout Opacity: the value, and a map (which the real-time view hashes). */
  opacity: ScalarMap
  normal: { map: THREE.Texture; strength: number } | null
  /** Bump map with DAZ's Bump Strength. */
  bump: { map: THREE.Texture; strength: number } | null
  glossy: GlossyLayer
  /** Null when the material has no dual-lobe channels at all. */
  dual: DualLobe | null
  metallic: ScalarMap
  refraction: { weight: number; ior: number } | null
  topCoat: { weight: number; roughness: number } | null
  emission: { color: ColorMap; temperature: number; luminance: Emission | null } | null
  /** Null when the material has no translucency channels. */
  translucency: Translucency | null
  detail: DetailLayer | null
  makeup: MakeupLayer | null
  /** Values changed in the material inspector since the surface was parsed; see edits.ts. */
  edits?: SurfaceEdits
}

/**
 * What the inspector can change on a surface, as the real-time material holds it. Each field is
 * set only once edited, so the glTF material keeps its own derivation of the rest.
 */
export interface SurfaceEdits {
  color?: THREE.Color
  roughness?: number
  metalness?: number
  opacity?: number
  alphaMode?: 'opaque' | 'cutout' | 'hash' | 'blend'
  doubleSided?: boolean
  normalStrength?: number
  bumpStrength?: number
  specular?: number
  clearcoat?: number
  clearcoatRoughness?: number
  emissive?: THREE.Color
  emissiveIntensity?: number
}

const surfaces = new WeakMap<THREE.Material, Surface>()

/** The surface a material was made from, or null for materials from other formats. */
export const surfaceOf = (m: THREE.Material): Surface | null => surfaces.get(m) ?? null

export function setSurface(m: THREE.Material, s: Surface) {
  surfaces.set(m, s)
}
