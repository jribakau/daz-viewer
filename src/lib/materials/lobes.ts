// Readings of a Surface both lowerings share, so the real-time and the RTX material agree on
// what a surface is: how Iray's specular layers fold into one lobe plus a clearcoat, whether a
// surface is skin, and what its translucency is when the file gives none.

import * as THREE from 'three/webgpu'
import type { ScalarMap, Surface } from './surface'
import type { MakeupLayer } from './layers'
import { defaultSkin } from './skin'

export interface SpecularLobes {
  /** three's specularIntensity / glTF's specularFactor: 1 is a plain dielectric (4% at normal incidence). */
  intensity: number
  /** The main lobe's roughness: the glossy layer's, or the broad dual lobe's without a glossy layer. */
  roughness: ScalarMap
  /** The tighter dual lobe as a clearcoat, when it is tight enough to show. */
  clearcoat: { weight: number; roughness: ScalarMap } | null
  /**
   * The share of `intensity` that is Iray's glossy layer, the only layer Glossy Anisotropy
   * stretches. The dual lobes folded into the main lobe stay round in Iray.
   */
  glossyShare: number
}

/**
 * Iray's specular at normal incidence. Reflectivity 0.5 is a plain dielectric (4%), which is
 * specularIntensity 1. The glossy layer and the broader of the two dual lobes add up into the
 * main lobe; the tighter dual lobe becomes a clearcoat, the one extra lobe three and glTF have,
 * so skin keeps Iray's sharp wet highlight over its broad one.
 */
export function specularLobes(s: Surface): SpecularLobes {
  const glossF = s.glossy.weight * s.glossy.reflectivity * 2
  let roughness = s.glossy.roughness
  if (!s.dual) return { intensity: THREE.MathUtils.clamp(glossF, 0, 1), roughness, clearcoat: null, glossyShare: 1 }
  const l1 = { ...s.dual.lobe1, share: s.dual.ratio }
  const l2 = { ...s.dual.lobe2, share: 1 - s.dual.ratio }
  const [tight, broad] = l1.value <= l2.value ? [l1, l2] : [l2, l1]
  const dualF = s.dual.weight * s.dual.reflectivity * 2
  // no glossy layer: the main lobe is the broad dual lobe
  if (glossF <= 0.01 && dualF > 0) roughness = { value: broad.value, map: broad.map }
  const tightF = dualF * tight.share
  // Only a lobe tight enough to read as a separate coat leaves the base. Otherwise its share stays in the base lobe.
  const promoted = tightF > 0.01 && tight.value < roughness.value - 0.05
  const clearcoat = promoted ? { weight: Math.min(1, tightF), roughness: { value: tight.value, map: tight.map } } : null
  const baseDual = promoted ? dualF * (1 - tight.share) : dualF
  // a glossy layer too faint to be the main lobe has no share in it
  const glossyShare = glossF > 0.01 && glossF + baseDual > 0 ? glossF / (glossF + baseDual) : 0
  return { intensity: THREE.MathUtils.clamp(glossF + baseDual, 0, 1), roughness, clearcoat, glossyShare }
}

/** How the path tracer shades a surface. The raster path keeps `isSkinSurface`. */
export type RtxSkinRole = 'flesh' | 'thin'

/**
 * Flesh gets the volume walk (or the thin preview). Nails and teeth scatter at the surface only.
 * Eyes, corneas, hair, lashes and anything unnamed are never skin, whatever their translucency.
 */
export function rtxSkinRole(s: Surface): RtxSkinRole | null {
  if (s.kind === 'cornea' || s.kind === 'eye' || s.kind === 'hair' || s.kind === 'lashes' || s.kind === 'other') return null
  if (s.kind === 'nails' || s.kind === 'teeth') return 'thin'
  if (s.kind === 'skin' || s.kind === 'mouth') return 'flesh'
  return null
}

/** Whether a surface renders as skin: translucent flesh, named as skin, or any PBRSkin surface but hair, lashes and corneas. */
export function isSkinSurface(s: Surface): boolean {
  // eyes: Genesis 9's are PBRSkin, but an iris lit through the body's translucency goes dark
  const notSkin = s.kind === 'other' || s.kind === 'hair' || s.kind === 'lashes' || s.kind === 'eye'
  const transW = s.translucency?.weight ?? 0
  return (transW > 0.15 && !notSkin) || s.kind === 'skin' || (s.shader === 'pbrskin' && !notSkin && s.kind !== 'cornea')
}

/**
 * Hair's translucency as a layer over its base colour. Iray Uber hair sends Translucency Weight of
 * the diffuse light through the strand's Translucency Color, and the many thin cards of a hairstyle
 * are lit from every side, so that colour is much of what the hair looks like (Noki's black hair
 * is brown in its translucency and glossy maps). Laid over the base map by the weight, as PBRSkin
 * makeup is, and only from a map of its own: a flat Translucency Color (white by default) would
 * wash out a base colour tinted by its factor.
 */
export function hairTranslucency(s: Surface): MakeupLayer | null {
  const t = s.translucency
  if (s.kind !== 'hair' || !t?.map || t.weight <= 0) return null
  return { color: (t.color ?? new THREE.Color(1, 1, 1)).clone(), map: t.map, weight: t.weight, weightMap: null }
}

/** The colour that stands in for a skin's Translucency Color when the file gives none. */
export const fallbackTranslucencyColor = () => new THREE.Color(defaultSkin.sssColor)
