// State and actions for the native RTX renderer (src-tauri/src/rtx.rs).
//
// The renderer runs headless as a render server. Its frames arrive as an MJPEG stream that
// RtxView shows in an <img> over the viewport; the viewport's own orbit controls keep working and
// every camera change is pushed to the renderer, so there is one camera and one set of controls.
// Exposure, tone mapping and environment edits are mirrored over MCP. Material, morph, visibility,
// transform, pose, animation, sun and floor edits are mirrored live by RtxSync (sync.ts); only a
// new model, new material objects or texture changes re-export the scene.
//
// Two render modes: while the camera or the scene changes, DLSS Ray Reconstruction rebuilds each
// frame from one sample per pixel (fast, but soft and blotchy). Once the view has been still for
// REFINE_DELAY_MS the renderer refines (rtxRefineMode): by default it switches to accumulating
// samples with the OptiX denoiser on top, like the web path tracer does with OIDN, and converges
// to a clean image; or it stays on DLSS with more samples per pixel. Any change switches back.

import { invoke } from '@tauri-apps/api/core'
import { app } from '../state/app.svelte'
import { inTauri, type Settings } from '../ipc'
import { exportScene, canExportPart, encodeHdr, cameraString, dofParameters, lookParameters, tmExposure, setSkinMode, type RtxIdentity } from './export'
import { RtxSync } from './sync'
import { setHeldElsewhere } from '../viewer/TextureStreamer'
import type { Viewer } from '../viewer/Viewer'
import type * as THREE from 'three/webgpu'

interface Status {
  exe: string | null
  running: boolean
  port: number | null
  streamPort: number | null
  log: string | null
}

export interface StreamStats {
  rendered: number
  encoded: number
  sent: number
  width: number
  height: number
  fps: number
  clients: number
}

/** Stillness before the renderer leaves DLSS and accumulates a converged image. */
const REFINE_DELAY_MS = 500

/**
 * Posts raw bytes for a live edit to the renderer's frame stream (/blob, blob_store.hpp); the id
 * an op then names. Null from a renderer without the route.
 */
async function uploadBlob(streamPort: number, bytes: Uint8Array): Promise<number | null> {
  const r = await fetch(`http://127.0.0.1:${streamPort}/blob`, { method: 'POST', body: bytes as Uint8Array<ArrayBuffer> })
  if (!r.ok) return null
  const { id } = (await r.json()) as { id?: number }
  return typeof id === 'number' ? id : null
}

/**
 * The renderer's firefly clamp scales a whole path down when its mean radiance, before exposure,
 * passes the threshold (its own default is the environment's luminance integral, which leaves the
 * sun out, so a sun catchlight in a cornea was cut to the brightness of the sky). Set from the
 * exposure instead: with ACES, AgX and filmic curves, linear values above about 16 after exposure
 * all come out white, so a clamp of 16 keeps every highlight that could be seen (sun catchlights,
 * lip speculars) and still removes the 100× outliers that Ray Reconstruction smears. The still
 * view uses the same value: looser (64) was tried, and the volume skin's bright paths around the
 * eyes then speckle the raw accumulation for hundreds of frames.
 */
const FIREFLY_CLAMP = 16

/**
 * The moving view: DLSS Ray Reconstruction from one sample per pixel (adaptive sampling only runs
 * while DLSS is off, so without `ptSamples` the moving view would keep the sample count the last
 * refine climbed to), skin as the thin preview, frames encoded for speed.
 */
function interactive(viewer: Viewer): Record<string, unknown> {
  return {
    dlssEnable: true,
    optixEnable: false,
    scatterAsThin: true,
    ptSamples: 1,
    ptFireflyClamp: FIREFLY_CLAMP / tmExposure(viewer),
    streamQuality: 92,
    streamFullChroma: false,
  }
}

