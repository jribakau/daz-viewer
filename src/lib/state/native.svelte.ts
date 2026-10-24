// The native scene: the renderer process owns the figures (it loads, poses and renders them) and
// this client is the UI's side of it. It starts the renderer through Tauri (src-tauri/src/native.rs),
// then talks to it directly over loopback HTTP (native/vk_gltf_renderer/src/fv_protocol.hpp):
//   - commands: POST /cmd {id, cmd, args} -> {ok, rev, result | error}
//   - state: GET /events, server-sent events of topic snapshots and JSON merge patches, kept here
//     in `topics` for the panels to read
//   - input: POST /input, the viewport's pointer and wheel events, sent once per animation frame
//   - frames: GET /stream (MJPEG), shown in an <img> by NativeViewport.svelte
// Every request carries the session's token (?t=).

import { invoke } from '@tauri-apps/api/core'
import { app } from './app.svelte'
import { contentDirs } from '../actions'
import { mountRoots } from '../ipc'
import { fromTopic, lightingPatch } from '../native/lighting'
import { RtxQuality } from '../native/rtx'
import type { RenderMode } from '../options'

interface NativeStatus {
  exe: string | null
  running: boolean
  base: string | null
  token: string | null
  texServer: string | null
  log: string | null
}

type Json = null | boolean | number | string | Json[] | { [key: string]: Json }

/** Commands that don't change the image, so they don't wake RTX from refining (params.set: RTX's own). */
const READS = new Set(['camera.get', 'params.get', 'params.set', 'render.status', 'scene.state'])
/**
 * Commands that only read, sent at once. The renderer serves requests on a thread pool, so the
 * others go one after another: a later edit (a slider's newer value, the refine switch) must not
 * land before an earlier one.
 */
const UNORDERED = new Set(['camera.get', 'params.get', 'render.status', 'scene.state'])

/** RFC 7386: the patch's keys replace the target's, null removes, objects merge recursively. */
export function mergePatch(target: Json, patch: Json): Json {
  if (patch === null || typeof patch !== 'object' || Array.isArray(patch)) return patch
  const out: { [key: string]: Json } = target && typeof target === 'object' && !Array.isArray(target) ? { ...target } : {}
  for (const [k, v] of Object.entries(patch)) {
    if (v === null) delete out[k]
    else out[k] = mergePatch(out[k] ?? null, v)
  }
  return out
}

class NativeClient {
  /** `http://127.0.0.1:<port>` of the running renderer, or null before it started. */
  base = $state<string | null>(null)
  token = $state<string | null>(null)
  starting = $state(false)
  error = $state<string | null>(null)
  /** Every topic's current state, by topic name ("scene", "pose/fig:1", ...). */
  topics = $state<Record<string, Json>>({})
  /** The size last asked of the renderer's frame, in device pixels (asked before it runs too). */
  size = $state({ width: 0, height: 0 })
  private texServer: string | null = null
  private events: EventSource | null = null
  private nextId = 1
  private input: unknown[] = []
  private inputScheduled = false
  /** The Light tab changed since the last `lighting.set`. */
  private lightingDirty = false
  /** A `lighting.set` is queued or on its way; the topic isn't copied back meanwhile, so a slider doesn't jump back to a value it just left. */
  private lightingSending = false
  private flushing: Promise<void> | null = null
  /** A start in progress, which a second start or a stop waits for. */
  private startJob: Promise<void> | null = null
  /** Bumped by stop(): a start that was under way when it came drops what it gets. */
  private session = 0
  /** When the renderer last started, so a crash right after a start doesn't restart it in a loop. */
  private startedAt = 0
  /** The ordered commands, one after another. */
  private chain: Promise<unknown> = Promise.resolve()
  /** The render mode last published, to notice entering and leaving RTX. */
  private mode: RenderMode = 'raster'
  /** RTX quality: the Render tab's settings and the refine switch (native/rtx.ts). */
  readonly rtx = new RtxQuality({
    set: (values) => this.cmd('params.set', { values }),
    rtx: () => this.mode === 'rtx',
    playing: () => !!(this.topics.animation as { playing?: boolean } | undefined)?.playing,
    settings: () => app.settings,
    raster: () => app.raster,
  })

  /** The id of the figure (or imported model) the renderer shows: "fig:2", "model:3"; null with none. */
  get figure(): string | null {
    return (this.topics.scene as { figure?: string } | undefined)?.figure ?? null
  }

  /**
   * A topic of the figure shown, "pose/<figure>" or "morphs/<figure>". A replaced figure's topics
   * stay behind (emptied), so the prefix alone would find the wrong one.
   */
  figureTopic<T>(prefix: 'pose/' | 'morphs/'): T | null {
    const id = this.figure
    return id ? ((this.topics[prefix + id] as T | undefined) ?? null) : null
  }

  /** The shown figure can be posed: its pose topic lists bones. */
  get posable(): boolean {
    return Object.keys(this.figureTopic<{ bones?: object }>('pose/')?.bones ?? {}).length > 0
  }

