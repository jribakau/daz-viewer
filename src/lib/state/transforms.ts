// Load-time transform and visibility of nodes the Scene tab has touched, so "Reset" can put a
// node back and a scene file can record only what changed. A node is remembered the first time
// it is picked for editing (before the edit), or when a scene file is applied to it.

import type * as THREE from 'three/webgpu'

export interface InitialState {
  p: THREE.Vector3
  q: THREE.Quaternion
  s: THREE.Vector3
  visible: boolean
}

const initial = new WeakMap<THREE.Object3D, InitialState>()

/** Remembers the node's current transform and visibility as what it loaded with, once. */
export function rememberInitial(o: THREE.Object3D): InitialState {
  let i = initial.get(o)
  if (!i) {
    i = { p: o.position.clone(), q: o.quaternion.clone(), s: o.scale.clone(), visible: o.visible }
    initial.set(o, i)
  }
  return i
}

export const initialOf = (o: THREE.Object3D): InitialState | null => initial.get(o) ?? null

/** True when the node's local transform differs from what it loaded with (false when it was never edited). */
export function isTransformed(o: THREE.Object3D): boolean {
  const i = initial.get(o)
  return !!i && (!i.p.equals(o.position) || !i.q.equals(o.quaternion) || !i.s.equals(o.scale))
}
