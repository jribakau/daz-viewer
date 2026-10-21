// DAZ surface presets. FBX exports from DAZ Studio carry Phong materials named after the
// figure's surfaces ("Face", "Arms", "Eye Moisture Left", "Eyelashes", ...) and no physically
// meaningful roughness. These presets give each kind of surface a sensible PBR look.

import * as THREE from 'three/webgpu'
import { presetSurface } from './parse/preset'
import { toRaster } from './raster'

export { DAZ_BUMP_SCALE } from './constants'

export type SurfaceKind = 'skin' | 'cornea' | 'eye' | 'lashes' | 'nails' | 'teeth' | 'mouth' | 'hair' | 'other'

const RULES: [SurfaceKind, RegExp][] = [
  ['cornea', /cornea|moisture|tear|eye.?refract|eyerefract/i],
  ['lashes', /lash/i],
  ['hair', /hair|scalp|brow|beard|mustache|fibermesh|strand|cap\b|bangs|ponytail/i],
  ['eye', /sclera|iris|pupil|eye[s ._-]?(left|right|l|r)\b|\beyes?\b|eyeball/i],
  ['nails', /nail/i],
  ['teeth', /teeth|tooth/i],
  ['mouth', /mouth|gums|tongue|inner.?mouth|oral/i],
  [
    'skin',
    /face|head|lip|ear|body|torso|arm|leg|neck|hip|skin|shoulder|hand|foot|feet|genital|anatomy|nipple|areola|chest|back\b|forearm|thigh|shin|toe(?!nail)|finger(?!nail)/i,
  ],
]

export function classifySurface(name: string): SurfaceKind {
  for (const [kind, re] of RULES) if (re.test(name)) return kind
  return 'other'
}

/** True when the hierarchy looks like a DAZ figure export: several known surface names. */
export function looksLikeDazFigure(root: THREE.Object3D): boolean {
  const names = new Set<string>()
  root.traverse((o) => {
    const mesh = o as THREE.Mesh
    if (!mesh.isMesh) return
    const mats = Array.isArray(mesh.material) ? mesh.material : [mesh.material]
    mats.forEach((m) => m && names.add(m.name))
    if (/genesis|g8f|g8m|g9|victoria|michael/i.test(o.name)) names.add('genesis-node')
  })
  let hits = 0
  for (const n of names) if (classifySurface(n) !== 'other') hits++
  return names.has('genesis-node') || hits >= 4
}

/** The look a DAZ surface of kind `kind` gets: its preset surface, lowered onto the material itself. */
function presetFor(kind: SurfaceKind, src: THREE.MeshStandardMaterial): THREE.Material {
  return toRaster(presetSurface(kind, src), src)
}

/**
 * Applies presets to every material whose name matches a DAZ surface. Returns how many
 * materials were changed.
 */
export function applyDazPresets(root: THREE.Object3D): number {
  const cache = new Map<THREE.Material, THREE.Material>()
  let changed = 0
  const conv = (m: THREE.Material) => {
    let out = cache.get(m)
    if (!out) {
      const kind = classifySurface(m.name)
      out = kind === 'other' ? m : presetFor(kind, m as THREE.MeshStandardMaterial)
      if (kind !== 'other') changed++
      cache.set(m, out)
      if (out !== m) m.dispose()
    }
    return out
  }
  root.traverse((o) => {
    const mesh = o as THREE.Mesh
    if (!mesh.isMesh || !mesh.material) return
    mesh.material = Array.isArray(mesh.material) ? mesh.material.map(conv) : conv(mesh.material)
  })
  return changed
}