/**
 * The still view. Accumulate: samples add up (adaptive sampling picks how many per frame) and OptiX
 * denoises every frame (a few ms each), so it is clean from the first; by the last frame
 * rtxDenoiseBlend of the raw accumulation is mixed back in, keeping the detail it has resolved.
 * DLSS: Ray Reconstruction keeps its history while the view is still, fed more samples per pixel.
 * Both leave the thin skin preview for the volume walk, and stream full-chroma frames at a higher
 * JPEG quality, since these are the frames that are looked at.
 */
function refining(viewer: Viewer): Record<string, unknown> {
  const s = app.settings
  const common = { scatterAsThin: false, ptFireflyClamp: FIREFLY_CLAMP / tmExposure(viewer), streamQuality: 95, streamFullChroma: true }
  if (s.rtxRefineMode === 'dlss') return { ...common, ptSamples: s.rtxStillSamples }
  return {
    ...common,
    dlssEnable: false,
    optixEnable: s.rtxDenoise,
    optixAutoDenoiseEnabled: true,
    optixAutoDenoiseInterval: 1,
    optixBlendMax: s.rtxDenoiseBlend,
    ptAdaptiveSampling: true,
  }
}

/** Quality settings from the Render tab, as renderer parameters. */
function qualityParameters(s: Settings): Record<string, unknown> {
  return {
    ptMaxDepth: s.rtxMaxBounces,
    ptMaxFrames: s.rtxMaxFrames,
    dlssInputSize: s.rtxDlssInput,
  }
}

/** Sent on its own: a renderer built before `dlssPreset` existed rejects a whole batch that contains it. */
function presetParameter(s: Settings): Record<string, unknown> {
  return { dlssPreset: s.rtxDlssPreset }
}

/**
 * Parameters a renderer built before them may not know. Sent on their own so an older build
 * rejecting one does not reject the batch they would travel with.
 */
const OPTIONAL_PARAMETERS: Record<string, unknown> = {
  // volume skin as a random walk with a diffuse exit: the walk gathers light where it leaves the
  // skin, not at interior points through the boundary (which over-counts and is grainy)
  ptVolumeDiffuseExit: true,
}

class RtxState {
  /** Path of the built renderer, or null when native/ hasn't been built. */
  exe = $state<string | null>(null)
  running = $state(false)
  busy = $state<string | null>(null)
  /** Pushes camera, exposure and environment edits to the renderer as they happen. */
  liveSync = $state(true)
  /** URL of the MJPEG stream while running. */
  streamUrl = $state<string | null>(null)
  stats = $state<StreamStats | null>(null)
  /** True while the renderer accumulates a still view instead of running DLSS. */
  refining = $state(false)
  /** Viewport size in CSS pixels, kept current by RtxView. */
  size: [number, number] = [1280, 720]

  /** Mirrors scene edits into the renderer between exports. */
  readonly sync = new RtxSync(
    async (tool, args) => {
      if (tool === 'vk_gltf_edit') await this.wake()
      return this.call(tool, args)
    },
    (reason) => {
      if (!this.reloadTimer) console.info(`[rtx] re-exporting: ${reason}`)
      this.scheduleReload()
    },
    (objects) => this.addObjects(objects),
  )

  private scratch: string | null = null
  /** What the renderer's scene holds, by viewer id: the last export's, grown by every add. */
  private identity: RtxIdentity | null = null
  /** GPU memory of the cached textures the renderer loaded, for the texture budget. */
  private textureBytes = 0
  /** Objects put on that wait to be merged into the renderer's scene (addObjects). */
  private addQueue: THREE.Object3D[] = []
  /** False once the renderer turned an add down for good (a build without vk_gltf_add_scene). */
  private canAdd = true
  private lookTimer: ReturnType<typeof setTimeout> | null = null
  private reloadTimer: ReturnType<typeof setTimeout> | null = null
  private reloadQueued = false
  private sizeTimer: ReturnType<typeof setTimeout> | null = null
  private statsTimer: ReturnType<typeof setInterval> | null = null
  private lastHdr: string | null = null
  private cameraInFlight = false
  private cameraDirty = false
  private unhookCamera: (() => void) | null = null
  private sentSize: [number, number] = [0, 0]
  private refineTimer: ReturnType<typeof setTimeout> | null = null
  private settingsPatch: Partial<Settings> | null = null
  /** Stats polls in a row that saw no client on the frame stream. */
  private streamLost = 0
  /** Counts starts and stops, so a stats poll of an earlier session can't act on the next one. */
  private session = 0

