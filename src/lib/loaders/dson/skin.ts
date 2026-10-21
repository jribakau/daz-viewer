// DSON skeletons and skin bindings. Genesis 3/8/9 use general (node) weights; each joint lists
// [vertex, weight] pairs. Bones are placed at their center_point in the figure's rest pose, so the
// bind pose matches the mesh and the figure appears exactly as authored.

import * as THREE from 'three/webgpu'
import { vec3Channel, type Json } from './parse'
import type { DsonMesh } from './geometry'
import type { Refinement } from '../../subdiv/catmark'

export interface Rig {
  root: THREE.Bone
  bones: Map<string, THREE.Bone>
}

/** One posable DSON channel of a bone (rotation in degrees, translation in cm, scale as factor). */
export interface JointChannel {
  axis: 'x' | 'y' | 'z' | 'general'
  label: string
  min: number
  max: number
  clamped: boolean
  locked: boolean
  value: number
}

/** What posing needs to know about a bone, kept in `bone.userData.dson`. */
export interface JointData {
  id: string
  label?: string
  /** Joint axes as an Euler in degrees, in `rotationOrder`; the order's first axis is the twist axis. */
  orientation: [number, number, number]
  rotationOrder: string
  /** Joint centre in the figure's rest pose (cm), after any character shape moved it. */
  center: [number, number, number]
  endPoint: [number, number, number]
  rotation: JointChannel[]
  translation: JointChannel[]
  scale: JointChannel[]
}

function jointChannels(arr: Json, defaults: number): JointChannel[] {
  if (!Array.isArray(arr)) return []
  return (arr as Json[])
    .filter((c) => c && (c.id === 'x' || c.id === 'y' || c.id === 'z' || c.id === 'general'))
    .map((c) => ({
      axis: c.id,
      label: String(c.label ?? c.name ?? c.id),
      min: typeof c.min === 'number' ? c.min : -10000,
      max: typeof c.max === 'number' ? c.max : 10000,
      clamped: !!c.clamped,
      locked: !!c.locked,
      value: typeof (c.current_value ?? c.value) === 'number' ? (c.current_value ?? c.value) : defaults,
    }))
}

/**
 * Builds bones from every bone/figure node in a node_library. `centers` overrides joint centres by
 * bone id: a character's scene file records where its shape morphs moved the joints.
 */
export function buildRig(nodeLibrary: Json[], centers?: Map<string, [number, number, number]>): Rig | null {
  const nodes = nodeLibrary.filter((n) => n.type === 'bone' || n.type === 'figure')
  if (!nodes.length) return null
  const bones = new Map<string, THREE.Bone>()
  const pivots = new Map<string, THREE.Vector3>()
  for (const n of nodes) {
    const b = new THREE.Bone()
    b.name = n.name ?? n.id
    const [x, y, z] = centers?.get(n.id) ?? vec3Channel(n.center_point)
    pivots.set(n.id, new THREE.Vector3(x, y, z))
    const general = n.general_scale ? [{ ...n.general_scale, id: 'general' }] : []
    const data: JointData = {
      id: n.id,
      label: n.label,
      orientation: vec3Channel(n.orientation),
      rotationOrder: n.rotation_order ?? 'XYZ',
      center: [x, y, z],
      endPoint: vec3Channel(n.end_point),
      rotation: jointChannels(n.rotation, 0),
      translation: jointChannels(n.translation, 0),
      scale: [...jointChannels(n.scale, 1), ...jointChannels(general, 1)],
    }
    b.userData.dson = data
    bones.set(n.id, b)
  }
  const centersById = pivots
  let root: THREE.Bone | null = null
  for (const n of nodes) {
    const b = bones.get(n.id)!
    const parentId = typeof n.parent === 'string' ? n.parent.split('#').pop() : null
    const parent = parentId ? bones.get(decodeURIComponent(parentId)) : undefined
    const c = centersById.get(n.id)!
    if (parent) {
      parent.add(b)
      b.position.copy(c).sub(centersById.get(parent.userData.dson.id)!)
    } else {
      b.position.copy(c)
      root ??= b
    }
  }
  return root ? { root, bones } : null
}

