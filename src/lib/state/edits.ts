// Scene edits announced by the panels, so other parts (the live RTX sync) can mirror them without
// the panels knowing who listens. Plain callbacks, not Svelte state: edits arrive at slider rate.

import type * as THREE from 'three/webgpu'

export type Edit =
  /** Factor edits on these materials (colour, roughness, skin sliders...). `shadows: false`: none of them reaches the shadow pass. */
  | { type: 'material'; materials: THREE.Material[]; shadows?: boolean }
  /** `visible` changed on these objects. */
  | { type: 'visibility'; objects: THREE.Object3D[] }
  /** Local position / rotation / scale changed on these objects. */
  | { type: 'transform'; objects: THREE.Object3D[] }
  /**
   * Joint centres moved (a height or proportion dial): these skinned meshes were re-bound, so
   * their inverse bind matrices are new. The bones' own transforms come as a 'pose' edit.
   */
  | { type: 'skins'; meshes: THREE.SkinnedMesh[] }
  /** Bone rotations changed (posing). */
  | { type: 'pose'; bones: THREE.Object3D[] }
  /** Morph values changed on these meshes. */
  | { type: 'morph'; meshes: THREE.Mesh[] }
  /** Animation clip, playback, time, speed or loop changed. */
  | { type: 'animation' }
  | { type: 'sun' }
  | { type: 'floor' }
  /**
   * These objects left the scene (worn items taken off). A copy that has them can drop or hide
   * them, which is far cheaper than a fresh export of everything that stayed.
   */
  | { type: 'removed'; objects: THREE.Object3D[] }
  /**
   * Objects are about to be added (a worn item is being put on). Until 'added' or 'structure'
   * says what came of it, edits may name objects a copy doesn't have yet.
   */
  | { type: 'adding' }
  /** These objects joined the scene (worn items put on); a copy can take just them. */
  | { type: 'added'; objects: THREE.Object3D[] }
  /**
   * Materials were replaced by new ones (a material preset). `sameImages`: the new one uses the
   * images the old one did, so a copy of the scene can take the new numbers under the old id.
   */
  | { type: 'swapped'; pairs: { from: THREE.Material; to: THREE.Material; sameImages: boolean }[] }
  /** Something only a fresh export can carry: new material objects, textures, added objects. */
  | { type: 'structure' }

type Listener = (e: Edit) => void
const listeners = new Set<Listener>()

export const edits = {
  on(fn: Listener): () => void {
    listeners.add(fn)
    return () => listeners.delete(fn)
  },
  emit(e: Edit) {
    for (const fn of listeners) {
      try {
        fn(e)
      } catch (err) {
        console.error('[edits]', err)
      }
    }
  },
}
