// Reactive app state. The renderer process owns the scene (state/native.svelte.ts); this store holds
// what the panels edit and show, and is the single place UI components read from and call into.

import { defaultSettings, type Settings, type CompactSummary, type InstallSummary, setSettings } from '../ipc'
import { gizmoView, defaultBackdrop, defaultLighting, defaultRaster, type BackdropOptions, type LightingState, type RasterOptions, type ViewOptions, type CameraOptions } from '../options'
import type { LibraryScope } from './library.svelte'
import { native } from './native.svelte'
import { savedLighting, type TopicValues } from '../native/lighting'
import { followElevation } from '../sunPath'
import { readout } from '../native/pixelReadout.svelte'

/** The ground and camera options the renderer takes, in `lighting.set`. */
const LIGHTING_RASTER: (keyof RasterOptions)[] = [
  'ground',
  'groundWater',
  'groundRipples',
  'groundDepth',
  'groundWaves',
  'toneMap',
  'exposure',
  'exposureMode',
  'shutter',
  'iso',
  'whiteBalance',
  'tint',
  'contrast',
  'saturation',
  'vignette',
  'grade',
  'bloom',
  'star',
  'localShadows',
  'localHighlights',
  'adaptExposure',
  'toe',
  'shoulder',
  'highlightsToWhite',
]

/**
 * Of those, the ones only the tone mapper takes, after the path trace: a change to them alone leaves a
 * still refining (the renderer keeps it, fv_lighting.hpp stillFireflyClamp) and shows on it in a
 * frame, so a look's chip can preview it as the pointer passes.
 */
const GRADE_RASTER = new Set<keyof RasterOptions>(['toneMap', 'whiteBalance', 'tint', 'contrast', 'saturation', 'vignette', 'grade', 'bloom', 'star', 'localShadows', 'localHighlights', 'adaptExposure', 'toe', 'shoulder', 'highlightsToWhite'])

export type Tab = 'scene' | 'material' | 'clothes' | 'morphs' | 'pose' | 'physics' | 'animation' | 'lighting' | 'world' | 'view' | 'render'

export interface InstallState {
  running: boolean
  /** Progress lines, newest last. */
  lines: string[]
  summary: InstallSummary | null
  /** Set instead of `summary` when the job was a compaction of the library. */
  compact?: CompactSummary | null
}

