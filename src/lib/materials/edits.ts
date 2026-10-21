// Inspector edits of a DAZ surface. The real-time material is edited directly; the RTX material
// and the GLB export are derived from the Surface, so the edit is recorded there too, field by
// field, and toGltf lays the recorded fields over its own derivation. A scene file stores the
// recorded fields and applies them back with `applyEdits`.

import * as THREE from 'three/webgpu'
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

/**
 * Writes recorded edits onto a material, the way the inspector's controls do, and records them
 * on its surface so the RTX material and the GLB export follow. Returns false for a material
 * that has no surface (nothing recorded, but the material is still set).
 */
export function applyEdits(m: PM, e: SurfaceEdits): boolean {
  if (e.color) m.color.copy(e.color)
  if (e.roughness !== undefined) m.roughness = e.roughness
  if (e.metalness !== undefined) m.metalness = e.metalness
  if (e.opacity !== undefined) m.opacity = e.opacity
  if (e.alphaMode) {
    m.alphaHash = e.alphaMode === 'hash'
    m.transparent = e.alphaMode === 'blend'
    m.alphaTest = e.alphaMode === 'cutout' ? 0.5 : 0
    m.depthWrite = e.alphaMode !== 'blend'
    m.needsUpdate = true
  }
  if (e.doubleSided !== undefined) {
    m.side = e.doubleSided ? THREE.DoubleSide : THREE.FrontSide
    m.needsUpdate = true
  }
  if (e.normalStrength !== undefined) m.normalScale.set(e.normalStrength, e.normalStrength)
  if (e.bumpStrength !== undefined) m.bumpScale = e.bumpStrength
  if (e.specular !== undefined) m.specularIntensity = e.specular
  if (e.clearcoat !== undefined) {
    m.clearcoat = e.clearcoat
    m.needsUpdate = true
  }
  if (e.clearcoatRoughness !== undefined) m.clearcoatRoughness = e.clearcoatRoughness
  if (e.emissive) m.emissive.copy(e.emissive)
  if (e.emissiveIntensity !== undefined) m.emissiveIntensity = e.emissiveIntensity
  const s = surfaceOf(m)
  if (!s) return false
  s.edits = { ...s.edits, ...e }
  return true
}

/** Recorded edits as plain JSON: colours as hex strings. */
export type SurfaceEditsJson = Omit<SurfaceEdits, 'color' | 'emissive'> & { color?: string; emissive?: string }

export function editsToJson(e: SurfaceEdits): SurfaceEditsJson {
  const { color, emissive, ...rest } = e
  const out: SurfaceEditsJson = { ...rest }
  if (color) out.color = `#${color.getHexString()}`
  if (emissive) out.emissive = `#${emissive.getHexString()}`
  return out
}

export function editsFromJson(j: SurfaceEditsJson): SurfaceEdits {
  const { color, emissive, ...rest } = j
  const out: SurfaceEdits = { ...rest }
  if (typeof color === 'string') out.color = new THREE.Color(color)
  if (typeof emissive === 'string') out.emissive = new THREE.Color(emissive)
  return out
}
