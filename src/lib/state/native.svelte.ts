// The native scene: the renderer process owns the scene's props (it loads, poses and renders them) and
// this client is the UI's side of it. It starts the renderer through Tauri (src-tauri/src/native.rs),
// then talks to it directly over loopback HTTP (native/vk_gltf_renderer/src/fv_protocol.hpp):
//   - commands: POST /cmd {id, cmd, args} -> {ok, rev, result | error}
//   - state: GET /events, server-sent events of topic snapshots and JSON merge patches, kept here
//     in `topics` for the panels to read
//   - input: POST /input, the viewport's pointer and wheel events, sent once per animation frame
//   - frames: presented by the renderer into the window, under the page (Viewport.svelte, presenter.ts)
// Every request carries the session's token (?t=).

import { invoke } from '@tauri-apps/api/core'
import { SvelteMap } from 'svelte/reactivity'
import { app } from './app.svelte'
import { contentDirs } from '../actions'
import { backdropKitStatus, mountRoots, placesDir, planetFiles } from '../ipc'
import { fromTopic, lightingPatch } from '../native/lighting'
import { backdropBodies, backdropFromTopic, backdropLatitude, backdropPatch, backdropPlaces, backdropStanding, type BackdropState } from '../native/backdrop'
import { latitudeNow, setLatitude, setSkyBodies, skyBodiesNow } from '../sunPath'
import { Coalesced } from '../native/coalesce'
import { hasSurfaces, isBody, isDaz, propsOf, PROTOCOL, selectionOf, topicStream, type PropInfo, type TopicEvent } from '../native/props'
import { readout } from '../native/pixelReadout.svelte'
import { disturbsOpen, structuralCommand } from '../sequence'
import { RtxQuality, type RtxPhase } from '../native/rtx'
import { BackgroundIdler } from '../native/background'
import { watchShaderWork, type ShaderWork } from '../native/shaderWork'
import { editsScene, eventEditsScene } from '../native/edits'
import { withGesture } from '../native/gesture'
import { gizmoView, type ImageLook } from '../options'

/** The topics of what a body wears and what moves by itself: of the body the panels are for, not the figure. */
const BODY_TOPICS: readonly string[] = ['wardrobe/', 'dforce/', 'contact/', 'rain/', 'physics/', 'secondary/', 'soft/']

interface NativeStatus {
  exe: string | null
  running: boolean
  base: string | null
  token: string | null
  texServer: string | null
  log: string | null
  stopReason: string | null
}

type Json = null | boolean | number | string | Json[] | { [key: string]: Json }

/** Commands that don't change the image, so they don't wake RTX from refining (params.set: RTX's own). */
const READS = new Set(['camera.get', 'params.get', 'params.set', 'planet.map', 'render.status', 'render.budget', 'render.hold', 'render.save', 'render.whiteBalance', 'scene.state'])
/**
 * Commands that only read, sent at once. The renderer serves requests on a thread pool, so the
 * others go one after another: a later edit (a slider's newer value, the refine switch) must not
 * land before an earlier one.
 */
const UNORDERED = new Set(['camera.get', 'params.get', 'planet.map', 'render.status', 'render.budget', 'scene.state'])


