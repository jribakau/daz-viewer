// Reactive app state. The renderer process owns the scene (state/native.svelte.ts); this store holds
// what the panels edit and show, and is the single place UI components read from and call into.

import { defaultSettings, type Settings, type InstallSummary, setSettings } from '../ipc'
import { defaultLighting, defaultRaster, type LightingState, type RasterOptions, type ViewOptions, type CameraOptions } from '../options'
import type { LibraryScope } from './library.svelte'
import { native } from './native.svelte'
import { savedLighting, type TopicValues } from '../native/lighting'

/** The Render tab's options the renderer takes, in `lighting.set`. */
const LIGHTING_RASTER: (keyof RasterOptions)[] = ['shadows', 'shadowSize', 'contactHardening', 'ground', 'toneMap', 'exposure']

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
  settings = $state<Settings>({ ...defaultSettings })
  busy = $state<string | null>(null)
  notices = $state<Notice[]>([])
  tab = $state<Tab>('scene')
  lighting = $state<LightingState>({ ...defaultLighting })
  raster = $state<RasterOptions>({ ...defaultRaster })
  libraryOpen = $state(false)
  exportOpen = $state(false)
  /** What the gizmo on a selected prop does (sceneActions.setTransformMode). */
  transformMode = $state<'move' | 'rotate' | 'scale'>('move')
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

  updateSettings(patch: Partial<Settings>) {
    Object.assign(this.settings, patch)
    if (this.saveTimer) clearTimeout(this.saveTimer)
    this.saveTimer = setTimeout(() => {
      setSettings($state.snapshot(this.settings)).catch((e) => this.notify(`Could not save settings: ${e}`, 'warn'))
    }, 400)
  }

  setLighting(patch: Partial<LightingState>) {
    Object.assign(this.lighting, patch)
    native.sendLighting()
    this.saveLighting()
  }

  setRaster(patch: Partial<RasterOptions>) {
    Object.assign(this.raster, patch)
    if (LIGHTING_RASTER.some((k) => k in patch)) native.sendLighting()
    if (patch.exposure !== undefined) this.updateSettings({ exposure: patch.exposure })
    this.saveLighting()
  }

  /** The renderer's lighting topic: only what differs, so an unchanged panel isn't touched. */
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
    const v = this.settings.view
    void native.cmd('view.set', { display: v.display, grid: v.grid, helpers: v.helpers }).catch(() => {})
  }

  /** The lens of the view in use: the camera prop's the viewport looks through, else the free view's. */
  get lens(): CameraOptions {
    return native.prop(native.viewCamera)?.camera ?? this.settings.camera
  }

  /**
   * Lens and depth of field of the view in use: a camera prop's, or the free view's, which is
   * saved with the settings.
   */
  /** The lens of the view in use: the camera looked through, else the free view (`free`: the free view's, whatever is in use). */
  setCamera(patch: Partial<CameraOptions>, opts: { free?: boolean } = {}) {
    const camera = opts.free ? null : native.viewCamera
    if (camera) {
      void native.cmd('prop.set', { prop: camera, camera: patch }).catch((e) => this.notify(String((e as Error).message ?? e), 'error'))
      return
    }
    this.updateSettings({ camera: { ...this.settings.camera, ...patch } })
    const c = this.settings.camera
    void native.cmd('camera.set', { focalLength: c.focalLength, dof: c.dof, fStop: c.fStop, focusMode: c.focusMode, focusDistance: c.focusDistance }).catch(() => {})
  }

  openLibrary(scope?: LibraryScope) {
    if (scope) this.libraryScope = scope
    this.libraryOpen = true
  }
}

export const app = new AppState()
