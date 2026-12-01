// Thin wrappers over the Rust commands, plus mounted folders that turn a library path into a URL
// the webview can fetch (thumbnails, scene files).

import { Channel, invoke, isTauri } from '@tauri-apps/api/core'
import { defaultView, defaultCamera, defaultLighting, defaultBackdrop, defaultRaster, lookOf, cloudsFromBefore, type BackdropOptions, type ImageLook, type RasterOptions, type ViewOptions, type CameraOptions, type SavedLightPreset } from './options'
import { foldLook, readGrade, readLook } from './imageLooks'
import { isHarmonyScheme, parseColor, type HarmonyScheme } from './color'
import type { SavedLighting } from './native/lighting'
import { backdropFromRaster, readBackdrop, withoutBackdrop } from './native/backdrop'
import { RECENT_MORPHS } from './morphList'
import { defaultFaceSettings, readFaceSettings, type FaceSettings } from './faceCapture'

export const inTauri = isTauri()

export const LIBRARY_SORTS = ['name', 'newest', 'oldest'] as const
export type LibrarySort = (typeof LIBRARY_SORTS)[number]

/** When the renderer idles while the app is in the background (Preferences › Idle in the background). */
export const BACKGROUND_IDLES = ['off', 'minimized', 'unfocused'] as const
export type BackgroundIdle = (typeof BACKGROUND_IDLES)[number]

