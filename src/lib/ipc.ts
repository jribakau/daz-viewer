// Thin wrappers over the Rust commands, plus asset sources that turn a path relative to a
// mounted folder into a URL the three.js loaders can fetch.

import { Channel, invoke, isTauri } from '@tauri-apps/api/core'
import { defaultView, defaultCamera, type ViewOptions, type CameraOptions, type CameraBookmark } from './viewer/view'
import type { SavedLighting } from './native/lighting'

export const inTauri = isTauri()

export interface Settings {
  dazLibraryRoot: string | null
  /** The native scene: the renderer process owns the figures and draws every view (native.svelte.ts), in place of the WebGPU viewer. */
  nativeViewport: boolean
  maxTextureSize: number
  /** Load textures through the BC7 disk cache (Rust texcache.rs) instead of decoding images. */
  textureCache: boolean
  /** GPU memory for streamed textures in GB; 0 = half of the graphics card's memory. */
  textureBudget: number
  lastDir: string | null
  ptMaxBounces: number
  ptTargetSamples: number
  ptRenderScale: number
  ptDenoise: boolean
  /** RTX renderer: bounce limit (ptMaxDepth). */
  rtxMaxBounces: number
  /** RTX renderer: leave DLSS for accumulation + OptiX once the view is still. */
  rtxRefine: boolean
  /** RTX renderer: frames accumulated while refining (ptMaxFrames). */
  rtxMaxFrames: number
  /** RTX renderer: how a still view converges, accumulation (+ OptiX) or DLSS with more samples per pixel. */
  rtxRefineMode: 'accumulate' | 'dlss'
  /** RTX renderer: samples per pixel per frame while a still view stays on DLSS (ptSamples). */
  rtxStillSamples: number
  /** RTX renderer: OptiX-denoise the refined image. */
  rtxDenoise: boolean
  /** RTX renderer: share of the raw accumulation mixed back into the denoised image by the last refine frame (optixBlendMax). */
  rtxDenoiseBlend: number
  /** RTX renderer: DLSS input resolution, 0 = minimum, 1 = NGX optimal, 2 = full. */
  rtxDlssInput: number
  /** RTX renderer: DLSS Ray Reconstruction network, 0 = NGX default, 1 = preset D (transformer), 2 = preset E (latest transformer). */
  rtxDlssPreset: number
  /** RTX renderer: frame size cap in megapixels, 0 = the viewport's full device resolution. */
  rtxMaxPixels: number
  /** RTX renderer: skin as thin-walled scattering at the surface, or Iray's volume under it. */
  rtxSkinMode: 'thin' | 'volume'
  hdri: string | null
  exposure: number
  /** The Light tab and the Render tab's shadow, ground and tone mapping choices; null until first changed. */
  lighting: SavedLighting | null
  /** Viewport display (View tab). Stored by the Rust side as an opaque extra field. */
  view: ViewOptions
  /** Lens, depth of field and orbit controls (View tab). */
  camera: CameraOptions
  cameraBookmarks: CameraBookmark[]
  /** Last choices in the Export dialog. */
  exportImage: ExportImageSettings
  /** Times DAZ SubD geometry is subdivided when loaded: 0 draws the base mesh, 2 is what DAZ Studio renders. */
  subdivision: number
  /** Sidebar width in CSS pixels; the sidebar's edge drags. */
  sidebarWidth: number
  /** Bumped when a default changes for everyone: stored settings below it get the new default once. */
  settingsVersion: number
}

export const SETTINGS_VERSION = 4

export interface ExportImageSettings {
  /** 0 × 0 = the viewport's size. */
  width: number
  height: number
  format: 'png' | 'jpeg' | 'webp'
  quality: number
}

export const defaultSettings: Settings = {
  dazLibraryRoot: null,
  nativeViewport: false,
  maxTextureSize: 4096,
  textureCache: true,
  textureBudget: 0,
  lastDir: null,
  ptMaxBounces: 8,
  ptTargetSamples: 256,
  ptRenderScale: 1,
  ptDenoise: true,
  rtxMaxBounces: 8,
  rtxRefine: true,
  rtxMaxFrames: 500,
  rtxRefineMode: 'accumulate',
  rtxStillSamples: 4,
  rtxDenoise: true,
  rtxDenoiseBlend: 0.4,
  rtxDlssInput: 2,
  rtxDlssPreset: 2,
  rtxMaxPixels: 8.3,
  rtxSkinMode: 'volume',
  hdri: null,
  exposure: 1,
  lighting: null,
  view: { ...defaultView },
  camera: { ...defaultCamera },
  cameraBookmarks: [],
  exportImage: { width: 1920, height: 1080, format: 'png', quality: 0.92 },
  subdivision: 0,
  sidebarWidth: 400,
  settingsVersion: SETTINGS_VERSION,
}

