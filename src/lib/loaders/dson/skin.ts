// DSON skeletons and skin bindings. Genesis 3/8/9 use general (node) weights; each joint lists
// [vertex, weight] pairs. Bones are placed at their center_point in the figure's rest pose, so the
// bind pose matches the mesh and the figure appears exactly as authored.

import * as THREE from 'three/webgpu'
import { vec3Channel, type Json } from './parse'
import type { DsonMesh } from './geometry'
import { meshWorker } from '../../workers/mesh'
import { cell, rows } from './rows'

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
  /** The centre in the bone's own file, before a worn item took the figure's centres. */
  centerAuthored?: [number, number, number]
  /** The centre the figure loaded with, before shape formulas moved it in the viewer. */
  centerBase?: [number, number, number]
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
    const authored = vec3Channel(n.center_point)
    const [x, y, z] = centers?.get(n.id) ?? authored
    pivots.set(n.id, new THREE.Vector3(x, y, z))
    const general = n.general_scale ? [{ ...n.general_scale, id: 'general' }] : []
    const data: JointData = {
      id: n.id,
      label: n.label,
      orientation: vec3Channel(n.orientation),
      rotationOrder: n.rotation_order ?? 'XYZ',
      center: [x, y, z],
      centerAuthored: authored,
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
 * Builds skinIndex / skinWeight attributes from a DSON skin binding: the four strongest influences
 * per vertex, renormalised, refined in the mesh worker when the mesh is subdivided. Returns the
 * bone order used by the attributes.
 */
export async function applySkin(mesh: DsonMesh, skin: Json, rig: Rig): Promise<THREE.Bone[] | null> {
  const joints = (skin?.joints ?? []) as Json[]
  if (!joints.length) return null
  const nv = mesh.dsonVertexCount
  const order: THREE.Bone[] = []
  const boneIndex = new Map<THREE.Bone, number>()
  // influences per cage vertex, gathered as (vertex, bone, weight) and sorted into rows below
  const counts = new Int32Array(nv + 1)
  const entries: number[] = []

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
    const add = (v: number, w: number) => {
      if (v >= 0 && v < nv && w > 0) {
        counts[v + 1]++
        entries.push(v, bi, w)
      }
    }
    if (j.node_weights?.values) {
      const pairs = rows(j.node_weights.values)
      for (let i = 0; i < pairs.count; i++) add(cell(pairs, i, 0), cell(pairs, i, 1))
    } else if (j.local_weights) {
      // TriAx (Genesis 2) fallback: take the strongest axis weight per vertex
      const acc = new Map<number, number>()
      for (const axis of ['x', 'y', 'z']) {
        const pairs = rows(j.local_weights[axis]?.values)
        for (let i = 0; i < pairs.count; i++) {
          const v = cell(pairs, i, 0)
          acc.set(v, Math.max(acc.get(v) ?? 0, cell(pairs, i, 1)))
        }
      }
      for (const [v, w] of acc) add(v, w)
    }
  }
  if (!order.length) return null
  for (let v = 0; v < nv; v++) counts[v + 1] += counts[v]
  const fill = counts.slice(0, nv)
  const bone = new Int32Array(entries.length / 3)
  const weight = new Float32Array(entries.length / 3)
  for (let i = 0; i < entries.length; i += 3) {
    const at = fill[entries[i]]++
    bone[at] = entries[i + 1]
    weight[at] = entries[i + 2]
  }
  // copied before the worker takes the buffers. Fitting reads the cage weights after subdivision.
  mesh.cageSkin = { start: counts.slice(), bone: bone.slice(), weight: weight.slice(), bones: order }
  const { skinIndex, skinWeight } = await meshWorker.call(
    'skin',
    { key: mesh.meshKey, start: counts, bone, weight, rootBone: boneIndex.get(rig.root) ?? 0 },
    [counts.buffer, bone.buffer, weight.buffer],
  )
  mesh.geometry.setAttribute('skinIndex', new THREE.BufferAttribute(skinIndex, 4))
  mesh.geometry.setAttribute('skinWeight', new THREE.BufferAttribute(skinWeight, 4))
  return order
}
