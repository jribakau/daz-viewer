// The page's handle on the mesh worker. One worker holds every mesh's subdivision, so jobs for a
// mesh find its state; a mesh's state is released when the last DsonMesh using it is collected.

import { WorkerClient } from './rpc'
import type { MeshJobs } from './meshJobs'

export const meshWorker = new WorkerClient<MeshJobs>(
  () => new Worker(new URL('./mesh.worker.ts', import.meta.url), { type: 'module' }),
  async () => (await import('./meshJobs')).meshJobs,
)

let nextKey = 1
export const newMeshKey = () => nextKey++

const holders = new Map<number, number>()
const registry = typeof FinalizationRegistry !== 'undefined' ? new FinalizationRegistry<number>((key) => release(key)) : null

function release(key: number) {
  const n = (holders.get(key) ?? 1) - 1
  if (n > 0) holders.set(key, n)
  else {
    holders.delete(key)
    meshWorker.call('release', { key }).catch(() => {})
  }
}

/** Ties the worker's state for `key` to `owner`: freed once every owner is garbage. */
export function holdMesh(owner: object, key: number) {
  holders.set(key, (holders.get(key) ?? 0) + 1)
  registry?.register(owner, key)
}
