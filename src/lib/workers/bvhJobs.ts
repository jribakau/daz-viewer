// Bounding volume hierarchies for the path tracer, built off the page's thread: the same
// three-mesh-bvh build the tracer would run itself (SAH, leaves of five triangles), serialized
// for the page to attach to its geometry.

import { BufferAttribute, BufferGeometry } from 'three'
import { MeshBVH, SAH } from 'three-mesh-bvh'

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

export const bvhJobs = { build }
export type BvhJobs = typeof bvhJobs
