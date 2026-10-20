// Inspector edits of a DAZ surface. The real-time material is edited directly; the RTX material
// and the GLB export are derived from the Surface, so the edit is recorded there too, field by
// field, and toGltf lays the recorded fields over its own derivation.

import type * as THREE from 'three/webgpu'
import { surfaceOf, type SurfaceEdits } from './surface'

type PM = THREE.MeshPhysicalMaterial

/** The inspector's view of a material: every field an edit can change. */
export function inspectorValues(m: PM): Required<SurfaceEdits> {
  return {
    color: m.color.clone(),
    roughness: m.roughness,
    metalness: m.metalness,
    opacity: m.opacity,
    alphaMode: m.alphaHash ? 'hash' : m.transparent ? 'blend' : m.alphaTest > 0 ? 'cutout' : 'opaque',
    doubleSided: m.side === 2,
    normalStrength: m.normalScale.x,
    bumpStrength: m.bumpScale,
    specular: m.specularIntensity,
    clearcoat: m.clearcoat,
    clearcoatRoughness: m.clearcoatRoughness,
    emissive: m.emissive.clone(),
    emissiveIntensity: m.emissiveIntensity,
  }
}

const differs = (a: unknown, b: unknown) => (a && typeof a === 'object' && 'equals' in (a as object) ? !(a as THREE.Color).equals(b as THREE.Color) : a !== b)

/** Records on the material's surface, if it has one, the fields that changed between two inspector views. */
export function recordEdits(m: THREE.Material, before: Required<SurfaceEdits>, after: Required<SurfaceEdits>) {
  const s = surfaceOf(m)
  if (!s) return
  const edits = (s.edits ??= {})
  for (const k of Object.keys(after) as (keyof SurfaceEdits)[]) {
    if (differs(before[k], after[k])) (edits as Record<string, unknown>)[k] = after[k]
  }
}
