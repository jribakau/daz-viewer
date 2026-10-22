// A dial drag that moves joint centres emits a `structure` edit per input event (PoseRig.onRest).
// However long the drag, the RTX scene should be exported and reloaded once, after it ends.

import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest'
import * as THREE from 'three/webgpu'

vi.mock('@tauri-apps/api/core', () => ({ invoke: vi.fn(async () => undefined), isTauri: () => false, convertFileSrc: (p: string) => p }))

// the real tracer and denoiser need WebGPU and a wasm module
vi.mock('../../src/lib/viewer/PathTrace', () => ({ PathTrace: class {} }))

const { rtx } = await import('../../src/lib/rtx/rtx.svelte')
const { app } = await import('../../src/lib/state/app.svelte')
const { edits } = await import('../../src/lib/state/edits')

const EXPORT_MS = 2000 // a whole-figure export (assumed)
const LOAD_MS = 3000 // the renderer reading it (assumed)
const sleep = (ms: number) => new Promise((r) => setTimeout(r, ms))

type Internals = {
  wake(): Promise<void>
  exportGlb(): Promise<unknown>
  set(v: unknown): Promise<void>
  pushAll(): Promise<void>
  call(tool: string, args: unknown): Promise<string>
}

let reloads: number[]
const identity = () => ({ nodes: new Set<string>(), materials: new Set<string>(), geometries: new Set<string>(), vertices: new Map(), sunId: null, floorId: null, floorMaterialId: null })

beforeEach(async () => {
  ;(globalThis as { requestAnimationFrame?: unknown }).requestAnimationFrame ??= (f: () => void) => setTimeout(f, 0)
  vi.spyOn(console, 'info').mockImplementation(() => {})
  vi.useFakeTimers()
  reloads = []
  const r = rtx as unknown as Internals
  r.wake = async () => {}
  r.exportGlb = async () => {
    reloads.push(performance.now())
    await sleep(EXPORT_MS)
    return { path: 'scene.glb', identity: identity(), hiddenIds: [], textureBytes: 0 }
  }
  r.set = async () => {
    await sleep(LOAD_MS)
  }
  r.pushAll = async () => {}
  r.call = async () => JSON.stringify({ nodes: [] })
  ;(app as unknown as { viewer: unknown }).viewer = { model: { root: new THREE.Group() }, animator: { hasClips: false, state: { current: -1 } } }
  rtx.running = true
  rtx.liveSync = true
  await rtx.sync.attach(app.viewer!, identity(), [])
})

afterEach(() => {
  vi.restoreAllMocks()
  rtx.sync.detach()
  rtx.running = false
  vi.useRealTimers()
})

describe('a dial drag and the RTX reload', () => {
  for (const seconds of [1, 5, 20]) {
    it(`reloads the scene once, after a ${seconds} s drag`, async () => {
      const t0 = performance.now()
      for (let i = 0; i < seconds * 60; i++) {
        edits.emit({ type: 'structure' })
        await vi.advanceTimersByTimeAsync(16)
      }
      const dragEnd = performance.now() - t0
      await vi.advanceTimersByTimeAsync(60_000)
      const starts = reloads.map((t) => Math.round(t - t0))
      process.stdout.write(`drag ${seconds} s: ${reloads.length} export(s), started at ${starts.join(', ')} ms; drag ended at ${Math.round(dragEnd)} ms\n`)
      expect(reloads.length).toBe(1)
      expect(reloads[0] - t0).toBeGreaterThanOrEqual(dragEnd)
    })
  }
})
