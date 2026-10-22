// A dial drag that moves joint centres emits a `structure` edit per input event (PoseRig.onRest).
// However long the drag, the RTX scene should be exported and reloaded once, after it ends.

import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest'
import * as THREE from 'three/webgpu'
import { buildMaterial } from '../../src/lib/loaders/dson/materials'
import { channels, stubTextures } from '../materials/describe'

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
  r.call = async (_tool, args) => JSON.stringify({ nodes: [], results: ((args as { ops?: unknown[] }).ops ?? []).map(() => ({ ok: true })) })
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

describe('a material preset and the RTX reload', () => {
  const tex = stubTextures()
  const shirt = (roughness: number, image = '/T/ShirtD.jpg') =>
    buildMaterial('Shirt', channels([['Base Color', [0.8, 0.8, 0.9], image], ['Glossy Roughness', roughness]]), tex)

  async function apply(sameImages: boolean, image?: string) {
    const from = shirt(0.7)
    const to = shirt(0.2, image)
    const identity = { nodes: new Set<string>(), materials: new Set([from.uuid]), geometries: new Set<string>(), vertices: new Map(), sunId: null, floorId: null, floorMaterialId: null }
    await rtx.sync.attach(app.viewer!, identity, [])
    reloads.length = 0
    edits.emit({ type: 'swapped', pairs: [{ from, to, sameImages }] })
    await vi.advanceTimersByTimeAsync(30_000)
    return reloads.length
  }

  it('does not reload the scene for a preset that changes numbers', async () => {
    // the whole scene exported again took EXPORT_MS + LOAD_MS for every preset before
    expect(await apply(true)).toBe(0)
  })

  it('reloads once for a preset that changes an image', async () => {
    expect(await apply(false, '/T/OtherD.jpg')).toBe(1)
  })
})