/**
 * Stored settings over the defaults; nested groups merge field by field, so new fields get
 * defaults. A stored file saves every field, so a default that changes for everyone reaches
 * existing files through `settingsVersion`: below 2, "Keep detail" was 0 (fully denoised);
 * version 3 (one day, 2026-10-21) moved the RTX skin default to the surface model while the
 * volume walk was broken; version 4 moves it back now that the walk is fixed.
 */
export function withDefaults(stored: Partial<Settings>): Settings {
  const d = defaultSettings
  const version = stored.settingsVersion ?? 1
  const migrated: Partial<Settings> = {}
  if (version < 2 && stored.rtxDenoiseBlend === 0) migrated.rtxDenoiseBlend = d.rtxDenoiseBlend
  if (version === 3 && stored.rtxSkinMode === 'thin') migrated.rtxSkinMode = d.rtxSkinMode
  return {
    ...d,
    ...stored,
    ...migrated,
    view: { ...d.view, ...stored.view },
    camera: { ...d.camera, ...stored.camera },
    cameraBookmarks: Array.isArray(stored.cameraBookmarks) ? stored.cameraBookmarks : [],
    lighting: stored.lighting && typeof stored.lighting === 'object' ? { light: { ...stored.lighting.light }, raster: { ...stored.lighting.raster } } : null,
    exportImage: { ...d.exportImage, ...stored.exportImage },
    settingsVersion: SETTINGS_VERSION,
  }
}

export interface DirEntry {
  name: string
  isDir: boolean
  size: number
}

export interface LibraryItem {
  rel: string
  name: string
  thumb: string | null
  category: string
}

export interface AssetItem {
  /** Path relative to the assets library, forward slashes. */
  rel: string
  name: string
  thumb: string | null
}

export interface AssetPackage {
  id: string
  name: string
  sku: string | null
  /** Archive chain it came from, e.g. "Bundle.rar/Victoria 8.rar/IM00043673-01_Victoria8.zip". */
  source: string
  installedAt: string
  fileCount: number
  /** Product image from Runtime/Support, relative to the assets library. */
  image: string | null
  /** The package's .duf files. */
  items: AssetItem[]
}

export interface InstallSummary {
  installed: { id: string; name: string; files: number }[]
  skipped: string[]
  alreadyInstalled: string[]
  warnings: string[]
  failed: string[]
}

const SETTINGS_KEY = 'figure-viewer.settings'

export async function getSettings(): Promise<Settings> {
  if (inTauri) return withDefaults(await invoke<Partial<Settings>>('get_settings'))
  try {
    return withDefaults(JSON.parse(localStorage.getItem(SETTINGS_KEY) ?? '{}'))
  } catch {
    return withDefaults({})
  }
}

export async function setSettings(settings: Settings): Promise<void> {
  if (inTauri) return invoke('set_settings', { settings })
  try {
    localStorage.setItem(SETTINGS_KEY, JSON.stringify(settings))
  } catch {
    // private mode: settings just won't persist
  }
}

export const mountRoot = (path: string) => invoke<string>('mount_root', { path })
export const mountRoots = (paths: string[]) => invoke<string>('mount_roots', { paths })
export const listDir = (path: string) => invoke<DirEntry[]>('list_dir', { path })
export const indexTextures = (path: string, refresh = false) =>
  invoke<string[]>('index_textures', { path, refresh })
export const scanLibrary = (path: string) => invoke<LibraryItem[]>('scan_library', { path })
export const findFiles = (root: string, rel: string, exts: string[]) =>
  invoke<string[]>('find_files', { root, rel, exts })
