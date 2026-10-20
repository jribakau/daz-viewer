// Readings of a Surface both lowerings share, so the real-time and the RTX material agree on
// what a surface is: how Iray's specular layers fold into one lobe plus a clearcoat, whether a
// surface is skin, and what its translucency is when the file gives none.

import * as THREE from 'three/webgpu'
import type { ScalarMap, Surface } from './surface'
import { defaultSkin } from './skin'

export interface SpecularLobes {
  /** three's specularIntensity / glTF's specularFactor: 1 is a plain dielectric (4% at normal incidence). */
  intensity: number
  /** The main lobe's roughness: the glossy layer's, or the broad dual lobe's without a glossy layer. */
  roughness: ScalarMap
  /** The tighter dual lobe as a clearcoat, when it is tight enough to show. */
  clearcoat: { weight: number; roughness: ScalarMap } | null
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
  if (!s.dual) return { intensity: THREE.MathUtils.clamp(glossF, 0, 1), roughness, clearcoat: null }
  const l1 = { ...s.dual.lobe1, share: s.dual.ratio }
  const l2 = { ...s.dual.lobe2, share: 1 - s.dual.ratio }
  const [tight, broad] = l1.value <= l2.value ? [l1, l2] : [l2, l1]
  const dualF = s.dual.weight * s.dual.reflectivity * 2
  // no glossy layer: the main lobe is the broad dual lobe
  if (glossF <= 0.01 && dualF > 0) roughness = { value: broad.value, map: broad.map }
  const tightF = dualF * tight.share
  const clearcoat = tightF > 0.01 && tight.value < roughness.value - 0.05 ? { weight: Math.min(1, tightF), roughness: { value: tight.value, map: tight.map } } : null
  return { intensity: THREE.MathUtils.clamp(glossF + dualF * (1 - tight.share), 0, 1), roughness, clearcoat }
}

/** Whether a surface renders as skin: translucent flesh, named as skin, or any PBRSkin surface but hair, lashes and corneas. */
export function isSkinSurface(s: Surface): boolean {
  const notSkin = s.kind === 'other' || s.kind === 'hair' || s.kind === 'lashes'
  const transW = s.translucency?.weight ?? 0
  return (transW > 0.15 && !notSkin) || s.kind === 'skin' || (s.shader === 'pbrskin' && !notSkin && s.kind !== 'cornea')
}

/** The colour that stands in for a skin's Translucency Color when the file gives none. */
export const fallbackTranslucencyColor = () => new THREE.Color(defaultSkin.sssColor)