export interface Settings {
  dazLibraryRoot: string | null
  maxTextureSize: number
  /** DAZ textures from their source images instead of the BC7 cache (on the next load). */
  originalTextures: boolean
  lastDir: string | null
  /** Where product archives were last picked from; the Downloads folder until then. */
  lastInstallDir: string | null
  /** Where a garment's map was last picked from (the Wardrobe tab). */
  lastTextureDir: string | null
  /** RTX renderer: the still's bounce limit, and the moving view's when rtxMovingBounces is 0 (ptMaxDepth, up to 64). */
  rtxMaxBounces: number
  /** RTX renderer: bounce limit while the view moves, when below rtxMaxBounces; 0 = the same (ptMaxDepthDlss). */
  rtxMovingBounces: number
  /** RTX renderer: hair while the view moves: paths end at their fourth fibre (fast) or go on through the lock (full). */
  rtxMovingHair: 'fast' | 'full'
  /** RTX renderer: leaves, grass and other cut-outs while the view moves: a path off one may end at the camera's own hit (fast) or only from the bounce after (full) (ptCutoutRouletteFromDlss). */
  rtxMovingFoliage: 'fast' | 'full'
  /** RTX renderer: on DLSS's frames a far cut-out (a leaf, a blade of grass) is tested a cell of its map's texels about a pixel wide at a time, so it doesn't shimmer (ptCutoutCell 1; off: 0, each ray's own texel). */
  rtxSteadyLeaves: boolean
  /** RTX renderer: while the view moves, a path ends at the first surface after a rough bounce and takes that surface's light from a cache kept in the scene (ptRadianceCache). */
  rtxBounceCache: boolean
  /** RTX renderer: surfaces of clear glass a path passes before they count as bounces, a pane two (ptGlassBounces); 0 = each is a bounce. */
  rtxGlassBounces: number
  /** RTX renderer: when a still's pixels stop sampling: once converged, sooner (fast), never early (exact), or by rtxNoiseThreshold and rtxMinSamples (custom). */
  rtxStillQuality: 'fast' | 'balanced' | 'exact' | 'custom'
  /** RTX renderer, Still quality Custom: the noise a pixel stops at, in displayed brightness (ptAdaptiveThreshold; Balanced is 0.09, Fast 0.13). */
  rtxNoiseThreshold: number
  /** RTX renderer, Still quality Custom: the samples a pixel takes before it may stop (ptAdaptiveMin). */
  rtxMinSamples: number
  /** RTX renderer: seconds of tracing a still ends after, whatever its samples (ptTimeLimit); 0 = no limit. */
  rtxTimeLimit: number
  /** RTX renderer, Advanced: the still's clamp on bounced light, as a multiple of the usual level (ptClampStillScale); 0 = no clamp. */
  rtxStillClamp: number
  /** RTX renderer, Advanced: surfaces after a rough bounce drawn at least as rough as it, against fireflies (ptRegularize): the moving view alone, the still too, or never. */
  rtxGlossyFilter: 'moving' | 'always' | 'never'
  /** RTX renderer, Advanced: glowing surfaces picked by how near and bright they are (ptLightTree); off, by power alone. */
  rtxLightTree: boolean
  /** RTX renderer, Advanced: light samples a point of the still draws to keep the best of (ptLightCandidates); 1 = one, as traced. */
  rtxLightCandidates: number
  /** RTX renderer, Advanced: the still's sampling pattern (ptSampler): Sobol points, or plain random numbers. */
  rtxPattern: 'sobol' | 'random'
  /** RTX renderer, Advanced: which noise the still has (ptSeed); another number is another, equally good, pattern. */
  rtxSeed: number
  /** RTX renderer: leave DLSS for accumulation + the denoiser once the view is still. */
  rtxRefine: boolean
  /** RTX renderer: while the view stands, it keeps drawing moving frames as if it moved, never a still and never idle (liveWhenStill): the frame rate stays readable. */
  rtxLiveWhenStill: boolean
  /** RTX renderer: samples per pixel accumulated while refining (ptMaxSamples; one a frame at 1 spp). */
  rtxMaxFrames: number
  /**
   * RTX renderer: denoise the refined image with ray reconstruction, DLSS-RR over the image every 8 samples as it refines
   * and over the final one (rrStillEnable). On a dim club lit by candles the skin and fine texture kept their detail where
   * OIDN smoothed them (2026-11-07); OIDN and OptiX were taken out on 2026-11-09.
   */
  rtxDenoise: boolean
  /**
   * RTX renderer: Keep detail, 0 to 1. Pixels of the refined image whose samples have converged are shown as they are,
   * over the denoised image, and this says how converged (rrStillKeepNoise, KEEP_DETAIL_NOISE at 1): 0 is fully
   * denoised; 0.4, the default, kept the most true detail on every view measured (2026-11-11) and never made one worse;
   * toward 1 grain comes back where the samples are still noisy. It took the place of a share of the whole raw image
   * mixed back in (rrStillBlendMax, `rtxDenoiseBlend`, 2026-11-12), which brought the grain back everywhere with it.
   */
  rtxKeepDetail: number
  /** RTX renderer: DLSS Ray Reconstruction mode, which sets its input resolution: 1 = DLAA (full), 2 = Quality, 3 = Balanced, 4 = Performance, 5 = Ultra Performance. */
  rtxDlssQuality: number
  /** RTX renderer: DLSS Ray Reconstruction network, 0 = NGX default, 1 = preset D (transformer), 2 = preset E (latest transformer). */
  rtxDlssPreset: number
  /** RTX renderer: frame size cap in megapixels, 0 = the viewport's full device resolution. */
  rtxMaxPixels: number
  /** RTX renderer: skin as thin-walled scattering at the surface, Iray's volume under it, or a volume of measured human skin. */
  rtxSkinMode: 'thin' | 'volume' | 'measured'
  /** RTX renderer: Iray Uber glass with Thin Walled off refracts as a closed solid, as Iray renders it; off, every glass is a thin film. */
  rtxSolidGlass: boolean
  /** RTX renderer, Measured skin: lit from the front the skin comes back at its skin map (the walk's albedo fitted head-on); off, the map is its albedo averaged over directions, 6-15% darker face-on. */
  rtxSkinFaceOn: boolean
  /** RTX renderer: a lamp's or the sun's light on an iris is bent through the eye's tear film, which focuses it on the far side (the cornea's caustic); off, it goes straight. */
  rtxEyeCaustic: boolean
  /** A planet's grass casts shadows, its blades shading each other in the sun; off, the trees' shadows still fall on it and a meadow draws faster. */
  planetGrassShadows: boolean
  hdri: string | null
  /** The Light tab and the Render tab's shadow, ground, tone mapping and exposure choices; null until first changed. */
  lighting: SavedLighting | null
  /** The World tab: the land round the scene (native/backdrop.ts). A file from before it was its own has it in `lighting.raster`. */
  backdrop: BackdropOptions
  /** Viewport display (the viewport bar's Display). Stored by the Rust side as an opaque extra field. */
  view: ViewOptions
  /** The free view's lens and depth of field (Camera tab); camera props have their own. */
  camera: CameraOptions
  /** Last choices in the Export dialog. */
  exportImage: ExportImageSettings
  /** Times DAZ SubD geometry is subdivided when loaded: 0 draws the base mesh, 2 is what DAZ Studio renders. */
  subdivision: number
  /** Sidebar width in CSS pixels; the sidebar's edge drags. */
  sidebarWidth: number
  /** Bumped when a default changes for everyone: stored settings below it get the new default once. */
  settingsVersion: number
  /** Pieces and colors worn from the Library, newest first. */
  libraryRecent: { rel: string; color?: string; at: number }[]
  /** The Library's product order: by name, or by when the product came to the library. */
  librarySort: LibrarySort
  /** Colours picked last in any colour picker, '#rrggbb', newest first. */
  recentColors: string[]
  /** Morph dials starred in the Morphs tab, by channel name, across figures. */
  morphFavorites: string[]
  /** Morph dials changed from the Morphs tab, newest first (RECENT_MORPHS, morphList.ts). */
  morphRecent: string[]
  /** The viewport in HDR on a display Windows shows in HDR: highlights past SDR white (the renderer's presentHdr). */
  hdrDisplay: boolean
  /**
   * When the renderer idles at a frame a second (its streamBackground; native/background.ts): never, while
   * the window is minimized or hidden, or also while another window has the focus. A still that was
   * refining goes on once the window is back; an export keeps it awake.
   */
  idleInBackground: BackgroundIdle
  /** Gzip plain geometry and presets as packages are installed; DAZ Studio reads them either way. */
  compressInstalls: boolean
  /** A 3Delight-era item worn from the Library takes its installed Iray material preset, when one keeps its look. */
  autoIrayPresets: boolean
  /** The compressed texture cache's size cap, GB (texcache.rs `cap_from_setting`). */
  textureCacheGb: number
  /** A folder for the texture cache instead of beside the library; read when the app starts. */
  textureCacheDir: string | null
  /** The sidebar's tab the app opens on: the one in use when it closed. */
  sidebarTab: string
  /** Panel sections not as they start: the ids of those folded shut ("light.sun"), "+id" for one that starts shut and was opened (folds.ts). */
  folded: string[]
  /** Lighting set-ups saved from the Light tab's presets, in the order saved. */
  lightPresets: SavedLightPreset[]
  /** Looks saved from View › Look, in the order saved. */
  looks: ImageLook[]
  /** The colour every picker's Harmony matches, pinned there (the outfit, the hair); null: each picker's own colour. */
  harmonyAnchor: string | null
  /** The harmony the pickers show. */
  harmonyScheme: HarmonyScheme
  /** Pose › Face capture: its strength, smoothing and switches, and the person's relaxed face. */
  face: FaceSettings
  /** Play mode's eye: the view's exposure adapts to what the walker looks at, as an eye does (X while playing). */
  playEye: boolean
}