  async refresh() {
    if (!inTauri) return
    try {
      const s = await invoke<Status>('rtx_status')
      this.exe = s.exe
      if (!s.running && this.running) this.handleExit()
    } catch {
      this.exe = null
    }
  }

  private async dir(): Promise<string> {
    this.scratch ??= await invoke<string>('rtx_scratch_dir')
    return this.scratch
  }

  private async write(name: string, bytes: Uint8Array | ArrayBuffer): Promise<string> {
    const path = `${await this.dir()}/${name}`
    const data = bytes instanceof Uint8Array ? bytes : new Uint8Array(bytes)
    await invoke('write_file', data, { headers: { path: encodeURIComponent(path) } })
    return path
  }

  /**
   * The environment as a file. A path the user picked (`settings.hdri`) is handed over as is.
   * Anything else (the built-in studio, a DAZ lighting preset, a dropped image) is written to
   * `env-<texture uuid>.hdr`. The studio is one texture for the session and each successful load
   * makes another, so a new image is a new path. The path is decided before the encode: the same
   * texture is already what we sent. `lastHdr` survives the renderer exiting, and the scratch
   * file is not removed, so the encode is skipped only when that file is still on disk. `start`
   * passes the path as `--hdrfile` either way.
   */
  private async hdrPath(): Promise<string> {
    if (app.settings.hdri) return app.settings.hdri
    const env = app.viewer?.scene.environment as THREE.DataTexture | null
    if (!env) throw new Error('No environment to send')
    const name = `env-${env.uuid}.hdr`
    const path = `${await this.dir()}/${name}`
    if (path === this.lastHdr) {
      try {
        const entries = await invoke<{ name: string; isDir: boolean }[]>('list_dir', { path: await this.dir() })
        if (entries.some((e) => e.name === name && !e.isDir)) return path
      } catch {
        // unreadable scratch folder: write the file again
      }
    }
    return this.write(name, encodeHdr(env))
  }

  private async exportGlb(): Promise<{ path: string; identity: RtxIdentity; hiddenIds: string[]; textureBytes: number }> {
    const viewer = app.viewer!
    // applySettings only reaches a running renderer, so the saved mode has to be set before the first export
    setSkinMode(app.settings.rtxSkinMode)
    this.busy = 'Exporting scene for RTX'
    // the Render tab's texture cap is the export's too: cooked maps within it go by file path
    const { glb, seconds, identity, hiddenIds, textureBytes } = await exportScene(viewer, (m) => (this.busy = m), { maxTextureSize: app.settings.maxTextureSize })
    console.info(`[rtx] exported ${(glb.byteLength / 1048576).toFixed(1)} MB in ${seconds.toFixed(1)} s, ${(textureBytes / 1048576).toFixed(0)} MB of cached textures by reference`)
    // a fresh name each time: the renderer treats an unchanged path as the same scene
    const path = await this.write(`scene-${Date.now()}.glb`, glb)
    return { path, identity, hiddenIds, textureBytes }
  }

  /** The scene the renderer loaded: what edits go against, and its textures against the budget. */
  private loaded(identity: RtxIdentity, textureBytes: number) {
    this.identity = identity
    this.textureBytes = textureBytes
    // the renderer's copies of the cached textures count against the texture budget
    setHeldElsewhere('rtx', textureBytes)
  }

