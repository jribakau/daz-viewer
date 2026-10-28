// The native scene: the renderer process owns the scene's props (it loads, poses and renders them) and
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
import { applyEvent, propsOf, PROTOCOL, type PropInfo, type TopicEvent } from '../native/props'
import { structuralCommand } from '../sequence'
import { RtxQuality, type RtxPhase } from '../native/rtx'
import { editsScene, eventEditsScene } from '../native/edits'
import { withGesture } from '../native/gesture'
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
const READS = new Set(['camera.get', 'params.get', 'params.set', 'render.status', 'render.budget', 'scene.state'])
/**
 * Commands that only read, sent at once. The renderer serves requests on a thread pool, so the
 * others go one after another: a later edit (a slider's newer value, the refine switch) must not
 * land before an earlier one.
 */
const UNORDERED = new Set(['camera.get', 'params.get', 'render.status', 'render.budget', 'scene.state'])


class NativeClient {
  /** `http://127.0.0.1:<port>` of the running renderer, or null before it started. */
  base = $state<string | null>(null)
  token = $state<string | null>(null)
  starting = $state(false)
  error = $state<string | null>(null)
  /** The renderer runs but has not answered a command for half a minute: the viewport offers Restart. */
  hung = $state(false)
  private watchdog: ReturnType<typeof setInterval> | null = null
  private watchdogMisses = 0
  /** Numbers the input batches (`seq` on each event), so the renderer can put two that crossed in order. */
  private inputSeq = 0
  /** Every topic's current state, by topic name ("scene", "pose/p:1", ...). */
  topics = $state<Record<string, Json>>({})
  /** RTX's view: moving, refining a still, done refining; null in Real-time. */
  rtxPhase = $state<RtxPhase | null>(null)
  /** The size last asked of the renderer's frame, in device pixels (asked before it runs too). */
  size = $state({ width: 0, height: 0 })
  /** The scene was edited since it was opened or saved (native/edits.ts says what an edit is). */
  edited = $state(false)
  /** Bumped by every edit, so an autosave can tell whether there is anything new to keep. */
  editCount = 0
  /**
   * Called once the renderer is back after a crash took a scene with it, to offer it back. Undo
   * waits until it calls `endRecovery`.
   */
  onRecover: (() => void) | null = null
  /**
   * Undo's look at an ordered command just before it goes (undo/history.svelte.ts): it notes what
   * the command will replace, and returns what to do with the answer. Not called for `record: false`.
   */
  beforeEdit: ((name: string, args: Record<string, unknown>) => Promise<((result: unknown) => void) | void>) | null = null
  /** Commands are not recorded for undo while false: a scene file is opening. */
  history = true
  // an image sequence's export is running: structural commands are refused (sequence.ts structuralCommand)
  sequenceExporting = false
  /** The history no longer fits the scene (the renderer stopped, a scene file opened). */
  onHistoryReset: (() => void) | null = null
  /** The scene's props came back with new ids (a recovered copy): old id -> new id. */
  onHistoryRemap: ((ids: Map<string, string>) => void) | null = null
  /** The renderer stopped with props in the scene; the next start offers them back. */
  private lostScene = false
  /**
   * A crash took the scene and it is not back yet (the renderer starting again, the question open,
   * the copy opening): undo waits (undo/history), and edits meanwhile are not recorded.
   */
  get sceneLost(): boolean {
    return this.lostScene
  }