export const SETTINGS_VERSION = 10

/** How many recent colours the pickers keep. */
export const RECENT_COLORS = 12

export interface ExportImageSettings {
  /** 0 × 0 = the viewport's size. */
  width: number
  height: number
  /** EXR: the linear image before tone mapping, half floats (the renderer's saveExr). */
  format: 'png' | 'jpeg' | 'exr'
}

export const defaultSettings: Settings = {
  dazLibraryRoot: null,
  maxTextureSize: 4096,
  originalTextures: false,
  lastDir: null,
  lastInstallDir: null,
  lastTextureDir: null,
  rtxMaxBounces: 32,
  rtxMovingBounces: 8,
  rtxMovingHair: 'fast',
  rtxMovingFoliage: 'fast',
  rtxSteadyLeaves: true,
  rtxBounceCache: false,
  rtxGlassBounces: 8,
  rtxStillQuality: 'balanced',
  rtxNoiseThreshold: 0.09,
  rtxMinSamples: 128,
  rtxTimeLimit: 0,
  rtxStillClamp: 1,
  rtxGlossyFilter: 'moving',
  rtxLightTree: true,
  rtxLightCandidates: 1,
  rtxPattern: 'sobol',
  rtxSeed: 0,
  rtxRefine: true,
  rtxLiveWhenStill: false,
  rtxMaxFrames: 500,
  rtxDenoise: true,
  rtxKeepDetail: 0.4,
  rtxDlssQuality: 1,
  rtxDlssPreset: 3,
  rtxMaxPixels: 8.3,
  rtxSkinMode: 'measured',
  rtxSolidGlass: false,
  rtxSkinFaceOn: false,
  rtxEyeCaustic: true,
  planetGrassShadows: false,
  hdri: null,
  lighting: null,
  backdrop: defaultBackdrop,
  view: { ...defaultView },
  camera: { ...defaultCamera },
  exportImage: { width: 1920, height: 1080, format: 'png' },
  subdivision: 0,
  sidebarWidth: 400,
  settingsVersion: SETTINGS_VERSION,
  libraryRecent: [],
  librarySort: 'name',
  recentColors: [],
  morphFavorites: [],
  morphRecent: [],
  hdrDisplay: true,
  idleInBackground: 'unfocused',
  compressInstalls: true,
  autoIrayPresets: true,
  textureCacheGb: 20,
  textureCacheDir: null,
  sidebarTab: 'scene',
  folded: [],
  lightPresets: [],
  looks: [],
  harmonyAnchor: null,
  harmonyScheme: 'complementary',
  face: defaultFaceSettings,
  playEye: true,
}

