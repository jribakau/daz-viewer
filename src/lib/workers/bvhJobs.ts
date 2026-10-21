// Bounding volume hierarchies for the path tracer, built off the page's thread: the same
// three-mesh-bvh build the tracer would run itself (SAH, leaves of five triangles), serialized
// for the page to attach to its geometry. Posed meshes are baked first (bake.ts) in the same job.

import { BufferAttribute, BufferGeometry } from 'three'
import { MeshBVH, SAH } from 'three-mesh-bvh'
import { bake, type BakeInput } from './bake'

export type { BakeInput }

export interface BvhInput {
  position: Float32Array
  index: Uint32Array | Uint16Array | null
  groups: { start: number; count: number; materialIndex?: number }[]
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
function bakeAndBuild(args: BakeInput & { index: Uint32Array | Uint16Array | null; groups: BvhInput['groups']; flip: boolean }) {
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
  // the build reads the positions and reorders only the index: it can have the baked array itself
  const bvh = build({ position: baked.position, index, groups: args.groups })
  return { ...baked, bvh }
}

export const bvhJobs = { build, bake, bakeAndBuild }
export type BvhJobs = typeof bvhJobs
