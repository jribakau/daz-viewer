// Bounding volume hierarchies for the path tracer, built off the page's thread: the same
// three-mesh-bvh build the tracer would run itself (SAH, leaves of five triangles), serialized
// for the page to attach to its geometry. Posed meshes are baked first (bake.ts) in the same job.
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

/**
 * Bakes a mesh at its pose and builds its BVH, in one job. `flip` reverses the winding (a mirrored
 * world transform); `index` and `groups` are the mesh's.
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
  // the build reads the positions and reorders only the index: it can have the baked array itself
  const bvh = build(input)
  return { ...baked, tangent, bvh }
}

/** A static mesh's BVH, with tangents when it has none (see TangentInput). */
function buildWithTangents(args: BvhInput & TangentInput): BvhOutput & { tangent: Float32Array | null } {
  const tangent = tangentsFor(args, args)
  return { ...build(args), tangent }
}

export const bvhJobs = { build, buildWithTangents, bake, bakeAndBuild }
export type BvhJobs = typeof bvhJobs
