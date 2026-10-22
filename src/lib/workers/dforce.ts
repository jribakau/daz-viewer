// The page's handle on the dForce worker.

import { WorkerClient } from './rpc'
import type { DforceJobs } from './dforceJobs'

export const dforceWorker = new WorkerClient<DforceJobs>(
  () => new Worker(new URL('./dforce.worker.ts', import.meta.url), { type: 'module' }),
  async () => (await import('./dforceJobs')).dforceJobs,
)