export const assetsDir = () => invoke<string>('assets_dir')
export const assetPackages = () => invoke<AssetPackage[]>('assets_packages')
export const uninstallAsset = (id: string) => invoke<void>('assets_uninstall', { id })
/** Compressed texture cache: entries, bytes on disk and the folder. */
export const textureCacheInfo = () => invoke<{ files: number; bytes: number; dir: string }>('texture_cache_info')
export const clearTextureCache = () => invoke<void>('texture_cache_clear')
/** The RTX renderer's shader cache (its `--cacheDir`): compiled SPIR-V and the pipeline cache. */
export const rtxShaderCacheInfo = () => invoke<{ files: number; bytes: number }>('rtx_shader_cache_info')
/** Deletes the RTX renderer's shader cache; rejected while the renderer runs. */
export const clearRtxShaderCache = () => invoke<void>('rtx_shader_cache_clear')
/** Dedicated memory of the largest GPU in bytes (DXGI), null when unknown. */
export const gpuMemory = () => (inTauri ? invoke<number | null>('gpu_memory').catch(() => null) : Promise.resolve(null))
let cacheBase: Promise<string | null> | null = null
/** Base URL of the loopback server for cached textures (texserve.rs), null outside Tauri or if it didn't start. */
export const textureCacheBase = () => (cacheBase ??= inTauri ? invoke<string | null>('texture_cache_base').catch(() => null) : Promise.resolve(null))
/** Per package id, the library files it references that none of `dirs` has. */
export const missingAssetDeps = (dirs: string[]) => invoke<Record<string, string[]>>('assets_missing', { dirs })

/** Installs archives or folders into the assets library; `onLine` gets each progress step. */
export function installAssets(paths: string[], force: boolean, onLine: (line: string) => void) {
  const onProgress = new Channel<string>()
  onProgress.onmessage = onLine
  return invoke<InstallSummary>('assets_install', { paths, force, onProgress })
}

export const samplesDir = () => (inTauri ? invoke<string | null>('samples_dir') : Promise.resolve(null))

/** Splits an absolute path into folder and file name, accepting either slash. */
export function splitPath(path: string): { dir: string; name: string } {
  const norm = path.replace(/\\/g, '/')
  const i = norm.lastIndexOf('/')
  return i < 0 ? { dir: '.', name: norm } : { dir: norm.slice(0, i) || '/', name: norm.slice(i + 1) }
}

export function extOf(name: string): string {
  const base = name.split(/[\\/]/).pop() ?? name
  const i = base.lastIndexOf('.')
  return i < 0 ? '' : base.slice(i + 1).toLowerCase()
}

/**
 * The cooker's `mk=` query value (texcache.rs `Makeup`): a colour map at `color` (or the flat
 * `tint`) laid over the cooked image (or the flat `factor`, when the image isn't the base) by
 * `weightFactor` times a weight map at `weight`, in linear light. Sources are `<rootId>/<path>`.
 */
export function makeupParam(mk: { baseIsSource: boolean; factor: [number, number, number]; color: string | null; tint: [number, number, number]; weight: string | null; weightFactor: number }): string {
  const rgb = (c: [number, number, number]) => c.map((v) => +v.toFixed(5)).join(',')
  const src = (p: string | null) => (p === null ? '-' : encodeURIComponent(p))
  return encodeURIComponent([mk.baseIsSource ? '1' : '0', src(mk.color), src(mk.weight), +mk.weightFactor.toFixed(5), rgb(mk.tint), rgb(mk.factor)].join('|'))
}

/** Another image (or a flat colour) blended over a texture by the cooker, in linear light. */
export interface TextureBlend {
  /** Library path of the image laid over; null for the flat `tint`. */
  path: string | null
  /** Linear colour the image is multiplied by. */
  tint: [number, number, number]
  weight: number
}

export function encodeRel(rel: string): string {
  return rel
    .replace(/\\/g, '/')
    .split('/')
    .filter((s) => s.length > 0)
    .map(encodeURIComponent)
    .join('/')
}

/**
 * Somewhere model files live. `url()` resolves a path relative to the source root; `findByName()`
 * locates a file by bare name, which is how DAZ FBX exports with absolute texture paths get fixed up.
 */
export interface AssetSource {
  readonly label: string
  /** Absolute folder path on disk, when the source is a real folder. */
  readonly dir: string | null
  url(rel: string): string
  findByName(name: string): string | null
}

const protocolBase = () =>
  navigator.userAgent.includes('Windows') || navigator.userAgent.includes('Android')
    ? 'http://model.localhost'
    : 'model://localhost'

const normDir = (dir: string) => dir.replace(/\\/g, '/').replace(/\/$/, '')

/**
 * A folder on disk served by the Rust `model://` protocol. It can span several folders, searched
 * in order like DAZ Studio's content directories; `dir` is the first.
 */
