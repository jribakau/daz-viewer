// Decodes images three would decode on the page's thread, in a pool of workers: environments
// (HDR, EXR) and TIFF textures. The bytes move to the worker; the pixels come back without a copy.

import * as THREE from 'three/webgpu'
import { WorkerPool, poolSize } from './rpc'
import type { DecodeJobs, EnvironmentKind } from './decodeJobs'

export type { EnvironmentKind }

const pool = new WorkerPool<DecodeJobs>(
  poolSize(),
  () => new Worker(new URL('./decode.worker.ts', import.meta.url), { type: 'module' }),
  async () => (await import('./decodeJobs')).decodeJobs,
)

/**
 * An HDR or EXR environment from its bytes (moved to the worker), as the texture three's loader
 * would make: the worker parses, and three's own DataTextureLoader applies the settings.
 */
export async function decodeEnvironment(bytes: ArrayBuffer, kind: EnvironmentKind): Promise<THREE.DataTexture> {
  const texData = await pool.call('environment', { bytes, kind }, [bytes])
  class Parsed extends THREE.DataTextureLoader {
    parse() {
      return texData
    }
  }
  return new Parsed().createDataTexture(new ArrayBuffer(0))
}

/** A TIFF from its bytes (moved to the worker) as an ImageBitmap no larger than `maxSize` on its long edge. */
export const decodeTiff = (bytes: ArrayBuffer, maxSize: number) => pool.call('tiff', { bytes, maxSize }, [bytes])