  /**
   * Frame size for the renderer: the viewport at device resolution, capped at the Max resolution
   * setting (the renderer's JPEG encoder keeps up to 4K at 60 fps; the GPU sets the limit).
   */
  private frameSize(): [number, number] {
    const [w, h] = this.size
    const dpr = window.devicePixelRatio || 1
    const cap = app.settings.rtxMaxPixels > 0 ? app.settings.rtxMaxPixels * 1e6 : Infinity
    const scale = Math.min(dpr, Math.sqrt(cap / Math.max(1, w * h)))
    return [Math.max(16, Math.round(w * scale)), Math.max(16, Math.round(h * scale))]
  }

  async start() {
    const viewer = app.viewer
    if (!viewer || this.busy) return
    await this.refresh()
    if (!this.exe) {
      app.notify('The RTX renderer is not built yet. See native/README.md.', 'warn', 10000)
      return
    }
    try {
      const scene = await this.exportGlb()
      this.loaded(scene.identity, scene.textureBytes)
      const hdr = await this.hdrPath()
      this.lastHdr = hdr
      this.busy = 'Starting RTX renderer (first start compiles shaders)'
      const [width, height] = this.frameSize()
      const s = await invoke<Status>('rtx_start', { scene: scene.path, hdr, width, height })
      const session = ++this.session
      this.sentSize = [width, height]
      this.running = true
      viewer.suspended = true
      await this.pushAll()
      const streamPort = s.streamPort
      this.sync.upload = streamPort === null ? null : (bytes) => uploadBlob(streamPort, bytes)
      await this.sync.attach(viewer, scene.identity, scene.hiddenIds)
      this.streamUrl = `http://127.0.0.1:${s.streamPort}/stream`
      this.hookCamera(viewer)
      this.statsTimer = setInterval(() => this.pollStats(session), 1000)
      app.notify('RTX renderer running with DLSS Ray Reconstruction.')
    } catch (e) {
      console.error(e)
      app.notify(`RTX renderer: ${(e as Error).message ?? e}`, 'error', 12000)
      await this.stop()
    } finally {
      this.busy = null
    }
  }

  async stop() {
    // no poll may run against the process going away, nor act on a session started meanwhile
    this.session++
    if (this.statsTimer) clearInterval(this.statsTimer)
    this.statsTimer = null
    if (inTauri) await invoke('rtx_stop').catch(() => {})
    this.handleExit()
  }

  private handleExit() {
    setHeldElsewhere('rtx', 0)
    this.identity = null
    this.textureBytes = 0
    this.addQueue = []
    this.sync.detach()
    this.sync.upload = null
    if (this.refineTimer) clearTimeout(this.refineTimer)
    this.refineTimer = null
    this.refining = false
    if (this.reloadTimer) clearTimeout(this.reloadTimer)
    this.reloadTimer = null
    this.reloadQueued = false
    this.running = false
    this.streamUrl = null
    this.stats = null
    this.unhookCamera?.()
    this.unhookCamera = null
    if (this.statsTimer) clearInterval(this.statsTimer)
    this.statsTimer = null
    if (app.viewer) app.viewer.suspended = false
  }

  async toggle() {
    if (this.running) await this.stop()
    else await this.start()
  }

  // ---------------------------------------------------------------- camera

  private hookCamera(viewer: Viewer) {
    this.unhookCamera?.()
    const onChange = () => this.pushCamera()
    viewer.controls.addEventListener('change', onChange)
    this.unhookCamera = () => viewer.controls.removeEventListener('change', onChange)
  }

  /** Sends the viewer's camera; calls during an in-flight push coalesce into one more push. */
  async pushCamera() {
    if (!this.running || !app.viewer) return
    if (this.cameraInFlight) {
      this.cameraDirty = true
      return
    }
    this.cameraInFlight = true
    try {
      do {
        this.cameraDirty = false
        await this.set({ cameraString: cameraString(app.viewer), ...dofParameters(app.viewer), ...this.interact() }).catch(() => {})
      } while (this.cameraDirty && this.running)
    } finally {
      this.cameraInFlight = false
    }
  }

  // ---------------------------------------------------------------- render mode