  /** An environment image is decoding in the renderer. */
  get envLoading(): boolean {
    const l = this.topics.lighting as { env?: { loading?: boolean } } | undefined
    return !!l?.env?.loading
  }

  /** The URL of a renderer endpoint, token included. */
  url(path: string): string {
    const sep = path.includes('?') ? '&' : '?'
    return `${this.base}${path}${sep}t=${this.token}`
  }

  /** Starts the renderer (or finds it running), follows its events and hands it the app's settings. */
  async start(width: number, height: number) {
    this.size = { width: Math.round(width), height: Math.round(height) }
    if (this.base) return
    this.startJob ??= this.run().finally(() => (this.startJob = null))
    return this.startJob
  }

  private async run() {
    const session = this.session
    this.starting = true
    this.error = null
    try {
      const start = { ...this.size }
      const s = await invoke<NativeStatus>('native_start', start)
      if (!s.base || !s.token) throw new Error('The renderer did not report where it is')
      // stopped while it started: that stop has the process
      if (session !== this.session) return
      this.startedAt = Date.now()
      this.base = s.base
      this.token = s.token
      this.texServer = s.texServer
      // the app's lighting goes over the renderer's, not the other way round
      this.lightingDirty = this.lightingSending = true
      this.follow()
      // resized while it started
      if (this.size.width !== start.width || this.size.height !== start.height) this.resize(this.size.width, this.size.height)
      await this.applySettings()
    } catch (e) {
      this.error = String(e)
      app.notify(`Renderer: ${e}`, 'error')
      // running but not set up: the app's lighting still goes over the renderer's before any comes back
      if (this.base) {
        this.lightingDirty = true
        void this.flushLighting()
      } else this.lightingSending = false
    } finally {
      this.starting = false
    }
  }

  async stop() {
    this.session++
    await this.startJob?.catch(() => {})
    this.rtx.stop()
    this.mode = 'raster'
    this.events?.close()
    this.events = null
    this.base = this.token = null
    this.topics = {}
    this.checkJobs()
    this.lightingDirty = this.lightingSending = false
    await invoke('native_stop').catch(() => {})
  }

  /** The content folders, texture server and quality settings the renderer loads with. */
  async applySettings() {
    const dirs = await contentDirs()
    const rootId = dirs.length ? await mountRoots(dirs) : ''
    await this.cmd('settings.apply', {
      libraryRoots: dirs,
      rootId,
      texServer: this.texServer ?? '',
      maxTextureSize: app.settings.maxTextureSize,
      subdivision: app.settings.subdivision,
    })
    const v = app.settings.view
    const c = app.settings.camera
    await this.cmd('view.set', { display: v.display, grid: v.grid })
    await this.cmd('camera.set', { focalLength: c.focalLength, dof: c.dof, fStop: c.fStop, focusMode: c.focusMode, focusDistance: c.focusDistance })
    this.lightingDirty = true
    await this.flushLighting()
  }

  /** Sends the Light tab's state (and the Real-time shadow and ground options); changes within a frame go as one patch. */
  sendLighting() {
    if (!this.base) return
    this.lightingDirty = true
    if (this.lightingSending) return
    this.lightingSending = true
    requestAnimationFrame(() => void this.flushLighting())
  }

  // one patch at a time, so the renderer applies them in order
  private flushLighting(): Promise<void> {
    this.flushing ??= this.sendPendingLighting().finally(() => {
      this.flushing = null
      if (this.lightingDirty && this.base) return void this.flushLighting()
      this.lightingSending = false
      this.syncLighting()
    })
    return this.flushing
  }

  private async sendPendingLighting() {
    this.lightingSending = true
    while (this.lightingDirty && this.base) {
      this.lightingDirty = false
      try {
        await this.cmd('lighting.set', lightingPatch(app.lighting, app.raster, app.settings.hdri) as Record<string, unknown>)
      } catch (e) {
        app.notify(`Lighting: ${(e as Error).message ?? e}`, 'warn')
      }
    }
  }

  /** The renderer's lighting into the panels: what presets, clamping and failed loads changed. */
  private syncLighting() {
    if (this.lightingSending) return
    const values = fromTopic(this.topics.lighting)
    if (values) app.syncLighting(values)
  }

  /** Real-time or RTX, with the Render tab's skin model for RTX. */
  async setMode(mode: RenderMode) {
    await this.cmd('render.mode', { mode, skin: app.settings.rtxSkinMode })
  }

  /**
   * Runs a command; throws with the renderer's message when it fails.
   * `touch: false` leaves a settled RTX view refining. Use it for a command that does not change
   * the picture, such as which thing a click selects.
   */
  async cmd<T = Json>(name: string, args: Record<string, unknown> = {}, opts?: { touch?: boolean }): Promise<T> {
    if (!this.base) throw new Error('The renderer is not running')
    if (opts?.touch !== false && !READS.has(name)) this.rtx.touch()
    if (UNORDERED.has(name)) return this.send<T>(name, args)
    const next = this.chain.then(() => this.send<T>(name, args))
    this.chain = next.catch(() => {})
    return next
  }

