// A Surface for an FBX or OBJ material that carries no DAZ shader data, from the maps it has and
// a preset for what its name says it is: skin, cornea, lashes, hair, nails, teeth or mouth.

import * as THREE from 'three/webgpu'
import type { SurfaceKind } from '../daz'
import type { Surface } from '../surface'
import { DAZ_BUMP_SCALE } from '../constants'

/** Roughness each kind of surface gets when the file gives nothing physically meaningful. */
const ROUGHNESS: Partial<Record<SurfaceKind, number>> = { cornea: 0.02, eye: 0.3, lashes: 0.6, hair: 0.45, nails: 0.3, teeth: 0.3, mouth: 0.25 }

/** The surface an FBX material of kind `kind` stands for. */
export function presetSurface(kind: SurfaceKind, m: THREE.MeshStandardMaterial): Surface {
  const tex = (t: THREE.Texture | null | undefined) => t ?? null
  return {
    name: m.name,
    kind,
    shader: 'preset',
    base: { color: kind === 'cornea' ? new THREE.Color(1, 1, 1) : m.color.clone(), map: kind === 'cornea' ? null : tex(m.map) },
    opacity: { value: kind === 'cornea' ? 0.08 : m.opacity, map: kind === 'cornea' ? null : tex(m.alphaMap) },
    normal: m.normalMap ? { map: m.normalMap, strength: m.normalScale.x } : null,
    // an FBX bump scale is already in three's units; the strength is DAZ's
    bump: m.bumpMap && kind !== 'cornea' ? { map: m.bumpMap, strength: m.bumpScale / DAZ_BUMP_SCALE } : null,
    glossy: {
      // skin at about 2.8% reflectance, as it measures; a plain dielectric otherwise
      weight: kind === 'skin' ? 0.7 : 1,
      reflectivity: 0.5,
      roughness: { value: ROUGHNESS[kind] ?? m.roughness, map: kind in ROUGHNESS ? null : tex(m.roughnessMap) },
    },
    dual: null,
    metallic: { value: kind === 'other' ? m.metalness : 0, map: kind === 'other' ? tex(m.metalnessMap) : null },
    refraction: kind === 'cornea' ? { weight: 1, ior: 1.376 } : null,
    topCoat: kind === 'nails' ? { weight: 0.6, roughness: 0.15 } : null,
    emission: null,
    translucency: null,
    detail: null,
    makeup: null,
  }
}