/** The old DLSS input sizes (minimum, optimal, full) as the DLSS modes NGX sizes the same: Performance, Quality, DLAA. */
const DLSS_INPUT_TO_QUALITY: Record<number, number> = { 0: 4, 1: 2, 2: 1 }

/**
 * Stored settings over the defaults; nested groups merge field by field, so new fields get
 * defaults. A stored file saves every field, so a default that changes for everyone reaches
 * existing files through `settingsVersion`: below 2, "Keep detail" (then a share of the raw image, `rtxDenoiseBlend`, dropped since) was 0 (fully denoised);
 * version 3 (one day, 2026-10-21) moved the RTX skin default to the surface model while the
 * volume walk was broken; version 4 moves it back now that the walk is fixed. Version 5 adds
 * `compressInstalls`, which a missing field already defaults to. Version 6 makes measured skin
 * the RTX default: a file still on the Iray volume moves to it. Version 7 made figures on the GPU
 * the default, which is now the only path (docs/gpu-figures-plan.md F5). Version 8 names the DLSS
 * input by DLSS's modes (`rtxDlssQuality`): the old `rtxDlssInput` (0 minimum, 1 optimal, 2 full)
 * moves to the mode with the same size. Version 9 made ray reconstruction the still's denoiser; since OIDN and OptiX
 * were taken out (2026-11-09) it is the only one, and the stored `rtxDenoiser` is dropped. Version 10 gives the still 32 bounces and
 * the moving view 8: a file on the old 8 moves to 32, and if its moving view took the same, it keeps its 8; any
 * other bounce limit was chosen and stays.
 */
/**
 * The stored view over the defaults, without what is no longer a setting (2026-11-10): `hover`
 * (holding Ctrl outlines instead) and `select` (a click always selects; the camera takes Alt).
 */
function storedView(stored: Partial<ViewOptions> | undefined): ViewOptions {
  const { hover: _hover, select: _select, ...kept } = (stored ?? {}) as Partial<ViewOptions> & { hover?: unknown; select?: unknown }
  return { ...defaultView, ...kept }
}

