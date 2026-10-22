// The environment handed to the RTX renderer. A chosen file goes through untouched. Every other
// environment is written once per texture, and an exposure change must not encode it again.
// A new renderer process still receives the path when that write is skipped.

import { afterEach, beforeAll, beforeEach, describe, expect, it, vi } from 'vitest'
import * as THREE from 'three/webgpu'
import type { Viewer } from '../../src/lib/viewer/Viewer'
import type { RtxIdentity } from '../../src/lib/rtx/export'

const SCRATCH = '/cache/rtx'

interface Call {
  cmd: string
  args: unknown
  options?: { headers?: { path?: string } }
}

const calls: Call[] = []
const files = new Set<string>()
let listFails = false

const { invokeMock } = vi.hoisted(() => ({ invokeMock: vi.fn() }))

vi.mock('@tauri-apps/api/core', () => ({
  invoke: (cmd: string, args?: unknown, options?: { headers?: { path?: string } }) => invokeMock(cmd, args, options),
  isTauri: () => false,
  Channel: class Channel {},
}))

// Viewer pulls the path tracer, which imports oidn-web. That package's entry imports
// `./tza` without an extension, which Node cannot resolve. The RTX state tests never denoise.
vi.mock('oidn-web', () => ({ initUNetFromURL: () => Promise.resolve(null) }))

if (typeof window === 'undefined') vi.stubGlobal('window', { devicePixelRatio: 1 })

beforeAll(() => {
  ;(globalThis as { requestAnimationFrame?: (fn: () => void) => number }).requestAnimationFrame ??= (fn) => setTimeout(fn, 0) as unknown as number
})

function writtenPath(call: Call): string | null {
  const header = call.options?.headers?.path
  return header ? decodeURIComponent(header) : null
}

/** Scratch HDR paths written so far, in order. */
function hdrWrites(): string[] {
  return calls.map(writtenPath).filter((p): p is string => !!p && p.endsWith('.hdr'))
}

/** `hdrfile` values pushLook or start actually sent. */
function hdrFilesSent(): string[] {
  return calls
    .filter((c) => c.cmd === 'rtx_set')
    .map((c) => (c.args as { values?: { hdrfile?: string } }).values?.hdrfile)
    .filter((p): p is string => typeof p === 'string')
}

invokeMock.mockImplementation(async (cmd: string, args?: unknown, options?: { headers?: { path?: string } }) => {
  calls.push({ cmd, args, options })
  if (cmd === 'rtx_scratch_dir') return SCRATCH
  if (cmd === 'write_file') {
    const path = options?.headers?.path ? decodeURIComponent(options.headers.path) : ''
    if (path) files.add(path)
    return
  }
  if (cmd === 'list_dir') {
    if (listFails) throw new Error('scratch unreadable')
    const dir = (args as { path: string }).path.replace(/\/+$/, '')
    const prefix = `${dir}/`
    return [...files]
      .filter((p) => p.startsWith(prefix) && !p.slice(prefix.length).includes('/'))
      .map((p) => ({ name: p.slice(prefix.length), isDir: false, size: 1 }))
  }
  if (cmd === 'rtx_start') return { exe: '/renderer', running: true, port: 1, streamPort: 9, log: null }
  if (cmd === 'rtx_call') return JSON.stringify({ nodes: [] })
  if (cmd === 'rtx_stream_get') return JSON.stringify({ rendered: 0, encoded: 0, sent: 0, width: 1, height: 1, fps: 0, clients: 1 })
  if (cmd === 'rtx_set') return 'ok'
  return null
})

function environment(): THREE.DataTexture {
  const tex = new THREE.DataTexture(new Float32Array([0.2, 0.4, 0.8, 1]), 1, 1)
  tex.flipY = true
  tex.needsUpdate = true
  return tex
}

const emptyIdentity = (): RtxIdentity => ({
  nodes: new Set(),
  materials: new Set(),
  geometries: new Set(),
  vertices: new Map(),
  sunId: null,
  floorId: null,
  floorMaterialId: null,
})

type Rtx = typeof import('../../src/lib/rtx/rtx.svelte').rtx
type App = typeof import('../../src/lib/state/app.svelte').app

let rtx: Rtx
let app: App

function installViewer(env: THREE.Texture | null) {
  app.viewer = {
    scene: { environment: env },
    sceneLightsOnly: false,
    raster: { toneMap: 'aces', exposure: 1 },
    camera: { position: { x: 0, y: 1, z: 3 }, up: { x: 0, y: 1, z: 0 }, fov: 40, near: 0.1, far: 100 },
    cameraOptions: { dof: false },
    controls: { target: { x: 0, y: 1, z: 0 }, addEventListener() {}, removeEventListener() {} },
    animator: { hasClips: false, state: { playing: false, current: -1 } },
    model: null,
    suspended: false,
  } as unknown as Viewer
}

async function flushLook() {
  await vi.advanceTimersByTimeAsync(200)
}

beforeEach(async () => {
  calls.length = 0
  files.clear()
  listFails = false
  vi.resetModules()
  const exp = await import('../../src/lib/rtx/export')
  vi.spyOn(exp, 'exportScene').mockResolvedValue({
    glb: new ArrayBuffer(8),
    seconds: 0,
    identity: emptyIdentity(),
    hiddenIds: [],
    textureBytes: 0,
  })
  ;({ rtx } = await import('../../src/lib/rtx/rtx.svelte'))
  ;({ app } = await import('../../src/lib/state/app.svelte'))
  app.settings.hdri = null
  app.settings.rtxRefine = false
  vi.useFakeTimers()
})

