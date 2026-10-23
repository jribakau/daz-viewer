// Bounding volume hierarchies for the path tracer, built off the page's thread: the same
// three-mesh-bvh build the tracer would run itself (SAH, leaves of five triangles), serialized
// for the page to attach to its geometry. Posed meshes are baked first (bake.ts) in the same job.
// A later bake with the same index and groups refits that tree; the build is only for a new topology.
// Tangents for the tracer's normal maps are made here too when a mesh has none (tangents.ts):
// the tracer would otherwise make them itself, on the page's thread.

import { BufferAttribute, BufferGeometry } from 'three'
import { MeshBVH, SAH } from 'three-mesh-bvh'
import { bake, type BakeInput } from './bake'
import { computeTangents } from './tangents'

export type { BakeInput }

export interface BvhInput {
  position: Float32Array
  index: Uint32Array | Uint16Array | null
  groups: { start: number; count: number; materialIndex?: number }[]
}

/** What tangents are made from, for a mesh that has none: its normals and first UV set. */
export interface TangentInput {
  normal: Float32Array | null
  uv: Float32Array | null
}

export interface BvhOutput {
  roots: ArrayBuffer[]
  /** The index, reordered by the build: the geometry must take it with the BVH. */
  index: Uint32Array | Uint16Array
  indirectBuffer: Uint32Array | Uint16Array | null
  version: number
}

/** The tracer's BVH options (WebGPUPathTracer.setScene). */
export const BVH_OPTIONS = { strategy: SAH, targetLeafSize: 5 }

/** Tangents as the tracer would make them, before the build reorders the index; null without normals or UVs. */
function tangentsFor({ position, index, groups }: BvhInput, { normal, uv }: TangentInput): Float32Array | null {
  return normal && uv ? computeTangents(position, normal, uv, index, groups) : null
}

function build({ position, index, groups }: BvhInput): BvhOutput {
  const geometry = new BufferGeometry()
  geometry.setAttribute('position', new BufferAttribute(position, 3))
  if (index) geometry.setIndex(new BufferAttribute(index, 1))
  for (const g of groups) geometry.addGroup(g.start, g.count, g.materialIndex)
  const bvh = new MeshBVH(geometry, BVH_OPTIONS)
  const s = MeshBVH.serialize(bvh, { cloneBuffers: false }) as unknown as BvhOutput
  return { roots: s.roots, index: s.index, indirectBuffer: s.indirectBuffer ?? null, version: s.version }
}

/** A tree kept for a later bake of the same triangles. One worker holds its own set. */
interface PoseTree {
  bvh: MeshBVH
  /** Its own copy of the posed positions. The array returned to the page is transferred away. */
  positions: Float32Array
  /** Index before the build reordered it, after `flip`. */
  index: Uint32Array | Uint16Array | null
  groups: BvhInput['groups']
}

const poseTrees = new Map<string, PoseTree[]>()

function copyGroups(groups: BvhInput['groups']): BvhInput['groups'] {
  return groups.map((g) => ({ start: g.start, count: g.count, materialIndex: g.materialIndex }))
}

function sameGroups(a: BvhInput['groups'], b: BvhInput['groups']): boolean {
  if (a.length !== b.length) return false
  for (let i = 0; i < a.length; i++) {
    if (a[i].start !== b[i].start || a[i].count !== b[i].count || a[i].materialIndex !== b[i].materialIndex) return false
  }
  return true
}

function sameIndex(a: Uint32Array | Uint16Array | null, b: Uint32Array | Uint16Array | null): boolean {
  if (a === b) return true
  if (!a || !b || a.length !== b.length || a.BYTES_PER_ELEMENT !== b.BYTES_PER_ELEMENT) return false
  for (let i = 0; i < a.length; i++) if (a[i] !== b[i]) return false
  return true
}