export class FolderSource implements AssetSource {
  private names = new Map<string, string>()
  private known = new Set<string>()

  private constructor(
    readonly dirs: string[],
    readonly rootId: string,
  ) {}

  get dir() {
    return this.dirs[0]
  }

  get label() {
    return this.dirs.join(' + ')
  }

  static async mount(dir: string): Promise<FolderSource> {
    return new FolderSource([normDir(dir)], await mountRoot(dir))
  }

  /** Mounts several folders as one; missing folders are skipped, but at least one must exist. */
  static async mountAll(dirs: string[]): Promise<FolderSource> {
    return new FolderSource(dirs.map(normDir), await mountRoots(dirs))
  }

  url(rel: string): string {
    return `${protocolBase()}/${this.rootId}/${encodeRel(rel)}`
  }

  /**
   * The image at `rel` from the compressed texture cache server at `base`, cooked on first
   * request, with `blend` laid over it; `normal` for a normal map, which is compressed more carefully.
   */
  cachedUrl(base: string, rel: string, opts: { srgb: boolean; flipY: boolean; maxSize: number; blend?: TextureBlend; normal?: boolean }): string {
    let url = `${base}/${this.rootId}/${encodeRel(rel)}?srgb=${+opts.srgb}&flip=${+opts.flipY}&max=${opts.maxSize}`
    if (opts.normal) url += '&nm=1'
    if (opts.blend) {
      const b = opts.blend
      url += `&mk=${makeupParam({ baseIsSource: true, factor: [1, 1, 1], color: b.path ? `${this.rootId}/${b.path}` : null, tint: b.tint, weight: null, weightFactor: b.weight })}`
    }
    return url
  }

  /** Indexes every image under the folder so textures can be found by name. */
  async indexImages(refresh = false): Promise<number> {
    const rels = (await Promise.all(this.dirs.map((d) => indexTextures(d, refresh)))).flat()
    for (const rel of rels) {
      this.known.add(rel.toLowerCase())
      const base = rel.split('/').pop()!.toLowerCase()
      if (!this.names.has(base)) this.names.set(base, rel)
    }
    return rels.length
  }

  /** Path relative to this folder for one of our own URLs, or null for foreign URLs. */
  relOf(url: string): string | null {
    const prefix = `${protocolBase()}/${this.rootId}/`
    if (!url.startsWith(prefix)) return null
    try {
      // URL() resolves "../" segments, which FBX relative texture paths often contain
      const path = new URL(url).pathname
      const rest = path.slice(path.indexOf('/', 1) + 1)
      return decodeURIComponent(rest)
    } catch {
      return null
    }
  }

  /** True when the index knows this relative path. Always true before `indexImages`. */
  has(rel: string): boolean {
    return this.known.size === 0 || this.known.has(rel.toLowerCase())
  }

  findByName(name: string): string | null {
    const rel = this.names.get(name.toLowerCase())
    return rel === undefined ? null : this.url(rel)
  }
}

/** Files under a URL prefix, e.g. the Vite dev server. Used by the browser build and tests. */
export class UrlSource implements AssetSource {
  readonly dir = null
  constructor(
    readonly label: string,
    private base: string,
  ) {
    if (!this.base.endsWith('/')) this.base += '/'
  }

  url(rel: string): string {
    return new URL(encodeRel(rel), new URL(this.base, location.href)).href
  }

  findByName(): string | null {
    return null
  }
}

/** Files dropped into a plain browser tab (no Tauri). */
export class FileMapSource implements AssetSource {
  readonly dir = null
  private urls = new Map<string, string>()
  private byName = new Map<string, string>()

  constructor(
    readonly label: string,
    files: Map<string, File>,
  ) {
    for (const [rel, file] of files) {
      const url = URL.createObjectURL(file)
      this.urls.set(rel.toLowerCase(), url)
      const base = rel.split('/').pop()!.toLowerCase()
      if (!this.byName.has(base)) this.byName.set(base, url)
    }
  }

  url(rel: string): string {
    const clean = rel.replace(/\\/g, '/').replace(/^\.\//, '').toLowerCase()
    return this.urls.get(clean) ?? this.byName.get(clean.split('/').pop()!) ?? `missing:${rel}`
  }

  findByName(name: string): string | null {
    return this.byName.get(name.toLowerCase()) ?? null
  }

  dispose() {
    for (const u of this.urls.values()) URL.revokeObjectURL(u)
  }
}
