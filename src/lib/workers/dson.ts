// Parses DSON files in a pool of workers, so a character's dozens of files parse in parallel and
// the page keeps drawing meanwhile.

import { WorkerPool, poolSize } from './rpc'
import type { DsonJobs } from './dsonJobs'

const pool = new WorkerPool<DsonJobs>(
  poolSize(),
  () => new Worker(new URL('./dson.worker.ts', import.meta.url), { type: 'module' }),
  async () => (await import('./dsonJobs')).dsonJobs,
)

/** A file's bytes (moved to the worker) -> its bulk tables, packed, and the rest of the document as JSON text. */
export const parseDson = (bytes: Uint8Array) => pool.call('parse', bytes, [bytes.buffer])