  /**
   * The crash's recovery is over: the copy opened (`kept`), the history carrying on in it, or not
   * (declined, nothing autosaved, the copy failed to open), and the history goes.
   */
  endRecovery(kept: boolean) {
    this.lostScene = false
    if (!kept) this.onHistoryReset?.()
  }
  /** Events up to then come from opening or saving the scene, not from the user: they are not edits. */
  private quietUntil = 0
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
    status: () => this.cmd<{ refining: boolean }>('render.status'),
    warn: (message) => app.notify(message, 'error', 15000),
    phase: (p) => (this.rtxPhase = p),
    rtx: () => this.mode === 'rtx',
    playing: () => !!(this.topics.animation as { playing?: boolean } | undefined)?.playing,
    settings: () => app.settings,
  })

  /** The protocol the running renderer speaks (its `session` topic), or null until it has said. */
  get protocol(): number | null {
    const s = this.topics.session as { protocol?: number } | undefined
    return typeof s?.protocol === 'number' ? s.protocol : null
  }

  /** The renderer is older than this app: it was not rebuilt, so its topics have another shape. */
  get rendererOutdated(): boolean {
    return this.protocol !== null && this.protocol < PROTOCOL
  }

  /** What this renderer build can do beyond the protocol (its `session` topic): `dforceGpu`, the GPU cloth solver. */
  get features(): { dforceGpu?: boolean } {
    const s = this.topics.session as { features?: { dforceGpu?: boolean } } | undefined
    return s?.features ?? {}
  }

  /** There is something in the scene that was not saved. */
  get unsaved(): boolean {
    return this.edited && this.props.length > 0
  }

  /**
   * The scene was just saved or opened: what it holds is in a file. `quiet` after opening one: the
   * restore's last patches can arrive just after the load finishes, and are not edits.
   */
  markSaved(opts: { quiet?: boolean } = {}) {
    this.edited = false
    if (opts.quiet) this.quietUntil = Date.now() + 1500
  }

  private noteEdit() {
    this.edited = true
    this.editCount++
  }

  /** The scene's props, in scene order: built once per change of the scene topic, not on every read. */
  readonly props: PropInfo[] = $derived(propsOf(this.topics.scene))
  #byId = $derived(new Map(this.props.map((p) => [p.id, p])))

  prop(id: string | null | undefined): PropInfo | null {
    return id ? (this.#byId.get(id) ?? null) : null
  }

  /** The label of a job the renderer is running (a load, a wear, a duplicate), or null. */
  get runningJob(): string | null {
    const jobs = this.topics.jobs as Record<string, { label?: string; state?: string }> | undefined
    for (const j of Object.values(jobs ?? {})) if (j?.state === 'running') return j.label ?? 'Working'
    return null
  }

  /** The prop the selection is in ("p:3"), or null. */
  get selectedProp(): string | null {
    return (this.topics.selection as { prop?: string | null } | undefined)?.prop ?? null
  }

  /** What the per-prop panels (materials, nodes, export) show: the selected figure or model, else the only one there is. */
  get activeProp(): PropInfo | null {
    const selected = this.prop(this.selectedProp)
    if (selected?.kind === 'figure' || selected?.kind === 'model') return selected
    // a camera or a light selected, or nothing: the panels stay on the figure or model they were on
    const last = this.prop(this.lastSurfaced)
    if (last?.kind === 'figure' || last?.kind === 'model') return last
    const withSurfaces = this.props.filter((p) => p.kind === 'figure' || p.kind === 'model')
    return withSurfaces.length === 1 ? withSurfaces[0] : null
  }

  /**
   * The figure the figure panels (morphs, pose, wardrobe) are for: the selected prop when it is one,
   * else the figure last selected (so selecting a light keeps the Pose tab), else the only figure.
   */
  get figure(): string | null {
    const selected = this.prop(this.selectedProp)
    if (selected?.kind === 'figure') return selected.id
    const last = this.prop(this.lastFigure)
    if (last?.kind === 'figure') return last.id
    const figures = this.props.filter((p) => p.kind === 'figure')
    return figures.length === 1 ? figures[0].id : null
  }

  /** The figure, and the figure or model, last selected: what the panels go on editing. */
  private lastFigure = $state<string | null>(null)
  private lastSurfaced = $state<string | null>(null)

  /** A new selection: a figure or a model becomes what the panels edit until another is selected. */
  private selectionChanged() {
    const p = this.prop(this.selectedProp)
    if (p?.kind === 'figure') this.lastFigure = p.id
    if (p?.kind === 'figure' || p?.kind === 'model') this.lastSurfaced = p.id
  }

  /** A topic of a prop ("pose/p:3"): of `id`, or of the figure the panels are for. */
  propTopic<T>(prefix: 'pose/' | 'morphs/' | 'wardrobe/' | 'dforce/' | 'materials/' | 'nodes/', id: string | null = this.figure): T | null {
    return id ? ((this.topics[prefix + id] as T | undefined) ?? null) : null
  }

  /** The camera prop the viewport looks through, or null for the free view. */
  get viewCamera(): string | null {
    return (this.topics.scene as { view?: string | null } | undefined)?.view ?? null
  }

  /** The figure the panels are for can be posed: its pose topic lists bones. */
  get posable(): boolean {
    return Object.keys(this.propTopic<{ bones?: object }>('pose/')?.bones ?? {}).length > 0
  }

  /** Some figure in the scene can be posed: the Pose tab is there, and picks which one when none is selected. */
  get anyPosable(): boolean {
    return this.props.some((p) => p.kind === 'figure' && Object.keys(this.propTopic<{ bones?: object }>('pose/', p.id)?.bones ?? {}).length > 0)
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
      this.startWatchdog()
      // resized while it started
      if (this.size.width !== start.width || this.size.height !== start.height) void this.resize(this.size.width, this.size.height).catch((e) => console.warn('[native]', e))
      await this.applySettings()
      // the app's lighting going over the renderer's defaults is where the history starts, not a step of it
      await this.cmd('history.clear').catch((e) => console.warn('[native]', e))
      if (this.lostScene) {
        if (this.onRecover) this.onRecover()
        else this.endRecovery(false)
      }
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
    this.stopWatchdog()
    this.session++
    await this.startJob?.catch(() => {})
    this.rtx.stop()
    this.mode = 'raster'
    this.events?.close()
    this.events = null
    this.base = this.token = null
    this.topics = {}
    // a renderer started again numbers its props afresh. After a crash that took the scene the
    // history waits: the autosaved copy, if it is opened, maps its props to their new ids
    this.lastFigure = this.lastSurfaced = null
    if (!this.lostScene) this.onHistoryReset?.()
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
      originalTextures: app.settings.originalTextures,
      subdivision: app.settings.subdivision,
      figureGpuRefine: app.settings.figureGpuRefine,
      figureDazSkinning: app.settings.figureDazSkinning,
      figureDazOrder: app.settings.figureDazOrder,
    })
    const v = app.settings.view
    const c = app.settings.camera
    await this.cmd('view.set', { display: v.display, grid: v.grid, helpers: v.helpers, transform: app.transformMode })
    // the free view's lens: through a camera, camera.set would give it to the camera
    if (!this.viewCamera)
      await this.cmd('camera.set', { focalLength: c.focalLength, dof: c.dof, fStop: c.fStop, focusMode: c.focusMode, focusDistance: c.focusDistance, blades: c.blades, bladeRotation: c.bladeRotation })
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

  /** Resolves once the Light tab's changes so far have gone to the renderer. */
  async lightingSent() {
    while (this.lightingSending && this.base) await (this.flushing ?? new Promise((r) => requestAnimationFrame(() => r(undefined))))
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
   * the picture, such as which thing a click selects. `record: false` keeps it out of the undo
   * history (undo's own commands, putting a prop back).
   */
  async cmd<T = Json>(name: string, args: Record<string, unknown> = {}, opts?: { touch?: boolean; record?: boolean }): Promise<T> {
    if (!this.base) throw new Error('The renderer is not running')
    // a slider's drag is one step of the renderer's history
    args = withGesture(name, args)
    // an image sequence shows the scene it started with (D19)
    if (this.sequenceExporting && structuralCommand(name, args)) throw new Error('Not while an image sequence exports')
    if (opts?.touch !== false && !READS.has(name)) this.rtx.touch()
    if (editsScene(name)) this.noteEdit()
    if (UNORDERED.has(name)) return this.send<T>(name, args)
    // while a crash's scene is being recovered an edit's ids are of a scene the copy replaces
    const hook = opts?.record === false || !this.history || this.lostScene ? null : this.beforeEdit
    // the look happens in turn, after the commands before this one: what it reads is what this replaces
    const next = this.chain.then(async () => {
      const after = hook ? await hook(name, args).catch((e) => console.warn('[undo]', e)) : undefined
      const result = await this.send<T>(name, args)
      if (after) after(result)
      return result
    })
    this.chain = next.catch(() => {})
    return next
  }

  private async send<T>(name: string, args: Record<string, unknown>): Promise<T> {
    if (!this.base) throw new Error('The renderer is not running')
    // text/plain posts without a CORS preflight
    const res = await fetch(this.url('/cmd'), { method: 'POST', headers: { 'Content-Type': 'text/plain' }, body: JSON.stringify({ id: this.nextId++, cmd: name, args }) })
    // a refused request (a wrong token, a body too large) answers text, not the command's JSON
    if (!res.ok) throw new Error(`${name}: the renderer answered ${res.status} ${await res.text().catch(() => '')}`.trim())
    const answer = (await res.json()) as { ok: boolean; result?: T; error?: string }
    if (!answer.ok) throw new Error(answer.error ?? `${name} failed`)
    return answer.result as T
  }

  /** Jobs being waited for, each checked again whenever the jobs topic changes or the renderer stops. */
  private jobWaiters = new Set<() => void>()

  private checkJobs() {
    for (const check of [...this.jobWaiters]) check()
  }

  /** Resolves with its end state when a job the renderer started (a load, a wear) is done; rejects when it failed. */
  waitJob(id: unknown, timeoutMs = 20 * 60_000): Promise<Record<string, Json>> {
    const key = String(id)
    return new Promise<Record<string, Json>>((resolve, reject) => {
      const settle = (finish: () => void) => {
        this.jobWaiters.delete(check)
        clearTimeout(timer)
        finish()
      }
      const check = () => {
        const job = (this.topics.jobs as Record<string, { state?: string; error?: string }> | undefined)?.[key]
        if (job?.state === 'done') settle(() => resolve({ ...(job as Record<string, Json>) }))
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
    // only a drag (a move with a button down; the viewport sends no others) or the wheel changes the
    // image; a click selects, which must not throw a converged still away
    if (event.t === 'move' || event.t === 'wheel') this.rtx.touch()
    this.input.push(event)
    if (this.inputScheduled) return
    this.inputScheduled = true
    requestAnimationFrame(() => {
      this.inputScheduled = false
      const batch = this.input
      this.input = []
      if (!batch.length) return
      const seq = ++this.inputSeq
      for (const e of batch) (e as Record<string, unknown>).seq = seq
      void fetch(this.url('/input'), { method: 'POST', headers: { 'Content-Type': 'text/plain' }, body: JSON.stringify(batch) }).catch(() => {})
    })
  }

  /**
   * The renderer's frame size, in device pixels. Resolves once the renderer has taken the request
   * (it applies it before its next frame; `render.status` says when the frame has the size), or
   * with the reason it refused it.
   */
  async resize(width: number, height: number): Promise<void> {
    this.size = { width: Math.round(width), height: Math.round(height) }
    if (!this.base) return
    const res = await fetch(this.url(`/size?w=${Math.max(16, Math.round(width))}&h=${Math.max(16, Math.round(height))}`)).catch(() => null)
    if (res && !res.ok) throw new Error(`size refused: ${await res.text().catch(() => res.statusText)}`)
  }

  /** Stops the renderer and starts it again at the viewport's size: the Restart button, for a hung one too. */
  async restart() {
    const { width, height } = this.size
    await this.stop()
    await this.start(width || 1280, height || 720)
  }

  /**
   * Every ten seconds a command is sent (`render.status`, answered on the application thread) with
   * ten seconds to answer. Three misses in a row (a load, a cold pipeline cache and a dForce settle
   * all hold that thread for seconds, none for half a minute) mark the renderer hung and offer
   * Restart; nothing restarts on its own. A process that died is the event stream's to report.
   */
  private startWatchdog() {
    this.stopWatchdog()
    this.watchdogMisses = 0
    this.watchdog = setInterval(() => void this.checkResponsive(), 10_000)
  }

  private stopWatchdog() {
    if (this.watchdog) clearInterval(this.watchdog)
    this.watchdog = null
    this.hung = false
  }

  private async checkResponsive() {
    if (!this.base) return
    const ctl = new AbortController()
    const timer = setTimeout(() => ctl.abort(), 10_000)
    const ok = await fetch(this.url('/cmd'), { method: 'POST', headers: { 'Content-Type': 'text/plain' }, body: JSON.stringify({ id: 0, cmd: 'render.status', args: {} }), signal: ctl.signal }).then(
      (r) => r.ok,
      () => false,
    )
    clearTimeout(timer)
    if (!this.base) return
    if (ok) {
      this.watchdogMisses = 0
      if (this.hung) {
        this.hung = false
        this.error = null
      }
      return
    }
    if (++this.watchdogMisses < 3 || this.hung) return
    const s = await invoke<NativeStatus>('native_status').catch(() => null)
    if (!s?.running) return
    this.hung = true
    this.error = 'The renderer is not answering. Restart it to go on; the scene is loaded again from the autosave.'
    app.notify(this.error, 'error', 12000)
  }

  private follow() {
    this.events?.close()
    const es = new EventSource(this.url('/events'))
    // the browser reconnects on its own after a transport error, and the renderer then sends every
    // live topic's snapshot again: what it dropped meanwhile must not linger
    let opened = false
    es.onopen = () => {
      if (opened) for (const key of Object.keys(this.topics)) delete this.topics[key]
      opened = true
    }
    es.onmessage = (m) => {
      const e = JSON.parse(m.data) as TopicEvent
      applyEvent(this.topics, e)
      if (eventEditsScene(e) && Date.now() > this.quietUntil) this.noteEdit()
      if (e.topic === 'notices' && e.kind === 'patch') this.announce(e.data)
      else if (e.topic === 'lighting') this.syncLighting()
      else if (e.topic === 'render') this.modeChanged()
      else if (e.topic === 'jobs') this.checkJobs()
      else if (e.topic === 'selection') this.selectionChanged()
      else if (e.topic === 'session' && this.rendererOutdated)
        app.notify(`The renderer is older than this app (protocol ${this.protocol}, the app needs ${PROTOCOL}): close the app and run pnpm renderer:build.`, 'error', 20000)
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
    // the scene went with the process: once a renderer runs again, the autosave is offered
    if (this.props.length) {
      this.lostScene = true
      // what comes next is not that file's scene: Ctrl+Shift+S must not write over it
      app.scenePath = null
    }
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
