// Builds the path tracer's BVHs in a pool of workers, so a scene of several large meshes builds in
// parallel and the page keeps drawing meanwhile.

import * as THREE from 'three/webgpu'
import { MeshBVH } from 'three-mesh-bvh'
import { WorkerPool, poolSize } from './rpc'
import type { BvhJobs } from './bvhJobs'

const pool = new WorkerPool<BvhJobs>(
  poolSize(),
  () => new Worker(new URL('./bvh.worker.ts', import.meta.url), { type: 'module' }),
  async () => (await import('./bvhJobs')).bvhJobs,
)

type WithBvh = THREE.BufferGeometry & { boundsTree?: unknown }

/**
 * Gives every geometry without one a BVH, built in the pool. The build reorders the index, so a
 * geometry's index takes the reordered one. Resolves once all are attached.
 */
export async function buildBvhs(geometries: Iterable<THREE.BufferGeometry>): Promise<void> {
  const todo = [...new Set(geometries)].filter((g) => !(g as WithBvh).boundsTree && g.attributes.position)
  await Promise.all(
    todo.map(async (g) => {
      const pos = g.attributes.position as THREE.BufferAttribute
      // positions as plain floats, copied: the page keeps drawing from its own
      const position = pos.array instanceof Float32Array && pos.itemSize === 3 && !(pos as unknown as THREE.InterleavedBufferAttribute).isInterleavedBufferAttribute ? pos.array.slice() : packed(pos)
      const index = g.index ? (g.index.array as Uint32Array | Uint16Array).slice() : null
      const out = await pool.call('build', { position, index, groups: g.groups.map((x) => ({ start: x.start, count: x.count, materialIndex: x.materialIndex })) }, [position.buffer, ...(index ? [index.buffer] : [])])
      // the geometry may have been re-indexed meanwhile (polygons hidden): its old BVH would not fit
      if (g.index && g.index.count !== out.index.length) return
      ;(g as WithBvh).boundsTree = MeshBVH.deserialize(out as never, g as never, { setIndex: true })
    }),
  )
}

function packed(attr: THREE.BufferAttribute): Float32Array {
  const out = new Float32Array(attr.count * 3)
  for (let i = 0; i < attr.count; i++) {
    out[i * 3] = attr.getX(i)
    out[i * 3 + 1] = attr.getY(i)
    out[i * 3 + 2] = attr.getZ(i)
  }
  return out
}
