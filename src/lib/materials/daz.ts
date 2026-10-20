// DAZ surface presets. FBX exports from DAZ Studio carry Phong materials named after the
// figure's surfaces ("Face", "Arms", "Eye Moisture Left", "Eyelashes", ...) and no physically
// meaningful roughness. These presets give each kind of surface a sensible PBR look.

import * as THREE from 'three/webgpu'
import { createSkinMaterial } from './skin'

/** three's bumpScale per unit of DAZ "Bump Strength": set by the DSON loader, read back by the RTX export. */
export const DAZ_BUMP_SCALE = 0.8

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

function presetFor(kind: SurfaceKind, src: THREE.MeshStandardMaterial): THREE.Material {
  const m = src as THREE.MeshPhysicalMaterial
  m.userData.surface = kind
  switch (kind) {
    case 'skin':
      // F0 about 2.8%, as skin measures; Phong conversions carry no usable specular level
      if (m.isMeshPhysicalMaterial) m.specularIntensity = 0.7
      return createSkinMaterial(src)
    case 'cornea': {
      // clear, glossy shell over the eye: transmission in the tracer, near-invisible in raster
      const c = new THREE.MeshPhysicalMaterial({
        name: src.name,
        color: 0xffffff,
        roughness: 0.02,
        metalness: 0,
        transmission: 1,
        thickness: 0.001,
        ior: 1.376,
        transparent: true,
        opacity: 0.08,
        depthWrite: false,
        specularIntensity: 1,
      })
      c.userData = { ...src.userData, surface: kind }
      return c
    }
    case 'eye':
      m.roughness = 0.3
      m.metalness = 0
      return m
    case 'lashes':
    case 'hair':
      // DAZ uses cutout-opacity maps. Alpha hashing + TRAA gives soft strands without sorting
      // problems; the tracer treats the same alpha stochastically.
      m.alphaHash = true
      m.transparent = false
      m.alphaTest = 0
      m.depthWrite = true
      m.side = THREE.DoubleSide
      m.roughness = kind === 'hair' ? 0.45 : 0.6
      m.metalness = 0
      if (kind === 'hair' && m.isMeshPhysicalMaterial) {
        m.sheen = 0.5
        m.sheenRoughness = 0.35
        m.sheenColor.copy(m.color).multiplyScalar(0.8)
      }
      return m
    case 'nails':
      m.roughness = 0.3
      if (m.isMeshPhysicalMaterial) {
        m.clearcoat = 0.6
        m.clearcoatRoughness = 0.15
      }
      return m
    case 'teeth':
      m.roughness = 0.3
      return m
    case 'mouth':
      m.roughness = 0.25
      return m
    default:
      return m
  }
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
