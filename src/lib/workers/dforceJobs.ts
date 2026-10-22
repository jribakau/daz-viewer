// The dForce settle off the page. The mesh worker stays free to build and refine.

import { settle, type SettleMesh, type SettleOptions } from '../dforce/solver'

function run(req: { meshes: SettleMesh[] } & SettleOptions): { positions: Float32Array[] } {
  return { positions: settle(req.meshes, req) }
}

export const dforceJobs = { settle: run }
export type DforceJobs = typeof dforceJobs
