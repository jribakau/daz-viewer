// The RTX half of the benchmark: the native renderer (vk_gltf_renderer, headless with --mcp, as
// src-tauri/src/rtx.rs starts it) given the scenes the app exported in the page, and timed through
// the same MCP calls the app makes. Putting an item on is done both ways the app has done it: a
// full re-export loaded as a new scene (`scenefile`), and the item alone merged in
// (`vk_gltf_add_scene`); the two must end in the same image.
//
// It runs where the renderer runs: on a GPU, or on Mesa's lavapipe with a USE_SOFTWARE_VULKAN
// build (see bench/README.md).

import { spawn } from 'node:child_process'
import { existsSync, readFileSync } from 'node:fs'
import { join } from 'node:path'

/** A minimal MCP client over streamable HTTP: one session, tools/call. */
export class Mcp {
  constructor(port) {
    this.url = `http://127.0.0.1:${port}/mcp`
    this.session = null
    this.id = 0
  }

  async post(body) {
    const headers = { 'Content-Type': 'application/json', Accept: 'application/json, text/event-stream' }
    if (this.session) headers['Mcp-Session-Id'] = this.session
    const res = await fetch(this.url, { method: 'POST', headers, body: JSON.stringify(body) })
    this.session = res.headers.get('mcp-session-id') ?? this.session
    let text = await res.text()
    if (!res.ok) throw new Error(`MCP ${res.status}: ${text.slice(0, 200)}`)
    if (/^(event|data):/m.test(text)) text = text.split('\n').filter((l) => l.startsWith('data:')).map((l) => l.slice(5)).join('')
    return text.trim() ? JSON.parse(text) : null
  }

  async connect() {
    await this.post({ jsonrpc: '2.0', id: ++this.id, method: 'initialize', params: { protocolVersion: '2025-03-26', capabilities: {}, clientInfo: { name: 'bench', version: '1' } } })
    await this.post({ jsonrpc: '2.0', method: 'notifications/initialized' })
  }

  /** Calls a tool; resolves with its text, rejects with its error. */
  async call(name, args = {}) {
    const r = await this.post({ jsonrpc: '2.0', id: ++this.id, method: 'tools/call', params: { name, arguments: args } })
    if (r.error) throw new Error(`${name}: ${JSON.stringify(r.error)}`)
    const text = (r.result?.content ?? []).map((c) => c.text ?? '').join('\n')
    if (r.result?.isError) throw new Error(`${name}: ${text}`)
    return text
  }

  set(values) {
    return this.call('nvpro_set_parameters', { values })
  }
}

const sleep = (ms) => new Promise((r) => setTimeout(r, ms))
const timed = async (fn) => {
  const t = performance.now()
  const r = await fn()
  return [Math.round(performance.now() - t), r]
}

/**
 * Runs the RTX flow on the GLBs in `dir` (base.glb, full.glb, part.glb from the page) with the
 * ids in `edit` and `shirt`. Returns timings and the screenshots' paths.
 */
export async function runRtx({ exe, dir, edit, shirt, port = 7860, width = 320, height = 240, settleMs = 6000, log = () => {}, cacheDir = null }) {
  if (!existsSync(exe)) throw new Error(`no RTX renderer at ${exe}`)
  const out = {}
  const t0 = performance.now()
  const args = ['--headless', '--frames', '0', '--mcp', '--mcpPort', String(port), '--editable', '--size', String(width), String(height), '--scenefile', join(dir, 'base.glb')]
  if (cacheDir) args.push('--cacheDir', cacheDir)
  const proc = spawn(exe, args, {
    cwd: dir,
    stdio: ['ignore', 'pipe', 'pipe'],
  })
  let stderr = ''
  proc.stdout.on('data', () => {})
  proc.stderr.on('data', (d) => (stderr = (stderr + d).slice(-4000)))
  const exited = new Promise((r) => proc.on('exit', (code) => r(code)))
  const mcp = new Mcp(port)
  try {
    // started: MCP answers and the scene is in (the first start compiles the shaders)
    for (;;) {
      if (proc.exitCode !== null) throw new Error(`the renderer exited (${proc.exitCode}):\n${stderr}`)
      try {
        if (!mcp.session) await mcp.connect()
        JSON.parse(await mcp.call('vk_gltf_scene_info'))
        break
      } catch {
        mcp.session = null
        await sleep(250)
      }
      if (performance.now() - t0 > 300_000) throw new Error('the renderer did not start within 5 minutes')
    }
    // Scene info is the start. DLSS is not turned on: the screenshots are the fixed accumulation,
    // and a build without DLSS would reject the parameter. The compile that DLSS triggers is the
    // app's cost, not this metric.
    out.startMs = Math.round(performance.now() - t0)
    // a short, fixed accumulation, so two images of the same scene come out the same
    await mcp.set({ ptMaxFrames: 4 })
    await sleep(settleMs)
    const shot = async (name) => {
      const file = join(dir, `${name}.png`)
      await mcp.set({ screenshot: file })
      await sleep(1500)
      return file
    }

    // the old way: the whole scene again, as a new scene file
    log('reload full scene')
    ;[out.reloadFullMs] = await timed(() => mcp.set({ scenefile: join(dir, 'full.glb') }))
    await sleep(settleMs)
    out.fullImage = await shot('rtx-full')

    // the new way: back to the figure, then the shirt merged in
    if (existsSync(join(dir, 'part.glb'))) {
      await mcp.set({ scenefile: join(dir, 'base.glb') })
      await sleep(settleMs)
      log('add part')
      ;[out.addPartMs] = await timed(() => mcp.call('vk_gltf_add_scene', { file: join(dir, 'part.glb') }))
      await sleep(settleMs)
      out.partImage = await shot('rtx-part')
      // taking it off is hiding it
      if (shirt?.length) {
        ;[out.removeMs] = await timed(() => mcp.call('vk_gltf_edit', { ops: shirt.map((id) => ({ op: 'set_node', id, visible: false })) }))
        await sleep(settleMs)
      }
    }

    // live edits, each a round trip that lands in the next frame
    const lat = async (fn, n = 5) => {
      const ms = []
      for (let i = 0; i < n; i++) {
        const [t] = await timed(fn)
        ms.push(t)
        await sleep(300)
      }
      return ms.sort((a, b) => a - b)[Math.floor(n / 2)]
    }
    if (edit?.hip) out.poseEditMs = await lat(() => mcp.call('vk_gltf_edit', { ops: [{ op: 'set_node', id: edit.hip, rotation: [0, 0.05, 0, 0.99875] }] }))
    if (edit?.geometry) {
      out.sparseVertexEditMs = await lat(() => mcp.call('vk_gltf_edit', { ops: [{ op: 'set_vertices', id: edit.geometry, indices: edit.indices, positions: edit.positions }] }))
      out.fullVertexEditMs = await lat(() => mcp.call('vk_gltf_edit', { ops: [{ op: 'set_vertices', id: edit.geometry, positions: edit.allPositions }] }))
    }
    return out
  } finally {
    try {
      await mcp.call('nvpro_shutdown')
    } catch {
      /* gone already */
    }
    await Promise.race([exited, sleep(5000)])
    if (proc.exitCode === null) proc.kill('SIGKILL')
  }
}

/** The PNG at `file` as base64, or null. */
export const pngBase64 = (file) => (file && existsSync(file) ? readFileSync(file).toString('base64') : null)