class NativeClient {
  /** `http://127.0.0.1:<port>` of the running renderer, or null before it started. */
  base = $state<string | null>(null)
  token = $state<string | null>(null)
  starting = $state(false)
  error = $state<string | null>(null)
  /** The planets an author made, which the World tab offers beside a seed's own (ipc's planetFiles; none: nothing to offer). */
  planets = $state<{ id: string; name: string }[]>([])
  /** The renderer runs but has not answered a command for half a minute: the viewport offers Restart. */
  hung = $state(false)
  /** What the renderer is building, from `/stats` (shaderWork.ts). */
  shaderWork = $state<ShaderWork | null>(null)
  private stopShaderWatch: (() => void) | null = null
  private watchdog: ReturnType<typeof setInterval> | null = null
  private watchdogMisses = 0
  /**
   * Numbers the input batches (`seq` on each event), so the renderer can put two that crossed in order.
   * It drops a move numbered below the newest it has seen, and outlives a reloaded page: counting from
   * the time in milliseconds, at most one batch a frame, a new page starts above any earlier one's.
   */
  private inputSeq = Date.now()
  /**
   * Every topic's current state, by topic name ("scene", "pose/p:1", ...). Each topic is its own
   * signal and its value is kept as it came, not made deeply reactive: an event replaces a topic
   * whole, and the morph topic lists ~3500 dials that a proxy would track one field at a time.
   */
  readonly topics = new SvelteMap<string, Json>()
  /** RTX's view: moving, refining a still, done refining; null until the renderer draws. */
  rtxPhase = $state<RtxPhase | null>(null)
  /** A refining still's samples per pixel and its cap, for the viewport's badge; null until the renderer says. */
  rtxSamples = $state<{ done: number; max: number } | null>(null)
  /** While RTX prepares: the scene's textures still cooking, and the most there were, for the badge's bar. */
  rtxTextures = $state<{ left: number; total: number } | null>(null)
  /** The size last asked of the renderer's frame, in device pixels (asked before it runs too). */
  size = $state({ width: 0, height: 0 })
  /** The scene was edited since it was opened or saved (native/edits.ts says what an edit is). */
  edited = $state(false)
  /** Bumped by every edit, so a save can tell whether the scene changed while it was written. */
  editCount = 0
  /**
   * A scene file is opening (applyNativeScene): a prop or an item coming or going that isn't the
   * open's own (`opening` on its commands) is refused, as the open is marked saved when it ends.
   */
  openingScene = false
  /**
   * Called each time a renderer runs, its settings applied (`first`: as the app starts): offers back
   * the scene the last one kept for a crash (sceneGuard.ts).
   */
  onRecover: ((first: boolean) => void) | null = null
  // an image sequence's export is running: structural commands are refused (sequence.ts structuralCommand)
  sequenceExporting = false
  /**
   * An export renders at its own size: the viewport's resizes (a window resized or moved to another
   * screen meanwhile) wait, and once this is false again the viewport sends its size (Viewport.svelte).
   */
  sizeHeld = $state(false)
  /** A renderer ran in this session already. */
  private ranBefore = false
  /** Events up to then come from opening or saving the scene, not from the user: they are not edits. */
  private quietUntil = 0
  private texServer: string | null = null
  private events: EventSource | null = null
  private nextId = 1
  private input: unknown[] = []
  private inputScheduled = false
  /** Of the changes since the last `lighting.set`, one that changes the path trace: the set touches the RTX view (a grade alone leaves a still refining). */
  private lightingTouches = false
  /**
   * The gesture the Light tab's sets are a part of, one step of the renderer's history however long it
   * runs (protocol 86): play mode's clock moving the sky. None otherwise.
   */
  lightingGesture: { id: string; label: string } | null = null
  /**
   * The Light tab's changes on their way as `lighting.set`, and the World tab's as `backdrop.set`. While
   * one is queued or on its way its topic isn't copied back, so a slider doesn't jump back to a value
   * it just left.
   */
  private lightingOut = new Coalesced(
    async () => {
      const touch = this.lightingTouches
      this.lightingTouches = false
      try {
        const patch = lightingPatch(app.lighting, app.raster, app.settings.hdri, app.lens.fStop) as Record<string, unknown>
        await this.cmd('lighting.set', this.lightingGesture ? { ...patch, gesture: this.lightingGesture } : patch, { touch })
      } catch (e) {
        app.notify(`Lighting: ${(e as Error).message ?? e}`, 'warn')
      }
    },
    () => !!this.base,
    () => this.syncLighting(),
  )
  private backdropOut = new Coalesced(
    async () => {
      try {
        await this.cmd('backdrop.set', { ...backdropPatch(app.backdrop) })
      } catch (e) {
        app.notify(`Backdrop: ${(e as Error).message ?? e}`, 'warn')
      }
    },
    () => !!this.base,
    () => this.syncBackdrop(),
  )
  /** A start in progress, which a second start or a stop waits for. */
  private startJob: Promise<void> | null = null
  private fileBeforeStop: string | null = null
  /** Bumped by stop(): a start that was under way when it came drops what it gets. */
  private session = 0
  /** When the renderer last started, so a crash right after a start doesn't restart it in a loop. */
  private startedAt = 0
  /** The ordered commands, one after another. */
  private chain: Promise<unknown> = Promise.resolve()
  /** The renderer draws (its `render` topic came): RTX has its settings. */
  private drawing = false
  /** RTX quality: the Render tab's settings and the refine switch (native/rtx.ts). */
  readonly rtx = new RtxQuality({
    set: (values) => this.cmd('params.set', { values }),
    status: () => this.cmd<{ refining: boolean }>('render.status'),
    warn: (message) => app.notify(message, 'error', 15000),
    notice: (message) => app.notify(message, 'warn', 15000),
    phase: (p) => {
      // a new still counts from nothing; the moving view and RTX off have no count
      if (p !== 'done') this.rtxSamples = null
      if (p !== 'preparing') this.rtxTextures = null
      this.rtxPhase = p
    },
    progress: (done, max) => (this.rtxSamples = { done, max }),
    cooking: (left) => (this.rtxTextures = { left, total: Math.max(left, this.rtxTextures?.total ?? 0) }),
    rtx: () => this.drawing,
    // a clip playing, or a ragdoll, the chest's soft bones or the soft flesh still moving (protocols 21, 24, 27)
    playing: () =>
      !!(this.topics.get('animation') as { playing?: boolean } | undefined)?.playing ||
      this.props.some(
        (p) =>
          isBody(p) &&
          ['physics/', 'secondary/', 'soft/'].some((t) => !!(this.topics.get(t + p.id) as { awake?: boolean } | undefined)?.awake),
      ),
    settings: () => app.settings,
  })