/** FNV-1a over the index and groups. A hit still checks the contents, so a collision cannot refit the wrong tree. */
function topologyHash(index: Uint32Array | Uint16Array | null, groups: BvhInput['groups'], verts: number): string {
  let h = Math.imul(2166136261 ^ verts, 16777619)
  if (index) for (let i = 0; i < index.length; i++) h = Math.imul(h ^ index[i], 16777619)
  for (const g of groups) {
    h = Math.imul(h ^ g.start, 16777619)
    h = Math.imul(h ^ g.count, 16777619)
    h = Math.imul(h ^ (g.materialIndex ?? -1), 16777619)
  }
  return `${h >>> 0}:${index?.length ?? -1}:${groups.length}:${verts}`
}

function findPoseTree(index: Uint32Array | Uint16Array | null, groups: BvhInput['groups'], verts: number): PoseTree | null {
  const bucket = poseTrees.get(topologyHash(index, groups, verts))
  if (!bucket) return null
  for (const tree of bucket) {
    if (tree.positions.length === verts * 3 && sameGroups(tree.groups, groups) && sameIndex(tree.index, index)) return tree
  }
  return null
}

function geometryFor(position: Float32Array, index: Uint32Array | Uint16Array | null, groups: BvhInput['groups']): BufferGeometry {
  const geometry = new BufferGeometry()
  geometry.setAttribute('position', new BufferAttribute(position, 3))
  if (index) geometry.setIndex(new BufferAttribute(index, 1))
  for (const g of groups) geometry.addGroup(g.start, g.count, g.materialIndex)
  return geometry
}

/** Copies of the roots and the reordered index: the page takes the result, the worker keeps the tree. */
function packTree(bvh: MeshBVH): BvhOutput {
  const s = MeshBVH.serialize(bvh, { cloneBuffers: true }) as unknown as BvhOutput
  return { roots: s.roots, index: s.index, indirectBuffer: s.indirectBuffer ?? null, version: s.version }
}

function keepPoseTree(index: Uint32Array | Uint16Array | null, groups: BvhInput['groups'], positions: Float32Array): MeshBVH {
  // the build reorders the index it is given; the snapshot stays in the caller's order
  const snapshot = index ? index.slice() : null
  const geometry = geometryFor(positions, snapshot ? snapshot.slice() : null, groups)
  const bvh = new MeshBVH(geometry, BVH_OPTIONS)
  const tree: PoseTree = { bvh, positions, index: snapshot, groups: copyGroups(groups) }
  const key = topologyHash(snapshot, tree.groups, positions.length / 3)
  const bucket = poseTrees.get(key)
  if (bucket) bucket.push(tree)
  else poseTrees.set(key, [tree])
  return bvh
}

/**
 * Bakes a mesh at its pose and builds its BVH, in one job. `flip` reverses the winding (a mirrored
 * world transform); `index` and `groups` are the mesh's. The same index and groups refit the tree
 * from the last such bake. A different topology, or no tree yet, builds one.
 */
function bakeAndBuild(args: BakeInput & { index: Uint32Array | Uint16Array | null; groups: BvhInput['groups']; flip: boolean; uv: Float32Array | null }) {
  const baked = bake(args)
  let index = args.index
  if (index && args.flip) {
    for (let i = 0; i + 2 < index.length; i += 3) {
      const t = index[i + 1]
      index[i + 1] = index[i + 2]
      index[i + 2] = t
    }
  }
  if (!index) index = null
  const input = { position: baked.position, index, groups: args.groups }
  const tangent = baked.tangent ?? tangentsFor(input, { normal: baked.normal, uv: args.uv })
  const verts = baked.position.length / 3
  const kept = findPoseTree(index, args.groups, verts)
  if (kept) {
    kept.positions.set(baked.position)
    kept.bvh.refit()
    return { ...baked, tangent, bvh: packTree(kept.bvh) }
  }
  // the tree keeps this copy; `baked.position` goes back to the page with the result
  const bvh = keepPoseTree(index, args.groups, baked.position.slice())
  return { ...baked, tangent, bvh: packTree(bvh) }
}

/** A static mesh's BVH, with tangents when it has none (see TangentInput). */
function buildWithTangents(args: BvhInput & TangentInput): BvhOutput & { tangent: Float32Array | null } {
  const tangent = tangentsFor(args, args)
  return { ...build(args), tangent }
}

export const bvhJobs = { build, buildWithTangents, bake, bakeAndBuild }
export type BvhJobs = typeof bvhJobs