  /**
   * Something is about to change the image: the parameters that put the renderer back on DLSS
   * when it was refining (to send along with the change), and the refine countdown restarted.
   */
  private interact(): Record<string, unknown> {
    this.scheduleRefine()
    if (!this.refining || !app.viewer) return {}
    this.refining = false
    return interactive(app.viewer)
  }

  /** The parameters of the mode the renderer is in now, for a change that only re-derives them (exposure). */
  private modeParameters(viewer: Viewer): Record<string, unknown> {
    return this.refining ? refining(viewer) : interactive(viewer)
  }

  /** `interact` for changes sent as their own call: switches back to DLSS first when refining. */
  private async wake() {
    const values = this.interact()
    if (Object.keys(values).length) await this.set(values).catch((e) => console.warn('[rtx]', e))
  }

  private scheduleRefine(delayMs = REFINE_DELAY_MS) {
    if (this.refineTimer) clearTimeout(this.refineTimer)
    this.refineTimer = setTimeout(() => {
      this.refineTimer = null
      void this.refine()
    }, delayMs)
  }

  private async refine() {
    if (!this.running || this.refining || !app.settings.rtxRefine) return
    // a playing animation changes every frame, so there is nothing to converge; look again later
    if (this.busy || this.cameraInFlight || app.viewer?.animator.state.playing) return this.scheduleRefine(1000)
    this.refining = true
    await this.set(refining(app.viewer!)).catch((e) => {
      console.warn('[rtx]', e)
      this.refining = false
    })
  }

  /**
   * Applies changed RTX settings from the Render tab to the running renderer. Changes during a
   * slider drag are merged and sent once per animation frame.
   */
  applySettings(patch: Partial<Settings>) {
    if (!this.running) return
    const first = this.settingsPatch === null
    this.settingsPatch = { ...this.settingsPatch, ...patch }
    if (!first) return
    requestAnimationFrame(() => {
      const p = this.settingsPatch ?? {}
      this.settingsPatch = null
      if (!this.running) return
      // any change restarts from DLSS: the image changes, and refining converges it again
      void this.set({ ...qualityParameters(app.settings), ...this.interact() }).catch((e) => console.warn('[rtx]', e))
      void this.set(presetParameter(app.settings)).catch(() => console.warn('[rtx] this renderer build has no dlssPreset; rebuild it (pnpm rtx:build)'))
      if (p.rtxMaxPixels !== undefined) this.resize(...this.size)
      // the skin model changes materials and textures: a new export
      if (p.rtxSkinMode !== undefined) {
        setSkinMode(p.rtxSkinMode)
        void this.reloadScene()
      }
    })
  }

  // ---------------------------------------------------------------- size

  /** The viewport was resized: resize the renderer's frame after the drag settles. */
  resize(w: number, h: number) {
    this.size = [w, h]
    if (!this.running) return
    if (this.sizeTimer) clearTimeout(this.sizeTimer)
    this.sizeTimer = setTimeout(() => {
      this.sizeTimer = null
      const [fw, fh] = this.frameSize()
      if (fw === this.sentSize[0] && fh === this.sentSize[1]) return
      this.sentSize = [fw, fh]
      this.scheduleRefine()
      invoke('rtx_stream_get', { path: `/size?w=${fw}&h=${fh}` })
        .then(() => this.pushCamera())
        .catch((e) => console.warn('[rtx]', e))
    }, 150)
  }

  private async pollStats(session: number) {
    if (!this.running || session !== this.session) return
    try {
      const stats = JSON.parse(await invoke<string>('rtx_stream_get', { path: '/stats' }))
      // the session ended (and perhaps another began) while the request was out: not ours to judge
      if (session !== this.session) return
      this.stats = stats
      // The viewport's stream connection can drop (the stream goes quiet once a still view has
      // converged, and long scene loads stall it); the renderer carries on with nobody watching
      // and the viewport keeps its last frame. Reconnect after two polls without a client.
      if (this.stats && this.stats.clients === 0 && this.streamUrl) {
        if (++this.streamLost >= 2) {
          this.streamLost = 0
          this.streamUrl = `${this.streamUrl.split('?')[0]}?r=${Date.now()}`
        }
      } else this.streamLost = 0
    } catch (e) {
      if (session !== this.session) return
      // the renderer died: drop back to the real-time view
      console.warn('[rtx]', e)
      app.notify(`RTX renderer stopped: ${(e as Error).message ?? e}`, 'error', 10000)
      await this.stop()
    }
  }