/** Notices shown at once; a new one pushes the oldest out. */
const MAX_NOTICES = 5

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
  /** The lighting preset put on last (lightingPresets.ts), which the Light tab offers to go back to once changed; null for none. */
  lightingPreset = $state<string | null>(null)
  raster = $state<RasterOptions>({ ...defaultRaster })
  /** The land round the scene (the World tab): the renderer's backdrop, a state of its own beside the lighting. */
  backdrop = $state<BackdropOptions>({ ...defaultBackdrop })
  libraryOpen = $state(false)
  exportOpen = $state(false)
  /** The Preferences dialog: the content library, the texture and shader caches. */
  prefsOpen = $state(false)
  /** The planet's map (World › Planet › Map, PlanetMap.svelte). */
  mapOpen = $state(false)
  /** The command palette (Ctrl+K), which also lists the keyboard shortcuts. */
  paletteOpen = $state(false)
  /** The scene file the scene was opened from or last saved to; Save scene writes there again. */
  scenePath = $state<string | null>(null)
  /**
   * The open scene's Subdivision, which its figures were saved at: the renderer's while that scene is
   * open, and not the Render tab's setting, which a scene doesn't change. Null: the setting's.
   */
  sceneSubdivision = $state<number | null>(null)
  /** A duplicate is loading (a figure loads again): Duplicate and Ctrl+D wait for it. */
  duplicating = $state(false)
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
  private noticeLife = new Map<number, number>()
  private noticeTimers = new Map<number, ReturnType<typeof setTimeout>>()
  private saveTimer: ReturnType<typeof setTimeout> | null = null

  /**
   * Shows a notice. Info and warnings go after `ms`; an error stays until it is dismissed, so it can
   * be read and copied. The oldest go once more than MAX_NOTICES are up.
   */
  notify(text: string, kind: Notice['kind'] = 'info', ms = 5000) {
    const id = ++this.noticeId
    // String(error) reads "Error: ...": the message is what the user needs
    const shown = text.replace(/^Error: /, '')
    const kept = this.notices.slice(-(MAX_NOTICES - 1))
    for (const n of this.notices) if (!kept.includes(n)) this.clearNoticeTimer(n.id)
    this.notices = [...kept, { id, kind, text: shown }]
    const life = kind === 'error' ? 0 : ms
    if (life > 0) this.noticeLife.set(id, life)
    this.release(id)
  }

  dismiss(id: number) {
    this.clearNoticeTimer(id)
    this.noticeLife.delete(id)
    this.notices = this.notices.filter((n) => n.id !== id)
  }

  /** The pointer is over a notice: it stays while it is read. */
  hold(id: number) {
    this.clearNoticeTimer(id)
  }

  /** The pointer left a notice (or it was just shown): it goes after its time. */
  release(id: number) {
    const life = this.noticeLife.get(id)
    if (!life) return
    this.clearNoticeTimer(id)
    this.noticeTimers.set(id, setTimeout(() => this.dismiss(id), life))
  }

  private clearNoticeTimer(id: number) {
    const t = this.noticeTimers.get(id)
    if (t) clearTimeout(t)
    this.noticeTimers.delete(id)
  }

  updateSettings(patch: Partial<Settings>) {
    Object.assign(this.settings, patch)
    if (this.saveTimer) clearTimeout(this.saveTimer)
    this.saveTimer = setTimeout(() => {
      this.saveTimer = null
      setSettings($state.snapshot(this.settings)).catch((e) => this.notify(`Could not save settings: ${e}`, 'warn'))
    }, 400)
  }

  /** Writes settings still waiting on the debounce now, e.g. as the window closes. */
  async flushSettings() {
    if (!this.saveTimer) return
    clearTimeout(this.saveTimer)
    this.saveTimer = null
    await setSettings($state.snapshot(this.settings)).catch(() => {})
  }

  setLighting(patch: Partial<LightingState>) {
    Object.assign(this.lighting, patch)
    // the clock is read off the sun's height: a dragged elevation moves it
    this.lighting.sunTime = followElevation(this.lighting)
    native.sendLighting()
    this.saveLighting()
  }

  setRaster(patch: Partial<RasterOptions>) {
    Object.assign(this.raster, patch)
    const keys = Object.keys(patch) as (keyof RasterOptions)[]
    if (keys.some((k) => LIGHTING_RASTER.includes(k))) native.sendLighting({ touch: !keys.every((k) => GRADE_RASTER.has(k)) })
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
    copy(this.lighting, { sunTime: followElevation(this.lighting) })
    if (values.hdri !== undefined && values.hdri !== this.settings.hdri) this.updateSettings({ hdri: values.hdri })
    if (changed) this.saveLighting()
  }

  saveLighting() {
    this.updateSettings({ lighting: savedLighting(this.lighting, this.raster) })
  }

  setBackdrop(patch: Partial<BackdropOptions>) {
    Object.assign(this.backdrop, patch)
    native.sendBackdrop()
    this.saveBackdrop()
  }

  /** The renderer's backdrop topic (an undo, a value it clamped): only what differs. */
  syncBackdrop(values: Partial<BackdropOptions>) {
    let changed = false
    for (const [k, v] of Object.entries(values) as [keyof BackdropOptions, never][]) {
      // (the bodies are a list: the same values in another array are no change)
      if (v === undefined || this.backdrop[k] === v || JSON.stringify(this.backdrop[k]) === JSON.stringify(v)) continue
      this.backdrop[k] = v
      changed = true
    }
    if (changed) this.saveBackdrop()
  }

  saveBackdrop() {
    this.updateSettings({ backdrop: { ...this.backdrop } })
  }

  /** The Subdivision the renderer loads with: the open scene's, else the setting's. */
  get subdivision(): number {
    return this.sceneSubdivision ?? this.settings.subdivision
  }

  /** Viewport display options; saved with the settings. */
  setView(patch: Partial<ViewOptions>) {
    const was = this.settings.view
    const drawn = (v: ViewOptions) => `${v.display}|${v.grid}|${v.helpers}`
    const before = drawn(was)
    this.updateSettings({ view: { ...was, ...patch } })
    const v = this.settings.view
    // only what the renderer draws: a command restarts an RTX still, and stats, the axis gizmo or the
    // frame are the app's own (the frame sends its own, Viewport)
    if (drawn(v) !== before) void native.cmd('view.set', { display: v.display, grid: v.grid, helpers: v.helpers }).catch((e) => console.warn('[view]', e))
    // the gizmo's axes and snapping change nothing on screen
    if (JSON.stringify(gizmoView(v)) !== JSON.stringify(gizmoView(was))) void native.cmd('view.set', gizmoView(v), { touch: false }).catch((e) => console.warn('[view]', e))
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
    void native
      .cmd('camera.set', { focalLength: c.focalLength, dof: c.dof, fStop: c.fStop, focusMode: c.focusMode, focusDistance: c.focusDistance, blades: c.blades, bladeRotation: c.bladeRotation, flash: c.flash })
      .catch(() => {})
  }

  openLibrary(scope?: LibraryScope) {
    if (scope) this.libraryScope = scope
    this.libraryOpen = true
  }
}

export const app = new AppState()
