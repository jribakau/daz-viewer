// Reactive app state. The Viewer (plain TS) owns rendering; this store mirrors what the UI needs
// and is the single place UI components read from and call into.

import type * as THREE from 'three/webgpu'
import { defaultSettings, type Settings, type InstallSummary, setSettings } from '../ipc'
import type { Viewer, RenderMode, FrameStats, RasterOptions } from '../viewer/Viewer'
import { defaultRaster } from '../viewer/Viewer'
import type { PathTraceStats } from '../viewer/PathTrace'
import { defaultLighting, type LightingState } from '../viewer/Lighting'
import type { LoadedModel } from '../loaders'
import type { LibraryScope } from './library.svelte'
import type { ViewOptions, CameraOptions, CameraBookmark } from '../viewer/view'
import { native } from './native.svelte'
import { savedLighting, type TopicValues } from '../native/lighting'

/** The Render tab's options the native renderer takes, in `lighting.set`. */
const NATIVE_RASTER: (keyof RasterOptions)[] = ['shadows', 'shadowSize', 'contactHardening', 'ground', 'floor', 'toneMap', 'exposure']

export type Tab = 'scene' | 'material' | 'morphs' | 'pose' | 'animation' | 'lighting' | 'view' | 'render'

export interface InstallState {
  running: boolean
  /** Progress lines, newest last. */
  lines: string[]
  summary: InstallSummary | null
}

export interface Notice {
  id: number
  kind: 'info' | 'warn' | 'error'
  text: string
}

class AppState {
  viewer = $state.raw<Viewer | null>(null)
  adapter = $state('')
  settings = $state<Settings>({ ...defaultSettings })
  mode = $state<RenderMode>('raster')
  frame = $state<FrameStats>({ fps: 0, cpuMs: 0, gpuMs: null, idle: false, textures: { resident: 0, budget: 0, below: 0, loading: 0, elsewhere: 0 } })
  pt = $state<PathTraceStats | null>(null)
  ptPaused = $state(false)
  building = $state(false)
  busy = $state<string | null>(null)
  fatal = $state<string | null>(null)
  notices = $state<Notice[]>([])
  model = $state.raw<LoadedModel | null>(null)
  /** Bumped whenever the scene graph or materials change outside Svelte's view. */
  version = $state(0)
  selected = $state.raw<THREE.Mesh | null>(null)
  tab = $state<Tab>('scene')
  lighting = $state<LightingState>({ ...defaultLighting })
  raster = $state<RasterOptions>({ ...defaultRaster })
  libraryOpen = $state(false)
  exportOpen = $state(false)
  /** Waiting for a click in the viewport to set the focus distance. */
  pickingFocus = $state(false)
  /** What the Library window shows; kept while it's closed. */
  libraryScope = $state<LibraryScope>('all')
  install = $state<InstallState | null>(null)
  /** Bumped after installs and uninstalls so the Library window reloads. */
  assetsVersion = $state(0)
  samples = $state<{ name: string; path: string }[]>([])
  hdris = $state<{ name: string; path: string }[]>([])

  private noticeId = 0
  private saveTimer: ReturnType<typeof setTimeout> | null = null

  notify(text: string, kind: Notice['kind'] = 'info', ms = 5000) {
    const id = ++this.noticeId
    this.notices = [...this.notices, { id, kind, text }]
    if (ms > 0) setTimeout(() => this.dismiss(id), ms)
  }

  dismiss(id: number) {
    this.notices = this.notices.filter((n) => n.id !== id)
  }

  bump() {
    this.version++
  }

  updateSettings(patch: Partial<Settings>) {
    Object.assign(this.settings, patch)
    if (this.saveTimer) clearTimeout(this.saveTimer)
    this.saveTimer = setTimeout(() => {
      setSettings($state.snapshot(this.settings)).catch((e) => this.notify(`Could not save settings: ${e}`, 'warn'))
    }, 400)
  }

  setMode(mode: RenderMode) {
    this.viewer?.setMode(mode)
    this.mode = mode
    if (mode === 'raster') this.pt = null
  }

  setLighting(patch: Partial<LightingState>) {
    Object.assign(this.lighting, patch)
    this.viewer?.setLighting(patch)
    if (this.settings.nativeViewport) native.sendLighting()
    this.saveLighting()
  }