  private async send<T>(name: string, args: Record<string, unknown>): Promise<T> {
    if (!this.base) throw new Error('The renderer is not running')
    // text/plain posts without a CORS preflight
    const res = await fetch(this.url('/cmd'), { method: 'POST', headers: { 'Content-Type': 'text/plain' }, body: JSON.stringify({ id: this.nextId++, cmd: name, args }) })
    const answer = (await res.json()) as { ok: boolean; result?: T; error?: string }
    if (!answer.ok) throw new Error(answer.error ?? `${name} failed`)
    return answer.result as T
  }

  /** Jobs being waited for, each checked again whenever the jobs topic changes or the renderer stops. */
  private jobWaiters = new Set<() => void>()

  private checkJobs() {
    for (const check of [...this.jobWaiters]) check()
  }

  /** Resolves when a job the renderer started (a load, a wear) is done; rejects when it failed. */
  waitJob(id: unknown, timeoutMs = 20 * 60_000): Promise<void> {
    const key = String(id)
    return new Promise<void>((resolve, reject) => {
      const settle = (finish: () => void) => {
        this.jobWaiters.delete(check)
        clearTimeout(timer)
        finish()
      }
      const check = () => {
        const job = (this.topics.jobs as Record<string, { state?: string; error?: string }> | undefined)?.[key]
        if (job?.state === 'done') settle(resolve)
        else if (job?.state === 'failed') settle(() => reject(new Error(job.error ?? 'the job failed')))
        else if (!this.base) settle(() => reject(new Error('The renderer is not running')))
      }
      const timer = setTimeout(() => settle(() => reject(new Error('the job took too long'))), timeoutMs)
      this.jobWaiters.add(check)
      check()
    })
  }

  /** Queues a viewport input event; the queue goes out once per animation frame. */
  sendInput(event: Record<string, unknown>) {
    if (!this.base) return
    this.rtx.touch()
    this.input.push(event)
    if (this.inputScheduled) return
    this.inputScheduled = true
    requestAnimationFrame(() => {
      this.inputScheduled = false
      const batch = this.input
      this.input = []
      if (batch.length) void fetch(this.url('/input'), { method: 'POST', headers: { 'Content-Type': 'text/plain' }, body: JSON.stringify(batch) }).catch(() => {})
    })
  }

  /** The renderer's frame size, in device pixels. */
  resize(width: number, height: number) {
    this.size = { width: Math.round(width), height: Math.round(height) }
    if (!this.base) return
    void fetch(this.url(`/size?w=${Math.max(16, Math.round(width))}&h=${Math.max(16, Math.round(height))}`)).catch(() => {})
  }

  private follow() {
    this.events?.close()
    const es = new EventSource(this.url('/events'))
    es.onmessage = (m) => {
      const e = JSON.parse(m.data) as { topic: string; kind: 'snapshot' | 'patch'; data: Json }
      this.topics[e.topic] = e.kind === 'snapshot' ? e.data : mergePatch(this.topics[e.topic] ?? null, e.data)
      if (e.topic === 'notices' && e.kind === 'patch') this.announce(e.data)
      else if (e.topic === 'lighting') this.syncLighting()
      else if (e.topic === 'render') this.modeChanged()
      else if (e.topic === 'jobs') this.checkJobs()
    }
    // the stream dropped: the renderer may have died (a lost device), which nothing else would notice
    es.onerror = () => void this.checkAlive(es)
    this.events = es
  }

  private async checkAlive(es: EventSource) {
    if (es !== this.events) return
    const s = await invoke<NativeStatus>('native_status').catch(() => null)
    if (es !== this.events || s?.running) return
    const quick = Date.now() - this.startedAt < 60_000
    const { width, height } = this.size
    await this.stop()
    this.error = `The renderer stopped unexpectedly${s?.log ? ` (its log: ${s.log})` : ''}.`
    app.notify(this.error, 'error', 12000)
    // once, not in a loop: a renderer that dies right after starting is reported instead
    if (!quick) void this.start(width, height)
  }

  /** Entering RTX sets its quality up; leaving it stops the refine countdown. */
  private modeChanged() {
    const mode: RenderMode = (this.topics.render as { mode?: string } | undefined)?.mode === 'rtx' ? 'rtx' : 'raster'
    if (mode === this.mode) return
    this.mode = mode
    if (mode === 'rtx') void this.rtx.start()
    else this.rtx.stop()
  }

  /** New notices from the renderer, as the app's own. */
  private announce(patch: Json) {
    if (!patch || typeof patch !== 'object' || Array.isArray(patch)) return
    for (const n of Object.values(patch)) {
      if (!n || typeof n !== 'object' || Array.isArray(n)) continue
      const level = n.level === 'error' ? 'error' : n.level === 'info' ? 'info' : 'warn'
      app.notify(String(n.text ?? ''), level)
    }
  }
}

export const native = new NativeClient()