export function withDefaults(stored: Partial<Settings>): Settings {
  const d = defaultSettings
  const version = stored.settingsVersion ?? 1
  const migrated: Partial<Settings> = {}
  if (version === 3 && stored.rtxSkinMode === 'thin') migrated.rtxSkinMode = d.rtxSkinMode
  if (version < 6 && (stored.rtxSkinMode === 'volume' || migrated.rtxSkinMode === 'volume')) migrated.rtxSkinMode = d.rtxSkinMode
  // the old fields are not saved again: exposure moved into the lighting (storedLighting), the DLSS input into its mode,
  // figures on the GPU, DAZ's skinning and DAZ's order are no longer switches, light reuse is hidden (2026-11-05: no
  // difference to see on Casino Strip at night, its moving frame 30 to 40 ms), ray reconstruction is the one denoiser,
  // and a still refines by accumulation alone (2026-11-10: the DLSS refine, with its samples a frame, improved nothing
  // to see; a file on it refines by accumulation)
  const {
    exposure: _exposure,
    rtxDlssInput,
    figureGpuRefine: _figureGpuRefine,
    figureDazSkinning: _figureDazSkinning,
    figureDazOrder: _figureDazOrder,
    rtxLightReuse: _rtxLightReuse,
    rtxDenoiser: _rtxDenoiser,
    rtxRefineMode: _rtxRefineMode,
    rtxDlssStillSamples: _rtxDlssStillSamples,
    rtxDenoiseBlend: _rtxDenoiseBlend,
    ...kept
  } = stored as Partial<Settings> & {
    exposure?: unknown
    rtxDlssInput?: unknown
    figureGpuRefine?: unknown
    figureDazSkinning?: unknown
    figureDazOrder?: unknown
    rtxLightReuse?: unknown
    rtxDenoiser?: unknown
    rtxRefineMode?: unknown
    rtxDlssStillSamples?: unknown
    rtxDenoiseBlend?: unknown
  }
  if (version < 10 && stored.rtxMaxBounces === 8) {
    migrated.rtxMaxBounces = d.rtxMaxBounces
    if (!stored.rtxMovingBounces) migrated.rtxMovingBounces = 8
  }
  if (version < 8 && typeof rtxDlssInput === 'number') migrated.rtxDlssQuality = DLSS_INPUT_TO_QUALITY[rtxDlssInput] ?? d.rtxDlssQuality
  return {
    ...d,
    ...kept,
    ...migrated,
    view: storedView(stored.view),
    camera: { ...d.camera, ...stored.camera },
    lighting: storedLighting(stored),
    // its own, else as a file from before the World tab has it, among the lighting's raster options
    backdrop: readBackdrop(stored.backdrop ?? backdropFromRaster(stored.lighting?.raster)),
    exportImage: { ...d.exportImage, ...stored.exportImage },
    settingsVersion: SETTINGS_VERSION,
    libraryRecent: Array.isArray(stored.libraryRecent) ? stored.libraryRecent.filter((e) => e && typeof e.rel === 'string') : [],
    librarySort: LIBRARY_SORTS.includes(stored.librarySort as LibrarySort) ? (stored.librarySort as LibrarySort) : d.librarySort,
    idleInBackground: BACKGROUND_IDLES.includes(stored.idleInBackground as BackgroundIdle) ? (stored.idleInBackground as BackgroundIdle) : d.idleInBackground,
    playEye: typeof stored.playEye === 'boolean' ? stored.playEye : d.playEye,
    recentColors: Array.isArray(stored.recentColors) ? stored.recentColors.filter((c) => typeof c === 'string' && /^#[0-9a-f]{6}$/i.test(c)).slice(0, RECENT_COLORS) : [],
    textureCacheGb: typeof stored.textureCacheGb === 'number' && Number.isFinite(stored.textureCacheGb) && stored.textureCacheGb > 0 ? stored.textureCacheGb : d.textureCacheGb,
    textureCacheDir: typeof stored.textureCacheDir === 'string' && stored.textureCacheDir.trim() ? stored.textureCacheDir : null,
    lastTextureDir: typeof stored.lastTextureDir === 'string' && stored.lastTextureDir.trim() ? stored.lastTextureDir : null,
    morphFavorites: Array.isArray(stored.morphFavorites) ? [...new Set(stored.morphFavorites.filter((n) => typeof n === 'string'))] : [],
    morphRecent: Array.isArray(stored.morphRecent) ? [...new Set(stored.morphRecent.filter((n) => typeof n === 'string'))].slice(0, RECENT_MORPHS) : [],
    lightPresets: storedPresets(stored.lightPresets),
    harmonyAnchor: typeof stored.harmonyAnchor === 'string' ? parseColor(stored.harmonyAnchor) : null,
    harmonyScheme: isHarmonyScheme(stored.harmonyScheme) ? stored.harmonyScheme : d.harmonyScheme,
    looks: Array.isArray(stored.looks) ? stored.looks.map(readLook).filter((l): l is ImageLook => l !== null && !!l.name.trim()) : [],
    face: readFaceSettings(stored.face),
  }
}

/** The saved lighting presets that can be read; one saved before a lighting value was added takes its default. */
function storedPresets(stored: unknown): SavedLightPreset[] {
  if (!Array.isArray(stored)) return []
  return stored
    .filter((p) => p && typeof p.id === 'string' && typeof p.name === 'string' && p.name.trim() && p.lighting && typeof p.lighting === 'object')
    .map((p) => ({ id: p.id, name: p.name, hdri: typeof p.hdri === 'string' ? p.hdri : null, lighting: lookOf(cloudsFromBefore({ ...defaultLighting, ...p.lighting })) }))
}

/**
 * The saved lighting. A file from before it was saved kept only the exposure, as a field of its
 * own (`exposure`, which the lighting's raster exposure has replaced): it moves in there.
 */
/** The sliders a look folds into, those of them a stored raster has. */
function pick(R: Partial<RasterOptions>) {
  const out: Partial<Pick<RasterOptions, 'tint' | 'contrast' | 'saturation' | 'vignette'>> = {}
  for (const k of ['tint', 'contrast', 'saturation', 'vignette'] as const) if (typeof R[k] === 'number' && Number.isFinite(R[k])) out[k] = R[k]
  return out as Pick<RasterOptions, 'tint' | 'contrast' | 'saturation' | 'vignette'>
}

function storedLighting(stored: Partial<Settings>): SavedLighting | null {
  if (stored.lighting && typeof stored.lighting === 'object') {
    // (the backdrop was once saved among them: it is the settings' own now)
    const raster = withoutBackdrop({ ...stored.lighting.raster })
    // the grade as the renderer takes it: a bad one would have it refuse the whole lighting. One saved
    // before looks were the sliders' has a look over them at a strength: it folds into them
    if ('grade' in raster) raster.grade = readGrade(raster.grade)
    const old = raster as Partial<RasterOptions> & { look?: unknown; lookStrength?: unknown }
    if ('look' in old || 'lookStrength' in old) {
      const look = readLook(old.look)
      const strength = typeof old.lookStrength === 'number' && Number.isFinite(old.lookStrength) ? Math.min(1, Math.max(0, old.lookStrength)) : 1
      delete old.look
      delete old.lookStrength
      if (look) Object.assign(raster, foldLook({ ...pick(defaultRaster), ...pick(raster) }, look, strength))
    }
    return { light: cloudsFromBefore({ ...stored.lighting.light }), raster }
  }
  const exposure = (stored as { exposure?: unknown }).exposure
  return typeof exposure === 'number' && Number.isFinite(exposure) && exposure !== 1 ? { light: {}, raster: { exposure } } : null
}

export interface DirEntry {
  name: string
  isDir: boolean
  size: number
}

/** What a library file's product metadata (Runtime/Support/*.dsx) says it is. */
export interface AssetMeta {
  /** e.g. "Follower/Wardrobe/Shirt", "Preset/Materials/MDL". */
  contentType?: string
  categories?: string[]
  /** What it applies to; for a material preset, the item it recolors. */
  compatibilities?: string[]
  /** The name other assets use for this one in their compatibilities. */
  compatibilityBase?: string
  product?: string
  artist?: string
}

/** What a .duf's whole body says (metadata.rs `DufFacts`). */
export interface DufFacts {
  /** `asset_info.type`, e.g. "wearable", "preset_material". */
  ty?: string
  /** `asset_info.contributor.author`. */
  author?: string
  /** `.dsf` files it refers to ("data/Vendor/Item/Item.dsf"), the most referred to first. */
  refs?: string[]
  /** Material surfaces a preset sets, lowercase. */
  surfaces?: string[]
  /** Nodes a hierarchical preset addresses, lowercase ("genesis9", "top_3491"). */
  nodes?: string[]
}

/** The presentation of the asset a loadable loads: what its vendor says it is. */
export interface DsfFacts {
  /** e.g. "Follower/Wardrobe/Footwear", "Prop"; the vocabulary of `AssetMeta.contentType`. */
  ty?: string
  label?: string
  /** e.g. "/Genesis 9/Base". */
  preferredBase?: string
  /** The geometry's material surfaces, lowercase, for colors that name no file. */
  surfaces?: string[]
}

/** What is known about a .duf beyond its path: its product metadata, what the file says, and what the asset it loads is. */
export interface Described {
  meta?: AssetMeta
  /** `asset_info.type`, e.g. "wearable", "preset_material"; only for files without `meta`. */
  dufType?: string
  /** Body facts, for files read whole (the installed library). */
  duf?: DufFacts
  /** For a loadable no product gives a content type. */
  dsf?: DsfFacts
}

export interface LibraryItem extends Described {
  rel: string
  name: string
  thumb: string | null
  category: string
  /** When the file came to the disk, ms since 1970; absent in a scan saved before it was kept. */
  added?: number
}

export interface AssetItem extends Described {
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
  /** Bytes on disk, as placed or last compacted; 0 when not yet known. */
  bytes: number
  /** The package's .duf files. */
  items: AssetItem[]
}

/** What compacting the library did (compress.rs). */
export interface CompactSummary {
  compressed: number
  before: number
  after: number
  linked: number
  linkedBytes: number
  skipped: string[]
}

export interface InstallSummary {
  installed: { id: string; name: string; files: number }[]
  skipped: string[]
  alreadyInstalled: string[]
  /** The inputs the already-installed packages came from: what a reinstall is given again. */
  alreadyInstalledPaths: string[]
  /** Packages installed over another version of themselves. */
  updated?: string[]
  warnings: string[]
  failed: string[]
  /** Cancel stopped it; what was placed before stays installed. */
  cancelled?: boolean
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
export const scanLibrary = (path: string) => invoke<LibraryItem[]>('scan_library', { path })
/** The saved library index. A part is missing when its folder or package records have changed. */
export const libraryCached = (dazRoot: string | null) => invoke<{ installed: AssetPackage[] | null; daz: LibraryItem[] | null }>('library_cached', { dazRoot })
export const assetsDir = () => invoke<string>('assets_dir')
/**
 * The Library's saved overrides (libraryOverrides.ts): `value` null when there are none, and
 * `setAside` what became of a file that wasn't JSON (kept aside, so starting afresh loses nothing).
 */
export const libraryOverrides = () => (inTauri ? invoke<OverridesRead>('library_overrides') : Promise.resolve<OverridesRead>({ value: null, setAside: null }))
export interface OverridesRead {
  value: unknown
  setAside: string | null
}
export const setLibraryOverrides = (value: unknown) => (inTauri ? invoke<void>('set_library_overrides', { value }) : Promise.resolve())
export const assetPackages = () => invoke<AssetPackage[]>('assets_packages')
export const uninstallAsset = (id: string) => invoke<void>('assets_uninstall', { id })
/** Compressed texture cache: entries, bytes on disk and the folder. */
export const textureCacheInfo = () => invoke<{ files: number; bytes: number; dir: string }>('texture_cache_info')
export const clearTextureCache = () => invoke<void>('texture_cache_clear')
/** The cache's size cap, GB: applied now, trimming the cache when lowered. */
export const setTextureCacheCap = (gb: number) => invoke<void>('texture_cache_set_cap', { gb })
/** The renderer's shader cache (its `--cacheDir`): compiled SPIR-V and the pipeline cache. */
export const shaderCacheInfo = () => invoke<{ files: number; bytes: number }>('shader_cache_info')
/** Deletes the renderer's shader cache; rejected while the renderer runs. */
export const clearShaderCache = () => invoke<void>('shader_cache_clear')
/** Per package id, the library files it references that none of `dirs` has. */
export const missingAssetDeps = (dirs: string[]) => invoke<Record<string, string[]>>('assets_missing', { dirs })

/** A picture's size as `images_info` reads it from the file's header. */
export interface ImageInfo {
  width: number
  height: number
  /** On disk. */
  bytes: number
  /** "png", "jpeg", "tiff"... */
  format: string
}

/**
 * Makes an image on disk a library path the renderer can load: a file inside mounted root `rootId`
 * gives its path there; any other is copied into the assets library (a folder per content hash) and
 * gives that copy's, "/Runtime/Textures/FigureViewer/User/<hash>/<name>".
 */
export const importTexture = (path: string, rootId?: string) => invoke<string>('import_texture', { path, rootId: rootId ?? null })
/** The sizes of library images under mounted root `rootId`, null for one that can't be read. */
export const imagesInfo = (rootId: string, rels: string[]) => invoke<(ImageInfo | null)[]>('images_info', { rootId, rels })
/** Makes the built-in fabric maps and previews (fabrics.ts) when they are missing. */
export const ensureFabrics = () => invoke<void>('ensure_fabrics')

/** Installs archives or folders into the assets library; `onLine` gets each progress step. */
export function installAssets(paths: string[], force: boolean, onLine: (line: string) => void) {
  const onProgress = new Channel<string>()
  onProgress.onmessage = onLine
  return invoke<InstallSummary>('assets_install', { paths, force, onProgress })
}

/** Stops the install that is running (its extraction is killed); it answers with what it got done. */
export const cancelInstall = () => invoke<void>('assets_install_cancel')

/** The backdrop's plants (backdrop_kit.rs; native/backdropKit.svelte.ts): whether the kit folder holds them, and where it is. */
export interface BackdropKitStatus {
  ready: boolean
  /** The folder holds an older build's kit: a download brings it up to date, fetching only what it lacks. */
  stale?: boolean
  /** It holds Mature woods' grown firs too. */
  mature?: boolean
  dir: string
}

/** A download's progress: bytes of the total (0 before it is known), and the file or step it is at. */
export interface BackdropKitProgress {
  done: number
  total: number
  step: string
}

/** The folder of the catalogue a planet settles itself from (places.json and its models), when there is one. */
export const placesDir = () => (inTauri ? invoke<string | null>('places_dir') : Promise.resolve<string | null>(null))

/** The planets an author made (resources/planets: <id>.json each, with the name each gives itself), and the folder they are in. */
export type PlanetFiles = { dir: string; planets: { id: string; name: string }[] }
export const planetFiles = () => (inTauri ? invoke<PlanetFiles | null>('planet_files') : Promise.resolve<PlanetFiles | null>(null))

export const backdropKitStatus = () => (inTauri ? invoke<BackdropKitStatus>('backdrop_kit_status') : Promise.resolve<BackdropKitStatus>({ ready: false, dir: '' }))

/** Downloads the backdrop's plants from Poly Haven into the kit folder, Mature woods' too with `mature`
 * (or when the folder held them); answers its status when all are there. */
export function downloadBackdropKit(onProgress: (p: BackdropKitProgress) => void, mature = false) {
  const channel = new Channel<BackdropKitProgress>()
  channel.onmessage = onProgress
  return invoke<BackdropKitStatus>('backdrop_kit_download', { mature, onProgress: channel })
}

/** Stops that download: it fails with "Cancelled", and what it fetched stays for the next. */
export const cancelBackdropKit = () => invoke<void>('backdrop_kit_cancel')

/** Gzips the installed packages' plain geometry in place and, with `link`, makes duplicate files one. */
export function compactAssets(link: boolean, onLine: (line: string) => void) {
  const onProgress = new Channel<string>()
  onProgress.onmessage = onLine
  return invoke<CompactSummary>('assets_compact', { link, onProgress })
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

export function encodeRel(rel: string): string {
  return rel
    .replace(/\\/g, '/')
    .split('/')
    .filter((s) => s.length > 0)
    .map(encodeURIComponent)
    .join('/')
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
export class FolderSource {
  private constructor(
    readonly dirs: string[],
    readonly rootId: string,
  ) {}

  get dir() {
    return this.dirs[0]
  }

  static async mount(dir: string): Promise<FolderSource> {
    return new FolderSource([normDir(dir)], await mountRoot(dir))
  }

  /** Mounts several folders as one; missing folders are skipped, but at least one must exist. */
  static async mountAll(dirs: string[]): Promise<FolderSource> {
    return new FolderSource(dirs.map(normDir), await mountRoots(dirs))
  }

  /** With `size`, a picture comes back as a thumbnail fitting that many pixels (thumbs.rs). */
  url(rel: string, size?: number): string {
    return `${protocolBase()}/${this.rootId}/${encodeRel(rel)}${size ? `?s=${size}` : ''}`
  }
}

/** The side of the thumbnails the Library's cards and swatches show; DAZ's own 91 px ones pass through. */
export const THUMB_SIZE = 256