  setRaster(patch: Partial<RasterOptions>) {
    // the WebGPU viewer has a floor or none; the native renderer also has a shadow catcher
    if (patch.ground !== undefined && patch.floor === undefined) patch = { ...patch, floor: patch.ground !== 'off' }
    else if (patch.floor !== undefined && patch.ground === undefined) patch = { ...patch, ground: patch.floor ? 'floor' : 'off' }
    Object.assign(this.raster, patch)
    this.viewer?.setRaster(patch)
    if (this.settings.nativeViewport && NATIVE_RASTER.some((k) => k in patch)) native.sendLighting()
    if (patch.exposure !== undefined) this.updateSettings({ exposure: patch.exposure })
    this.saveLighting()
  }

  /** The native renderer's lighting topic: only what differs, so an unchanged panel isn't touched. */
  syncLighting(values: TopicValues) {
    let changed = false
    const copy = <T extends object>(into: T, from: Partial<T>) => {
      for (const [k, v] of Object.entries(from) as [keyof T, T[keyof T]][]) {
        if (v === undefined || into[k] === v) continue
        into[k] = v
        changed = true
      }
    }
    copy(this.lighting, values.lighting)
    copy(this.raster, values.raster)
    if (values.hdri !== undefined && values.hdri !== this.settings.hdri) this.updateSettings({ hdri: values.hdri })
    if (values.raster.exposure !== undefined && values.raster.exposure !== this.settings.exposure) this.updateSettings({ exposure: values.raster.exposure })
    if (changed) this.saveLighting()
  }

  saveLighting() {
    this.updateSettings({ lighting: savedLighting(this.lighting, this.raster) })
  }

  /** Viewport display options; saved with the settings. */
  setView(patch: Partial<ViewOptions>) {
    this.updateSettings({ view: { ...this.settings.view, ...patch } })
    if (this.settings.nativeViewport) {
      const v = this.settings.view
      void native.cmd('view.set', { display: v.display, grid: v.grid }).catch(() => {})
      return
    }
    this.viewer?.setView(patch)
  }

  /** Lens, depth of field and orbit controls; saved with the settings. */
  setCamera(patch: Partial<CameraOptions>) {
    this.updateSettings({ camera: { ...this.settings.camera, ...patch } })
    if (this.settings.nativeViewport) {
      const c = this.settings.camera
      void native.cmd('camera.set', {
        focalLength: c.focalLength,
        dof: c.dof,
        fStop: c.fStop,
        focusMode: c.focusMode,
        focusDistance: c.focusDistance,
      }).catch(() => {})
      return
    }
    this.viewer?.setCamera(patch)
  }

  saveBookmark(name: string) {
    if (this.settings.nativeViewport) {
      void native
        .cmd<{ position: [number, number, number]; target: [number, number, number]; focalLength: number }>('camera.get')
        .then((state) => this.updateSettings({ cameraBookmarks: [...this.settings.cameraBookmarks, { name, ...state }] }))
        .catch((e) => this.notify(String(e), 'error'))
      return
    }
    const state = this.viewer?.getCameraState()
    if (!state) return
    this.updateSettings({ cameraBookmarks: [...this.settings.cameraBookmarks, { name, ...state }] })
  }

  goToBookmark(b: CameraBookmark) {
    if (this.settings.nativeViewport) {
      void native.cmd('camera.goto', { position: b.position, target: b.target, focalLength: b.focalLength }).catch((e) => this.notify(String(e), 'error'))
      if (b.focalLength !== this.settings.camera.focalLength) this.updateSettings({ camera: { ...this.settings.camera, focalLength: b.focalLength } })
      return
    }
    this.viewer?.setCameraState(b)
    if (b.focalLength !== this.settings.camera.focalLength) this.updateSettings({ camera: { ...this.settings.camera, focalLength: b.focalLength } })
  }

  deleteBookmark(index: number) {
    this.updateSettings({ cameraBookmarks: this.settings.cameraBookmarks.filter((_, i) => i !== index) })
  }

  /** The next click on the model sets the depth-of-field focus distance. */
  pickFocus() {
    const viewer = this.viewer
    if (!viewer) return
    this.pickingFocus = true
    viewer.pickFocus = (distance) => {
      this.pickingFocus = false
      this.setCamera({ focusMode: 'manual', focusDistance: distance })
    }
  }

  cancelPickFocus() {
    this.pickingFocus = false
    if (this.viewer) this.viewer.pickFocus = null
  }

  openLibrary(scope?: LibraryScope) {
    if (scope) this.libraryScope = scope
    this.libraryOpen = true
  }

  select(mesh: THREE.Mesh | null) {
    this.selected = mesh
    this.viewer?.select(mesh)
  }
}

export const app = new AppState()