  // ---------------------------------------------------------------- scene and look

  /**
   * Re-exports the whole scene and reloads it: a new model, new material objects or textures,
   * or "Update RTX". Everything else is mirrored live by `sync`. A reload asked for while one is
   * running runs once more afterwards, so no edit is lost.
   */
  async reloadScene() {
    if (!this.running || !app.viewer) return
    if (this.busy) {
      this.reloadQueued = true
      return
    }
    // everything worn goes with the whole scene
    this.addQueue = []
    try {
      this.sync.pause()
      await this.wake()
      const scene = await this.exportGlb()
      this.loaded(scene.identity, scene.textureBytes)
      this.busy = 'Loading scene in RTX renderer'
      const t0 = performance.now()
      await this.set({ scenefile: scene.path })
      // with the export's own line above, says which side of a slow update to look at
      console.info(`[rtx] renderer loaded the scene in ${((performance.now() - t0) / 1000).toFixed(1)} s`)
      await this.pushAll()
      if (app.viewer) await this.sync.attach(app.viewer, scene.identity, scene.hiddenIds)
    } catch (e) {
      // nothing to replay the held edits against
      this.sync.detach()
      app.notify(`RTX update failed: ${(e as Error).message ?? e}`, 'error', 10000)
    } finally {
      this.busy = null
      this.afterBusy()
    }
  }

  /** Whatever waited for the renderer: a reload asked for meanwhile, else items put on meanwhile. */
  private afterBusy() {
    if (this.reloadQueued) {
      this.reloadQueued = false
      void this.reloadScene()
    } else void this.flushAdds()
  }

  /**
   * Items put on: merged into the renderer's scene on their own (vk_gltf_add_scene), so only
   * they are exported and only their textures read, instead of the whole figure again. Anything
   * the merge can't take (see canExportPart) or a renderer that refuses it re-exports everything.
   */
  private addObjects(objects: THREE.Object3D[]) {
    if (!this.running || !this.liveSync) return
    if (!this.canAdd) return this.scheduleReload()
    this.addQueue.push(...objects)
    void this.flushAdds()
  }

  private async flushAdds() {
    const viewer = app.viewer
    if (!this.running || !viewer || this.busy || !this.addQueue.length) return
    // a re-export already on its way carries them
    if (this.reloadTimer) {
      this.addQueue = []
      return
    }
    const identity = this.identity
    // taken off again meanwhile, or already in the renderer's scene
    const root = viewer.model?.root
    const inModel = (o: THREE.Object3D) => {
      for (let p: THREE.Object3D | null = o; p; p = p.parent) if (p === root) return true
      return false
    }
    const objects = [...new Set(this.addQueue.splice(0))].filter((o) => inModel(o) && !identity?.nodes.has(o.uuid))
    if (!objects.length) return
    const refused = !identity ? 'nothing is loaded' : canExportPart(objects, identity)
    if (refused) {
      console.info(`[rtx] re-exporting: ${refused}`)
      return this.reloadScene()
    }
    // edits made meanwhile (the new item's own among them) wait for the merged scene
    this.sync.pause()
    this.busy = 'Adding to RTX renderer'
    let fallBack = false
    try {
      await this.wake()
      const t0 = performance.now()
      const part = await exportScene(viewer, (m) => (this.busy = m), { maxTextureSize: app.settings.maxTextureSize, objects })
      const path = await this.write(`part-${Date.now()}.glb`, part.glb)
      const t1 = performance.now()
      this.busy = 'Adding to RTX renderer'
      await this.call('vk_gltf_add_scene', { file: path })
      console.info(
        `[rtx] added ${objects.map((o) => o.name).join(', ')}: exported ${(part.glb.byteLength / 1048576).toFixed(1)} MB in ${((t1 - t0) / 1000).toFixed(1)} s, merged in ${((performance.now() - t1) / 1000).toFixed(1)} s`,
      )
      // the renderer's scene is the last one grown by the part: edits address both
      for (const n of part.identity.nodes) identity!.nodes.add(n)
      for (const m of part.identity.materials) identity!.materials.add(m)
      for (const g of part.identity.geometries) identity!.geometries.add(g)
      for (const [g, v] of part.identity.vertices) identity!.vertices.set(g, v)
      this.loaded(identity!, this.textureBytes + part.textureBytes)
      await this.sync.attach(viewer, identity!, part.hiddenIds)
    } catch (e) {
      const msg = (e as Error).message ?? String(e)
      // a renderer built before the tool has none; any other refusal is this add's alone
      if (/vk_gltf_add_scene/i.test(msg) && /not found|unknown|no such/i.test(msg)) this.canAdd = false
      console.warn(`[rtx] adding failed, re-exporting: ${msg}`)
      fallBack = true
    } finally {
      this.busy = null
      // the full export sees whatever the merge left out; the sync stays paused until it attaches
      if (fallBack) void this.reloadScene()
      else this.afterBusy()
    }
  }