afterEach(async () => {
  await rtx?.stop()
  if (app) app.viewer = null
  vi.useRealTimers()
})

describe('RTX environment file', () => {
  it('sends a new environment once and does not encode it again for an exposure change', async () => {
    const studio = environment()
    const preset = environment()
    installViewer(studio)
    rtx.running = true

    rtx.pushLook()
    await flushLook()
    const studioPath = `${SCRATCH}/env-${studio.uuid}.hdr`
    expect(hdrWrites()).toEqual([studioPath])
    expect(studioPath.endsWith('/studio.hdr')).toBe(false)
    const bytes = calls.find((c) => writtenPath(c) === studioPath)?.args as Uint8Array
    expect(new TextDecoder().decode(bytes.subarray(0, 10))).toBe('#?RADIANCE')
    expect(hdrFilesSent()).toEqual([studioPath])

    calls.length = 0
    ;(app.viewer as unknown as { raster: { exposure: number } }).raster.exposure = 1.4
    rtx.pushLook()
    await flushLook()
    expect(hdrWrites()).toEqual([])
    const look = calls.find((c) => c.cmd === 'rtx_set')
    const values = (look?.args as { values: { hdrfile?: string; tmExposure: number } }).values
    expect(values.hdrfile).toBeUndefined()
    expect(values.tmExposure).toBeCloseTo(1.4 / 0.6)

    calls.length = 0
    installViewer(preset)
    ;(app.viewer as unknown as { raster: { exposure: number } }).raster.exposure = 1.4
    rtx.pushLook()
    await flushLook()
    const presetPath = `${SCRATCH}/env-${preset.uuid}.hdr`
    expect(presetPath).not.toBe(studioPath)
    expect(hdrWrites()).toEqual([presetPath])
    expect(hdrFilesSent()).toEqual([presetPath])

    // the same studio texture again is a different path from the preset, so it is written once more
    calls.length = 0
    installViewer(studio)
    rtx.pushLook()
    await flushLook()
    expect(hdrWrites()).toEqual([studioPath])
    expect(hdrFilesSent()).toEqual([studioPath])

    calls.length = 0
    rtx.pushLook()
    await flushLook()
    expect(hdrWrites()).toEqual([])
    expect(hdrFilesSent()).toEqual([])
  })

  it('passes a chosen HDRI path through without encoding', async () => {
    installViewer(environment())
    rtx.running = true
    app.settings.hdri = '/maps/picked.hdr'

    rtx.pushLook()
    await flushLook()
    expect(hdrWrites()).toEqual([])
    expect(hdrFilesSent()).toEqual(['/maps/picked.hdr'])

    calls.length = 0
    rtx.pushLook()
    await flushLook()
    expect(hdrWrites()).toEqual([])
    expect(hdrFilesSent()).toEqual([])

    calls.length = 0
    app.settings.hdri = null
    rtx.pushLook()
    await flushLook()
    const env = app.viewer!.scene.environment as THREE.DataTexture
    expect(hdrWrites()).toEqual([`${SCRATCH}/env-${env.uuid}.hdr`])
    expect(hdrFilesSent()).toEqual([`${SCRATCH}/env-${env.uuid}.hdr`])
  })

  it('rewrites a scratch file that is gone, and writes again when the folder cannot be listed', async () => {
    const env = environment()
    installViewer(env)
    rtx.running = true
    rtx.pushLook()
    await flushLook()
    const path = `${SCRATCH}/env-${env.uuid}.hdr`
    files.delete(path)

    calls.length = 0
    rtx.pushLook()
    await flushLook()
    expect(hdrWrites()).toEqual([path])
    // the path string did not change, so the running renderer is not sent hdrfile again
    expect(hdrFilesSent()).toEqual([])

    files.delete(path)
    listFails = true
    calls.length = 0
    rtx.pushLook()
    await flushLook()
    expect(hdrWrites()).toEqual([path])
  })

  it('passes --hdrfile to a new process even when the scratch file is already written', async () => {
    const env = environment()
    installViewer(env)
    rtx.exe = '/renderer'
    await rtx.start()
    const path = `${SCRATCH}/env-${env.uuid}.hdr`
    if (!rtx.running) throw new Error(app.notices.map((n) => n.text).join('\n') || 'renderer did not start')
    expect(hdrWrites()).toEqual([path])
    expect(calls.filter((c) => c.cmd === 'rtx_start').map((c) => (c.args as { hdr: string }).hdr)).toEqual([path])

    await rtx.stop()
    const written = hdrWrites().length
    await rtx.start()
    if (!rtx.running) throw new Error(app.notices.map((n) => n.text).join('\n') || 'renderer did not start again')
    expect(hdrWrites().length).toBe(written)
    expect(calls.filter((c) => c.cmd === 'rtx_start').map((c) => (c.args as { hdr: string }).hdr)).toEqual([path, path])

    await rtx.stop()
    files.delete(path)
    await rtx.start()
    if (!rtx.running) throw new Error(app.notices.map((n) => n.text).join('\n') || 'renderer did not start after the file went missing')
    expect(hdrWrites().at(-1)).toBe(path)
    expect(calls.filter((c) => c.cmd === 'rtx_start').map((c) => (c.args as { hdr: string }).hdr).at(-1)).toBe(path)
  })
})
