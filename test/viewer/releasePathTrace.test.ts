// A model that leaves while the view is in raster mode takes the path tracer's capture of it along.

import { describe, expect, it, vi } from 'vitest'

// the real tracer and denoiser need WebGPU and a wasm module
vi.mock('../../src/lib/viewer/PathTrace', () => ({ PathTrace: class {} }))

const { Viewer } = await import('../../src/lib/viewer/Viewer')

type Internals = { pathTrace: { dispose: () => void } | null; mode: string; building: boolean; lastPt: unknown; ptDirty: boolean; releasePathTrace(): void }

function viewer(over: Partial<Internals> = {}) {
  const v = Object.create(Viewer.prototype) as unknown as Internals
  const dispose = vi.fn()
  Object.assign(v, { pathTrace: { dispose }, mode: 'raster', building: false, lastPt: {}, ptDirty: false }, over)
  return { v, dispose }
}

describe('releasing the path tracer', () => {
  it('disposes it when the view is in raster mode', () => {
    const { v, dispose } = viewer()
    v.releasePathTrace()
    expect(dispose).toHaveBeenCalledTimes(1)
    expect(v.pathTrace).toBeNull()
    expect(v.lastPt).toBeNull()
    expect(v.ptDirty).toBe(true) // the next switch to path tracing captures again
  })
  it('keeps it while path tracing, which captures the new model itself', () => {
    const { v, dispose } = viewer({ mode: 'pathtrace' })
    v.releasePathTrace()
    expect(dispose).not.toHaveBeenCalled()
    expect(v.pathTrace).not.toBeNull()
  })
  it('keeps it during a build, which still holds it', () => {
    const { v, dispose } = viewer({ building: true })
    v.releasePathTrace()
    expect(dispose).not.toHaveBeenCalled()
  })
  it('does nothing when there is none', () => {
    const { v } = viewer({ pathTrace: null })
    expect(() => v.releasePathTrace()).not.toThrow()
  })
})