  /** A re-export after edits settle (several structure changes in a row cost one reload). */
  private scheduleReload(delayMs = 400) {
    if (!this.running || !this.liveSync) return
    if (this.reloadTimer) clearTimeout(this.reloadTimer)
    this.reloadTimer = setTimeout(() => {
      this.reloadTimer = null
      void this.reloadScene()
    }, delayMs)
  }

  /** Exposure, tone mapping and environment, debounced for slider drags. */
  pushLook() {
    if (!this.running || !this.liveSync) return
    if (this.lookTimer) clearTimeout(this.lookTimer)
    this.lookTimer = setTimeout(async () => {
      this.lookTimer = null
      const viewer = app.viewer
      if (!viewer) return
      // the mode's own parameters too: the firefly clamp follows the exposure
      const mode = this.modeParameters(viewer)
      const values: Record<string, unknown> = { ...lookParameters(viewer, $state.snapshot(app.lighting)), ...mode, ...this.interact() }
      const hdr = await this.hdrPath().catch(() => null)
      if (hdr && hdr !== this.lastHdr) {
        values.hdrfile = hdr
        this.lastHdr = hdr
      }
      await this.set(values).catch((e) => console.warn('[rtx]', e))
    }, 120)
  }

  private async pushAll() {
    const viewer = app.viewer
    if (!viewer) return
    // animPlay off: the export carries the pose the user paused on; playback would replace it
    this.refining = false
    await this.set({
      ...lookParameters(viewer, $state.snapshot(app.lighting)),
      ...interactive(viewer),
      ...qualityParameters(app.settings),
      animPlay: false,
      cameraString: cameraString(viewer),
      ...dofParameters(viewer),
    })
    await this.set(presetParameter(app.settings)).catch(() => console.warn('[rtx] this renderer build has no dlssPreset; rebuild it (pnpm rtx:build)'))
    for (const [name, value] of Object.entries(OPTIONAL_PARAMETERS)) {
      await this.set({ [name]: value }).catch(() => console.warn(`[rtx] this renderer build has no ${name}; rebuild it (pnpm rtx:build) for the current look`))
    }
    this.scheduleRefine()
  }

  async set(values: Record<string, unknown>): Promise<string> {
    return invoke<string>('rtx_set', { values })
  }

  /** Calls any renderer MCP tool; returns its text result. */
  async call(tool: string, args: Record<string, unknown> = {}): Promise<string> {
    return invoke<string>('rtx_call', { tool, args })
  }

  /** Saves the renderer's current frame (tonemapped, full quality) to `path`. */
  async screenshot(path: string) {
    await this.set({ screenshot: path })
  }
}

export const rtx = new RtxState()
