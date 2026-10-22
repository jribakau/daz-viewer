// What redraws the sun's shadow map. It is 4096² and the camera doesn't change it, so a change
// should only flag it when the change can move what casts a shadow.

import * as THREE from 'three/webgpu'
import type { Edit } from '../state/edits'

/**
 * Whether a render request redraws the shadow map: not for a camera move, and not for a change
 * whose caller says it can't reach the shadow pass.
 */
export function redrawsShadows(opts: { cameraOnly?: boolean; shadows?: boolean }): boolean {
  return !opts.cameraOnly && opts.shadows !== false
}

/** Whether an edit can change the shadows. A colour or a roughness can't; a pose can. */
export function movesShadows(e: Edit): boolean {
  // a moved sun flags its own map (Lighting.apply)
  if (e.type === 'sun') return false
  if (e.type === 'material') return e.shadows !== false
  return true
}

/** The parts of a material the shadow pass reads: what is cut out, how much, and which faces. */
export function shadowKey(m: THREE.Material): string {
  const a = m as THREE.MeshStandardMaterial
  return [m.opacity, m.transparent, m.alphaTest, m.alphaHash, m.side, a.alphaMap?.uuid].join('|')
}

/** Whether this texture is some material's alpha map under `root`: a cutout, so its detail shapes a shadow. */
export function isAlphaMap(root: THREE.Object3D, texture: THREE.Texture): boolean {
  let found = false
  root.traverse((o) => {
    if (found) return
    const mesh = o as THREE.Mesh
    if (!mesh.isMesh) return
    for (const m of Array.isArray(mesh.material) ? mesh.material : [mesh.material]) {
      if ((m as THREE.MeshStandardMaterial).alphaMap === texture) found = true
    }
  })
  return found
}