/**
 * Refines per-vertex bone influences with the subdivision's stencils, as positions are refined:
 * a refined vertex takes the weighted sum of its parents' influences. DAZ subdivides the posed
 * cage instead; for linear blend skinning the two differ only slightly where weights change fast.
 * Keeps the eight strongest influences per vertex at each level.
 */
function refineInfluences(r: Refinement, cand: [number, number][][]): [number, number][][] {
  let src = cand
  const acc = new Map<number, number>()
  for (const s of r.levels) {
    const n = s.rowStart.length - 1
    const dst: [number, number][][] = new Array(n)
    for (let row = 0; row < n; row++) {
      acc.clear()
      for (let k = s.rowStart[row]; k < s.rowStart[row + 1]; k++) {
        const w = s.weight[k]
        for (const [bone, bw] of src[s.col[k]]) acc.set(bone, (acc.get(bone) ?? 0) + bw * w)
      }
      const list = [...acc.entries()].filter((e) => e[1] > 1e-6)
      if (list.length > 8) list.sort((a, b) => b[1] - a[1]).length = 8
      dst[row] = list
    }
    src = dst
  }
  return src
}

/**
 * Builds skinIndex / skinWeight attributes from a DSON skin binding. Keeps the four strongest
 * influences per vertex and renormalises. Returns the bone order used by the attributes.
 */
export function applySkin(mesh: DsonMesh, skin: Json, rig: Rig): THREE.Bone[] | null {
  const joints = (skin?.joints ?? []) as Json[]
  if (!joints.length) return null
  const nv = mesh.dsonVertexCount
  const order: THREE.Bone[] = []
  const boneIndex = new Map<THREE.Bone, number>()
  // up to 8 candidates per vertex, pruned to 4 later
  const cand: [number, number][][] = Array.from({ length: nv }, () => [])

  for (const j of joints) {
    const id = decodeURIComponent(String(j.node ?? j.id).split('#').pop() ?? '')
    const bone = rig.bones.get(id)
    if (!bone) continue
    let bi = boneIndex.get(bone)
    if (bi === undefined) {
      bi = order.length
      order.push(bone)
      boneIndex.set(bone, bi)
    }
    let pairs = j.node_weights?.values as [number, number][] | undefined
    if (!pairs && j.local_weights) {
      // TriAx (Genesis 2) fallback: take the strongest axis weight per vertex
      const acc = new Map<number, number>()
      for (const axis of ['x', 'y', 'z']) {
        for (const [v, w] of (j.local_weights[axis]?.values ?? []) as [number, number][]) acc.set(v, Math.max(acc.get(v) ?? 0, w))
      }
      pairs = [...acc.entries()]
    }
    for (const [v, w] of pairs ?? []) {
      if (v >= 0 && v < nv && w > 0) cand[v].push([bi, w])
    }
  }
  if (!order.length) return null
  const influences = mesh.refinement ? refineInfluences(mesh.refinement, cand) : cand

  const count = mesh.renderIndex.length
  const skinIndex = new Uint16Array(count * 4)
  const skinWeight = new Float32Array(count * 4)
  const rootIdx = boneIndex.get(rig.root) ?? 0
  for (let i = 0; i < count; i++) {
    const c = influences[mesh.renderIndex[i]]
    if (c.length > 4) c.sort((a, b) => b[1] - a[1])
    let sum = 0
    for (let k = 0; k < 4 && k < c.length; k++) sum += c[k][1]
    if (sum <= 0) {
      skinIndex[i * 4] = rootIdx
      skinWeight[i * 4] = 1
      continue
    }
    for (let k = 0; k < 4 && k < c.length; k++) {
      skinIndex[i * 4 + k] = c[k][0]
      skinWeight[i * 4 + k] = c[k][1] / sum
    }
  }
  mesh.geometry.setAttribute('skinIndex', new THREE.Uint16BufferAttribute(skinIndex, 4))
  mesh.geometry.setAttribute('skinWeight', new THREE.Float32BufferAttribute(skinWeight, 4))
  return order
}