  /** The renderer idles while the window is in the background (Preferences › Idle in the background; native/background.ts). */
  readonly background = new BackgroundIdler({
    set: (on) => this.cmd('params.set', { values: { streamBackground: on } }),
    mode: () => app.settings.idleInBackground,
    ready: () => this.drawing,
  })

  /** The protocol the running renderer speaks (its `session` topic), or null until it has said. */
  get protocol(): number | null {
    const s = this.topics.get('session') as { protocol?: number } | undefined
    return typeof s?.protocol === 'number' ? s.protocol : null
  }

  /** The renderer is older than this app: it was not rebuilt, so its topics have another shape. */
  get rendererOutdated(): boolean {
    return this.protocol !== null && this.protocol < PROTOCOL
  }

  /** What this renderer build can do beyond the protocol (its `session` topic): `dforceGpu`, the GPU cloth solver. */
  get features(): { dforceGpu?: boolean } {
    const s = this.topics.get('session') as { features?: { dforceGpu?: boolean } } | undefined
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

  /** What the scene holds now is in no file: it opened with problems, or an undo crossed an Open. */
  markUnsaved() {
    this.edited = true
  }

  /** The scene's file as the renderer stopped, for a recovery to give back. */
  takeFileBeforeStop(): string | null {
    const file = this.fileBeforeStop
    this.fileBeforeStop = null
    return file
  }

  private noteEdit() {
    this.edited = true
    this.editCount++
  }

  /** The scene's props, in scene order: built once per change of the scene topic, not on every read. */
  readonly props: PropInfo[] = $derived(propsOf(this.topics.get('scene')))
  #byId = $derived(new Map(this.props.map((p) => [p.id, p])))

  prop(id: string | null | undefined): PropInfo | null {
    return id ? (this.#byId.get(id) ?? null) : null
  }

  /** The label of a job the renderer is running (a load, a wear, a duplicate), or null. */
  get runningJob(): string | null {
    const jobs = this.topics.get('jobs') as Record<string, { label?: string; state?: string }> | undefined
    for (const j of Object.values(jobs ?? {})) if (j?.state === 'running') return j.label ?? 'Working'
    return null
  }

  /** The prop the selection is in ("p:3"), or null: of several selected, the primary (the gizmo's, the panels'). */
  get selectedProp(): string | null {
    return (this.topics.get('selection') as { prop?: string | null } | undefined)?.prop ?? null
  }

  /** Every prop selected, the primary first. */
  get selectedProps(): string[] {
    return selectionOf(this.topics.get('selection')).props.filter((id) => this.#byId.has(id))
  }

  /** What the per-prop panels (materials, nodes, export) show: the selected DAZ object or model, else the only one there is. */
  get activeProp(): PropInfo | null {
    const selected = this.prop(this.selectedProp)
    if (hasSurfaces(selected?.kind)) return selected
    // a camera or a light selected, or nothing: the panels stay on what they were on
    const last = this.prop(this.lastSurfaced)
    if (hasSurfaces(last?.kind)) return last
    const withSurfaces = this.props.filter((p) => hasSurfaces(p.kind))
    return withSurfaces.length === 1 ? withSurfaces[0] : null
  }

  /**
   * The DAZ object the figure panels (morphs, pose, animation) are for: the selected prop when it is
   * one (a rigged chair poses too), else the one last selected (so selecting a light keeps the Pose
   * tab), else the only body, else the only DAZ object.
   */
  get figure(): string | null {
    const selected = this.prop(this.selectedProp)
    if (isDaz(selected?.kind)) return selected!.id
    const last = this.prop(this.lastFigure)
    if (isDaz(last?.kind)) return last!.id
    const bodies = this.props.filter((p) => isBody(p))
    if (bodies.length === 1) return bodies[0].id
    const daz = this.props.filter((p) => isDaz(p.kind))
    return daz.length === 1 ? daz[0].id : null
  }

  /**
   * The body (a character or a creature) what is worn and what moves by itself are for (the Wardrobe
   * and Physics tabs, clothing from the library): the selected prop when it is one, else the one last
   * selected, else the only one.
   */
  get body(): string | null {
    const selected = this.prop(this.selectedProp)
    if (isBody(selected)) return selected!.id
    const last = this.prop(this.lastBody)
    if (isBody(last)) return last!.id
    const bodies = this.props.filter((p) => isBody(p))
    return bodies.length === 1 ? bodies[0].id : null
  }

  /** The DAZ object, the body, and the DAZ object or model last selected: what the panels go on editing. */
  private lastFigure = $state<string | null>(null)
  private lastBody = $state<string | null>(null)
  private lastSurfaced = $state<string | null>(null)

  /** A new selection: a DAZ object, a body or a model becomes what its panels edit until another is selected. */
  private selectionChanged() {
    const p = this.prop(this.selectedProp)
    if (isDaz(p?.kind)) this.lastFigure = p!.id
    if (isBody(p)) this.lastBody = p!.id
    if (hasSurfaces(p?.kind)) this.lastSurfaced = p!.id
  }

  /** A topic of a prop ("pose/p:3"): of `id`, else of the body (what it wears and what moves by itself) or the figure the panels are for. */
  propTopic<T>(prefix: 'pose/' | 'morphs/' | 'wardrobe/' | 'dforce/' | 'contact/' | 'rain/' | 'physics/' | 'secondary/' | 'soft/' | 'materials/' | 'nodes/', id?: string | null): T | null {
    const of = id === undefined ? (BODY_TOPICS.includes(prefix) ? this.body : this.figure) : id
    return of ? ((this.topics.get(prefix + of) as T | undefined) ?? null) : null
  }

  /** What Isolate shows (view.set's solo), empty when everything shows. */
  get solo(): string[] {
    return ((this.topics.get('scene') as { solo?: string[] } | undefined)?.solo ?? []).filter((id) => this.#byId.has(id))
  }

  /** The camera prop the viewport looks through, or null for the free view. */
  get viewCamera(): string | null {
    return (this.topics.get('scene') as { view?: string | null } | undefined)?.view ?? null
  }

  /** The figure the panels are for can be posed: its pose topic lists bones. */
  get posable(): boolean {
    return Object.keys(this.propTopic<{ bones?: object }>('pose/')?.bones ?? {}).length > 0
  }

  /** Some DAZ object in the scene can be posed: the Pose tab is there, and picks which one when none is selected. */
  get anyPosable(): boolean {
    return this.props.some((p) => isDaz(p.kind) && Object.keys(this.propTopic<{ bones?: object }>('pose/', p.id)?.bones ?? {}).length > 0)
  }

  /** The backdrop as the renderer has it: whether it stands, and how many plants it placed. */
  get backdrop(): { state: BackdropState; plants: number } {
    return backdropStanding(this.topics.get('backdrop'))
  }

  /** What people left on the planet that stands: how many places, and where the nearest is. */
  get places(): ReturnType<typeof backdropPlaces> {
    return backdropPlaces(this.topics.get('backdrop'))
  }

  /** An environment image is decoding in the renderer. */
  get envLoading(): boolean {
    const l = this.topics.get('lighting') as { env?: { loading?: boolean } } | undefined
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
      // the app's lighting and backdrop go over the renderer's, not the other way round
      this.lightingOut.hold()
      this.backdropOut.hold()
      this.follow()
      this.startWatchdog()
      // resized while it started
      if (this.size.width !== start.width || this.size.height !== start.height) void this.resize(this.size.width, this.size.height).catch((e) => console.warn('[native]', e))
      // a setting the renderer refuses is said and the rest still goes: skipping onRecover would leave
      // this renderer without a crash copy for its whole run
      await this.applySettings().catch((e) => app.notify(`Renderer settings: ${(e as Error).message ?? e}`, 'error'))
      await this.restoreView().catch((e) => console.warn('[native]', e))
      // stopped meanwhile (Restart, Clear shader cache): the next renderer offers the recovery, not this one
      if (session !== this.session) return
      // the app's lighting going over the renderer's defaults is where the history starts, not a step of it
      await this.cmd('history.clear').catch((e) => console.warn('[native]', e))
      this.onRecover?.(!this.ranBefore)
      this.ranBefore = true
    } catch (e) {
      // stopped while it started: that is what the stop asked for, not an error
      if (session !== this.session) return
      this.error = String(e)
      app.notify(`Renderer: ${e}`, 'error')
      // running but not set up: the app's lighting and backdrop still go over the renderer's before any comes back
      if (this.base) {
        this.lightingTouches = true
        for (const out of [this.lightingOut, this.backdropOut]) {
          out.hold()
          void out.flush()
        }
      } else {
        this.lightingOut.drop()
        this.backdropOut.drop()
      }
    } finally {
      this.starting = false
    }
  }

  async stop() {
    // the scene goes with the process (once a renderer runs again, its kept copy is offered): what
    // comes next is not that file's scene, and Ctrl+Shift+S must not write over it
    this.fileBeforeStop = this.props.length ? app.scenePath : null
    if (this.props.length) app.scenePath = null
    this.stopWatchdog()
    this.session++
    // a start still waiting for its process ends once that is stopped (native.rs), not after its two
    // minutes: a renderer stuck starting is what Restart is for
    if (this.startJob) {
      await invoke('native_stop').catch(() => {})
      await this.startJob.catch(() => {})
    }
    this.rtx.stop()
    this.drawing = false
    this.events?.close()
    this.events = null
    this.base = this.token = null
    this.topics.clear()
    this.lastFigure = this.lastSurfaced = null
    this.checkJobs()
    this.lightingOut.drop()
    this.backdropOut.drop()
    await invoke('native_stop').catch(() => {})
  }

  /**
   * The content folders, texture server and quality settings the renderer loads with; `contentChanged`:
   * what it has read of them is out of date (an install), which leaves the picture as it is, so an RTX
   * still keeps refining.
   */
  async applySettings(changes: { contentChanged?: boolean; backdropKitChanged?: boolean } = {}) {
    const dirs = await contentDirs()
    const rootId = dirs.length ? await mountRoots(dirs) : ''
    // where the backdrop's plants are, or will be once they are downloaded (native/backdropKit.svelte.ts)
    const kit = (await backdropKitStatus().catch(() => null))?.dir
    // and the catalogue a planet settles itself from, where there is one
    const places = await placesDir().catch(() => null)
    // and the planets an author made
    const planets = await planetFiles().catch(() => null)
    this.planets = planets?.planets ?? []
    await this.cmd(
      'settings.apply',
      {
        ...changes,
        ...(kit ? { backdropKit: kit } : {}),
        ...(places ? { placesDir: places } : {}),
        ...(planets ? { planetsDir: planets.dir } : {}),
        libraryRoots: dirs,
        rootId,
        texServer: this.texServer ?? '',
        maxTextureSize: app.settings.maxTextureSize,
        originalTextures: app.settings.originalTextures,
        subdivision: app.subdivision,
      },
      { touch: !changes.contentChanged },
    )
  }

  /**
   * The scene on screen is no file's (New scene; an undo or redo over an Open): its figures go back
   * to the Render tab's Subdivision, and a save writes that level, not the file's.
   */
  async dropSceneSubdivision() {
    if (app.sceneSubdivision === null) return
    app.sceneSubdivision = null
    await this.applySettings().catch((e) => app.notify(`Render settings: ${(e as Error).message ?? e}`, 'error'))
  }

  /** The app's view, the free view's lens, its lighting and its backdrop, to a renderer just started. */
  private async restoreView() {
    const v = app.settings.view
    const c = app.settings.camera
    // a renderer just started reads no pixel: the readout's card waits for the next click
    readout.point = null
    await this.cmd('view.set', { display: v.display, grid: v.grid, helpers: v.helpers, hover: true, select: !readout.on, selectCtrl: !readout.on, transform: app.transformMode, ...gizmoView(v) })
    // the free view's lens: through a camera, camera.set would give it to the camera
    if (!this.viewCamera)
      await this.cmd('camera.set', { focalLength: c.focalLength, dof: c.dof, fStop: c.fStop, focusMode: c.focusMode, focusDistance: c.focusDistance, blades: c.blades, bladeRotation: c.bladeRotation, flash: c.flash })
    this.lightingTouches = true
    this.lightingOut.hold()
    await this.lightingOut.flush()
    this.backdropOut.hold()
    await this.backdropOut.flush()
  }

  /**
   * Sends the Light tab's state (and the ground and tone options); changes within a frame go as one
   * patch. `touch: false` for a change only the tone mapper takes (a grade), which leaves a still refining.
   */
  sendLighting(opts?: { touch?: boolean }) {
    if (!this.base) return
    if (opts?.touch !== false) this.lightingTouches = true
    this.lightingOut.request()
  }

  /** Resolves once the Light tab's changes so far have gone to the renderer. */
  lightingSent() {
    return this.lightingOut.sent()
  }

  /** Sends the World tab's state, the backdrop; changes within a frame go as one patch. */
  sendBackdrop() {
    this.backdropOut.request()
  }

  /** Resolves once the World tab's changes so far have gone to the renderer. */
  backdropSent() {
    return this.backdropOut.sent()
  }

  /**
   * Shows a look in place of the one on, at `strength`, while the pointer is on its chip (`null`, none);
   * no look ends it. Not a step of the history, and a still keeps refining under it. Any lighting change
   * the panels send ends it too.
   */
  previewLook(look?: { look: ImageLook | null; strength: number }) {
    if (!this.base) return
    void this.cmd('lighting.preview', look ? { look: look.look, strength: look.strength } : {}, { touch: false }).catch((e) => console.warn('[look]', e))
  }

  /** The renderer's lighting into the panels: what presets, clamping and failed loads changed. */
  private syncLighting() {
    if (this.lightingOut.sending) return
    const values = fromTopic(this.topics.get('lighting'), app)
    if (values) app.syncLighting(values)
  }

  /** The renderer's backdrop into the World tab: what an undo and clamping changed. */
  private syncBackdrop() {
    // the clock's place is a planet's while one stands: the night sky turns by it, so the lighting goes again
    // and its bodies light it, which the exposure meters
    const was = latitudeNow()
    const bodiesWere = JSON.stringify(skyBodiesNow())
    setLatitude(backdropLatitude(this.topics.get('backdrop')))
    setSkyBodies(backdropBodies(this.topics.get('backdrop')))
    if (latitudeNow() !== was || JSON.stringify(skyBodiesNow()) !== bodiesWere) this.sendLighting({ touch: false })
    if (this.backdropOut.sending) return
    const values = backdropFromTopic(this.topics.get('backdrop'))
    if (values) app.syncBackdrop(values)
  }

  /** The Render tab's skin model, and whether Thin Walled off glass refracts as a solid. */
  async setSkin() {
    await this.cmd('render.mode', { mode: 'rtx', skin: app.settings.rtxSkinMode, solidGlass: app.settings.rtxSolidGlass })
  }

  /**
   * Runs a command; throws with the renderer's message when it fails.
   * `touch: false` leaves a settled RTX view refining. Use it for a command that does not change
   * the picture, such as which thing a click selects.
   */
  async cmd<T = Json>(name: string, args: Record<string, unknown> = {}, opts?: { touch?: boolean; opening?: boolean }): Promise<T> {
    if (!this.base) throw new Error('The renderer is not running')
    // a slider's drag is one step of the renderer's history
    args = withGesture(name, args)
    // an image sequence shows the scene it started with (D19)
    if (this.sequenceExporting && structuralCommand(name, args)) throw new Error('Not while an image sequence exports')
    if (this.openingScene && !opts?.opening && disturbsOpen(name, args)) throw new Error('Not while a scene opens: try again once it has')
    if (opts?.touch !== false && !READS.has(name)) this.rtx.touch()
    if (editsScene(name)) this.noteEdit()
    if (UNORDERED.has(name)) return this.send<T>(name, args)
    const next = this.chain.then(() => this.send<T>(name, args))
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
        const job = (this.topics.get('jobs') as Record<string, { state?: string; error?: string }> | undefined)?.[key]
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
    // only a drag (a move with a button down; a resting pointer's place goes as `hover`), the wheel,
    // flying, play mode or a double-click (it turns the view) changes the image; a click selects, which must not
    // throw a converged still away, and neither must a hover
    if (event.t === 'move' || event.t === 'wheel' || event.t === 'fly' || event.t === 'play' || event.t === 'dblclick') this.rtx.touch()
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
   * ten seconds to answer. Three misses in a row (a load and a dForce settle hold that thread for
   * seconds, none for half a minute) mark the renderer hung and offer Restart, unless `/stats`, which
   * the stream's own thread answers, says a pipeline is compiling: a cold one can take minutes.
   * Nothing restarts on its own. A process that died is the event stream's to report.
   */
  private startWatchdog() {
    this.stopWatchdog()
    this.watchdogMisses = 0
    this.watchdog = setInterval(() => void this.checkResponsive(), 10_000)
    this.stopShaderWatch?.()
    this.stopShaderWatch = watchShaderWork(
      () => fetch(this.url('/stats'), { signal: AbortSignal.timeout(2_000) }).then((r) => r.json()),
      (work) => (this.shaderWork = work),
    )
  }

  private stopWatchdog() {
    if (this.watchdog) clearInterval(this.watchdog)
    this.watchdog = null
    this.stopShaderWatch?.()
    this.stopShaderWatch = null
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
    const stats = await fetch(this.url('/stats'), { signal: AbortSignal.timeout(5_000) })
      .then((r) => r.json() as Promise<{ buildingPipeline?: boolean; validated?: boolean }>)
      .catch(() => null)
    // a pipeline build holds the renderer's thread for as long as it takes; a validated run (FV_VVL
    // in the environment) takes tens of seconds a frame and minutes a pipeline: neither is a hang
    if (stats?.buildingPipeline || stats?.validated) return
    const s = await invoke<NativeStatus>('native_status').catch(() => null)
    if (!s?.running) return
    this.hung = true
    this.error = 'The renderer is not answering. Restart it to go on; the scene it kept is offered back.'
    app.notify(this.error, 'error', 12000)
  }

  private follow() {
    this.events?.close()
    const es = new EventSource(this.url('/events'))
    // the browser reconnects on its own after a transport error, and the renderer then sends every
    // live topic's snapshot again: what it dropped meanwhile must not linger
    const stream = topicStream(this.topics)
    es.onopen = () => stream.open()
    es.onmessage = (m) => {
      const e = JSON.parse(m.data) as TopicEvent
      stream.apply(e)
      if (e.kind === 'reset' || e.kind === 'synced') return
      if (eventEditsScene(e) && Date.now() > this.quietUntil) this.noteEdit()
      if (e.topic === 'notices' && e.kind === 'patch') this.announce(e.data)
      else if (e.topic === 'lighting') this.syncLighting()
      else if (e.topic === 'backdrop') this.syncBackdrop()
      else if (e.topic === 'render') this.startDrawing()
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
    await this.stop()
    // the restart below sets this log aside as native.prev.log (native.rs) before its own takes the name
    const log = s?.log && !quick ? s.log.replace(/native\.log$/, 'native.prev.log') : s?.log
    this.error = s?.stopReason
      ? `The renderer stopped: ${s.stopReason}. Fewer items, a lower Subdivision or a lower Max texture size will help.`
      : `The renderer stopped unexpectedly${log ? ` (its log: ${log})` : ''}.`
    app.notify(this.error, 'error', 12000)
    // once, not in a loop: a renderer that dies right after starting is reported instead
    if (!quick) void this.start(width, height)
  }

  /** The renderer draws (it publishes `render` once attached): RTX gets the Render tab's settings, once per start. */
  private startDrawing() {
    if (this.drawing) return
    this.drawing = true
    void this.rtx.start()
    // it starts in the foreground: told where the window stands, and listened to from now on
    this.background.attach()
    this.background.started()
    // the skin model too: a scene file sends it again, but a start without one would keep the renderer's
    void this.setSkin().catch((e) => console.warn('[native] skin', e))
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
