// User-level operations: open a file, load dropped files, pick an HDRI, set up the DAZ library.

import { open, save } from '@tauri-apps/plugin-dialog'
import { invoke } from '@tauri-apps/api/core'
import { app } from './state/app.svelte'
import { native } from './state/native.svelte'
import {
  inTauri,
  FolderSource,
  FileMapSource,
  UrlSource,
  listDir,
  splitPath,
  extOf,
  samplesDir,
  assetsDir,
  installAssets,
  textureCacheBase,
  gpuMemory,
  type AssetSource,
} from './ipc'
import { setTextureBudget } from './viewer/TextureStreamer'
import { loadModel, MODEL_EXTENSIONS, type LoadedModel, type ModelSource } from './loaders'
import { parseScene, serializeScene, SCENE_EXTENSION, type SceneFile } from './scene/sceneFile'
import type { Viewer } from './viewer/Viewer'
import { PresetFileError, type EnvironmentPreset } from './loaders/dson/presets'
import { isWearable } from './loaders/dson/figure'
import { DsonStore, clearDsonCache } from './loaders/dson/parse'
import { clearListings } from './loaders/dson/listing'
import { postLoadAddons } from './loaders/dson/addons'
import { Wardrobe, type LoadEnv, type WornItem } from './wardrobe/Wardrobe'
import { edits, type Edit } from './state/edits'
import type { Object3D } from 'three/webgpu'
import type { PoseRig } from './pose/PoseRig'
import { exportScene } from './rtx/export'
import { rtx } from './rtx/rtx.svelte'
import { LoadTimer } from './perf'
import { LoadQueue, type LoadKind } from './loadQueue'
import { batched } from './batch'
import { disposeObject } from './viewer/Textures'

const HDRI_EXTENSIONS = ['hdr', 'exr']
export const ARCHIVE_EXTENSIONS = ['zip', 'rar', '7z']

let librarySource: FolderSource | null = null
let libraryTextures: FolderSource | null = null
let libraryKey = ''
let assetsLibrary: Promise<string | null> | null = null

/** The installed-assets library folder (`assets/daz` in the repo), or null outside Tauri. */
export function getAssetsDir(): Promise<string | null> {
  if (!inTauri) return Promise.resolve(null)
  assetsLibrary ??= assetsDir().catch((e) => {
    console.warn('assets folder unavailable', e)
    return null
  })
  return assetsLibrary
}

/** Content folders DAZ files resolve against, in search order: installed assets, then the DAZ library. */
export async function contentDirs(): Promise<string[]> {
  const dirs = [await getAssetsDir(), app.settings.dazLibraryRoot].filter((d): d is string => !!d).map((d) => d.replace(/\\/g, '/').replace(/\/$/, ''))
  return dirs.filter((d, i) => dirs.findIndex((x) => x.toLowerCase() === d.toLowerCase()) === i)
}

/** Forces the next `getLibrary` to remount and reindex, after installs change the files. */
/** Installed or removed content: what loads kept of the old library is dropped. */
function contentChanged() {
  clearDsonCache()
  clearListings()
}

function libraryChanged() {
  libraryKey = ''
}

/** Every content folder as one asset source, mounted and texture-indexed once per session. */
export async function getLibrary(): Promise<{ root: FolderSource; textures: FolderSource | null } | null> {
  if (!inTauri) return null
  const dirs = await contentDirs()
  if (!dirs.length) return null
  const key = dirs.join('|')
  if (libraryKey !== key || !librarySource) {
    const refresh = librarySource !== null
    librarySource = await FolderSource.mountAll(dirs)
    libraryTextures = null
    libraryKey = key
    try {
      const tex = await FolderSource.mountAll(dirs.map((d) => `${d}/Runtime/Textures`))
      app.busy = 'Indexing DAZ library textures'
      await tex.indexImages(refresh)
      libraryTextures = tex
    } catch {
      libraryTextures = null
    }
  }
  return { root: librarySource, textures: libraryTextures }
}

// ------------------------------------------------------------ asset installer

/** Installs product archives or folders into the assets library, reporting progress in `app.install`. */
export async function installArchives(paths: string[], force = false) {
  if (!paths.length) return
  if (app.install?.running) {
    app.notify('An install is already running', 'warn')
    return
  }
  app.openLibrary()
  app.install = { running: true, lines: [], summary: null }
  // read it back: the store wraps it in a reactive proxy, and the UI only sees changes made through that
  const state = app.install
  try {
    state.summary = await installAssets(paths, force, (line) => {
      state.lines.push(line)
      if (state.lines.length > 300) state.lines.splice(0, state.lines.length - 300)
    })
    const n = state.summary.installed.length
    if (n) app.notify(`Installed ${n} package${n === 1 ? '' : 's'}`)
  } catch (e) {
    app.notify(`Install failed: ${(e as Error).message ?? e}`, 'error', 12000)
  } finally {
    state.running = false
    libraryChanged()
    contentChanged()
    app.assetsVersion++
  }
}

export async function pickArchivesToInstall() {
  const picked = await open({
    multiple: true,
    title: 'Install product archives',
    filters: [{ name: 'Archives', extensions: ARCHIVE_EXTENSIONS }],
  })
  if (Array.isArray(picked)) await installArchives(picked)
  else if (typeof picked === 'string') await installArchives([picked])
}

export async function pickFolderToInstall() {
  const picked = await open({ directory: true, title: 'Install a folder of archives or a DAZ library folder' })
  if (typeof picked === 'string') await installArchives([picked])
}

/** Call after uninstalling so loads stop seeing the removed files. */
export function assetsChanged() {
  libraryChanged()
  contentChanged()
  app.assetsVersion++
}

/** Walks up from a .duf/.dsf to the folder holding `data/`, i.e. the content library root. */
async function inferLibraryRoot(filePath: string): Promise<string | null> {
  let { dir } = splitPath(filePath)
  for (let i = 0; i < 8 && dir.includes('/'); i++) {
    try {
      const entries = await listDir(dir)
      if (entries.some((e) => e.isDir && e.name.toLowerCase() === 'data')) return dir
    } catch {
      return null
    }
    dir = splitPath(dir).dir
  }
  return null
}

export interface OpenOptions {
  /** Open a wearable on its own instead of putting it on the loaded figure. */
  replace?: boolean
  /** The content library a .duf belongs to, when it can't be found by walking up from the file (a scene file remembers it). */
  libraryRoot?: string | null
}

/** The library folder a DAZ figure's clothing lives under, e.g. "Genesis 9" for People/Genesis 9/... */
function figureFolderOf(rel: string): string {
  const parts = rel.replace(/\\/g, '/').split('/')
  return parts[0]?.toLowerCase() === 'people' && parts.length > 2 ? parts[1] : ''
}

/** The options every load takes besides the file: the viewer, texture settings and content folders. */
/**
 * Model loads run one at a time (loadQueue.ts): whatever loads, wears or scene files are asked
 * for while one is running waits its turn, and one that replaces the model cancels the others.
 * The busy overlay clears when the last of them is done.
 */
const loads = new LoadQueue(() => {
  app.busy = null
})

/** Clears the busy overlay unless a load is still running or waiting (which will clear it). */
function clearBusy() {
  if (loads.idle) app.busy = null
}

/** Whether a .duf opened on its own replaces the model: unless it turns out to be a wearable, which is added to it. */
const kindOf = (rel: string, opts: OpenOptions): LoadKind => (opts.replace || !/\.duf$/i.test(rel) ? 'replace' : 'add')

async function loadEnv(viewer: Viewer, source: AssetSource, extraFallbacks: AssetSource[] = [], library: AssetSource | null = null, timer?: LoadTimer, signal?: AbortSignal): Promise<LoadEnv> {
  const lib = await getLibrary()
  signal?.throwIfAborted()
  timer?.mark('library')
  const fallbacks = [...extraFallbacks]
  if (lib?.textures) fallbacks.push(lib.textures)
  const root = library ?? lib?.root ?? null
  return {
    source,
    fallbacks,
    maxTextureSize: app.settings.maxTextureSize,
    subdivision: app.settings.subdivision,
    // BC7 needs the GPU feature; three requests every feature the adapter has
    textureCache: app.settings.textureCache && viewer.renderer.hasFeature('texture-compression-bc') ? ((await textureCacheBase()) ?? undefined) : undefined,
    renderer: viewer.renderer,
    library: root,
    store: new DsonStore(root ?? source, timer),
    // a cancelled load's last words must not replace the next one's
    onProgress: (m) => {
      if (!signal?.aborted) app.busy = m
    },
    timer,
    signal,
  }
}

/** Morph files that failed to load, announced once per burst: a broken pack fails dozens at once. */
const morphErrors = batched<[string, unknown]>(600, (failed) => {
  const reason = (err: unknown) => (err as Error).message ?? String(err)
  for (const [name, err] of failed) console.warn(`Morph ${name}: ${reason(err)}`)
  if (failed.length === 1) return app.notify(`Morph ${failed[0][0]}: ${reason(failed[0][1])}`, 'warn')
  const names = failed.slice(0, 3).map(([name]) => name).join(', ')
  app.notify(`${failed.length} morphs failed to load (${names}${failed.length > 3 ? ', …' : ''}); see the console for each`, 'warn', 9000)
})

/** Opens `rel` from `source`, in its turn (see `loads`). */
function runLoad(source: AssetSource, rel: string, extraFallbacks: AssetSource[] = [], library: AssetSource | null = null, opts: OpenOptions = {}, origin: ModelSource | null = null) {
  return loads.run(kindOf(rel, opts), (signal) => loadNow(signal, source, rel, extraFallbacks, library, opts, origin))
}

/** The load itself, for code that already holds its turn. Stops quietly when `signal` aborts. */
async function loadNow(signal: AbortSignal, source: AssetSource, rel: string, extraFallbacks: AssetSource[] = [], library: AssetSource | null = null, opts: OpenOptions = {}, origin: ModelSource | null = null) {
  const viewer = app.viewer
  if (!viewer) return
  app.busy = `Loading ${rel.split('/').pop()}`
  const timer = new LoadTimer(rel.split('/').pop() ?? rel)
  let env: LoadEnv | null = null
  try {
    env = await loadEnv(viewer, source, extraFallbacks, library, timer, signal)
    // clothing, hair and anatomy go on the figure that is loaded, as in DAZ Studio
    const wardrobe = app.model?.wardrobe
    if (wardrobe && !opts.replace && /\.duf$/i.test(rel)) {
      const doc = await (env.store ?? new DsonStore(env.library ?? source)).load(rel.replace(/^\/+/, '')).catch(() => null)
      signal.throwIfAborted()
      if (doc && isWearable(doc)) {
        const { textures } = await wearItem(wardrobe, rel, { ...env, source: env.library ?? source })
        // a wear is timed like a load, through its first frame (new materials compile there)
        timer.mark('worn')
        timeShown(timer, textures)
        return
      }
    }
    const model = await loadModel({ ...env, rel })
    // replaced while it loaded: it never reaches the viewer, and what it built goes
    if (signal.aborted) {
      disposeObject(model.root)
      signal.throwIfAborted()
    }
    if (origin) model.source = origin
    if (model.dson?.figure) model.wardrobe = new Wardrobe(model, model.dson.figure, figureFolderOf(rel))
    viewer.setModel(model)
    timer.mark('set model')
    // started before the summary can end, so the `add-ons` stage is part of it
    const addons = model.wardrobe && /\.duf$/i.test(rel) ? wearPostLoadAddons(model.wardrobe, rel, env) : undefined
    timeShown(timer, model.textures, addons)
    void model.textures.then((late) => notifyWarnings(late, 4))
    model.morphs.onListChange = () => app.bump()
    // one notice for the morphs that failed together, details in the console
    model.morphs.onError = (name, err) => morphErrors([name, err])
    if (model.rig) model.rig.onBusy = (m) => (app.busy = m)
    app.model = model
    app.selected = null
    app.bump()
    if (model.isDazFigure) app.notify('DAZ figure detected: skin, eye and hair presets applied')
    // Iray "Scene Only": the scene lights itself (a night interior)
    if (model.lighting?.environmentMode === 3) app.notify(`${model.name} lights itself, as set in DAZ Studio: path tracing and RTX render it without the environment and sun.`, 'info', 9000)
    notifyWarnings(model.warnings, 6)
    if (addons) await addons
  } catch (e) {
    // cancelled: another load replaced this one, which has nothing to report
    if (signal.aborted) return
    if (e instanceof PresetFileError) {
      const name = rel.split('/').pop()!.replace(/\.duf$/i, '')
      const wardrobe = app.model?.wardrobe
      if (e.preset.environment) await applyEnvironmentPreset(library ?? source, name, e.preset.environment)
      else if (wardrobe && env && e.doc && ITEM_PRESETS.has(e.preset.kind)) await applyItemPreset(wardrobe, name, e.doc, e.file, env, e.preset.kind)
      else if (e.preset.kind === 'pose preset' && e.doc) applyPosePreset(name, e.doc)
      else if (ITEM_PRESETS.has(e.preset.kind)) app.notify(`${name} is a DAZ ${e.preset.kind}. Load a DAZ figure first, then open it to apply it to the figure or what it wears.`, 'warn', 9000)
      else app.notify(`${name} is a DAZ ${e.preset.kind}. The viewer opens figures, clothing, hair and props, and applies lighting, pose, material and shape presets; ${e.preset.kind}s aren't supported yet.`, 'warn', 9000)
      return
    }
    console.error(e)
    app.notify(`Could not load ${rel}: ${(e as Error).message ?? e}`, 'error', 12000)
  }
}

// ------------------------------------------------------------ wardrobe

/** Presets the wardrobe applies to the figure or the item they were made for. */
const ITEM_PRESETS = new Set(['material preset', 'shape preset', 'property preset', 'pose preset'])

/**
 * Ends a load's timing once it is on screen and its textures have arrived, which now come after
 * the first frame (the model shows with placeholders): "first frame" is what the user waited for,
 * "textures" when it is fully dressed. The first frame uploads textures and compiles every
 * material's pipeline. `until` holds the summary open (post-load add-ons) so a stage marked
 * while they run is still in it; a mark after `end()` would be dropped. Textures are still
 * marked when they arrive, not folded into that later stage.
 */
function timeShown(timer: LoadTimer, textures: Promise<unknown> | undefined, until?: Promise<unknown>) {
  const frame = new Promise<void>((resolve) =>
    requestAnimationFrame(() =>
      requestAnimationFrame(() => {
        timer.mark('first frame')
        resolve()
      }),
    ),
  )
  const dressed = Promise.all([frame, textures]).finally(() => {
    if (textures) timer.mark('textures')
  })
  // rejections are reported by the await in loadNow; this chain only ends the summary
  void Promise.all([dressed.catch(() => {}), until?.catch(() => {})]).finally(() => timer.end())
}

/** Shows up to `max` warnings and logs them all. */
function notifyWarnings(warnings: string[], max: number) {
  for (const w of warnings.slice(0, max)) app.notify(w, 'warn', 8000)
  if (warnings.length > max) app.notify(`${warnings.length - max} more warnings in the console`, 'warn', 8000)
  warnings.forEach((w) => console.warn(w))
}

/** After items went on or came off, or got new materials: renderers, selection and panels catch up. */
function wardrobeChanged(changes?: Edit[]) {
  app.viewer?.sceneChanged(changes)
  let top: Object3D | null = app.selected
  while (top?.parent) top = top.parent
  if (app.selected && top !== app.viewer?.scene) app.selected = null
  app.bump()
}

/**
 * Puts on the add-ons a figure file leaves to DAZ Studio's post-load script (Genesis 9's eyes,
 * mouth, eyelashes and tear), then applies their presets, each once. An add-on the file already
 * has is left alone.
 */
export async function wearPostLoadAddons(wardrobe: Wardrobe, rel: string, env: LoadEnv) {
  const library = env.library ?? env.source
  const store = env.store ?? new DsonStore(library)
  const addons = postLoadAddons(await store.load(rel.replace(/^\/+/, '')).catch(() => null))
  if (!addons.length) return
  // The figure's timer stays out of the wear. loadDson marks `read file` and `build nodes` on
  // the timer it is given, and this store adds parse time to whichever timer started the fetch.
  // Each add-on times itself; the figure records one `add-ons` stage for the whole pass.
  const wearEnv = { ...env, source: library, store }
  for (const a of addons) {
    env.signal?.throwIfAborted()
    if (a.name && wardrobe.items.some((i) => i.nodeNames.has(a.name))) continue
    app.busy = `Putting on ${a.name || a.file.split('/').pop()}`
    const timer = new LoadTimer(a.file.split('/').pop() ?? a.file)
    const restore = store.timeOn(timer)
    try {
      const r = await wardrobe.wear(a.file, { ...wearEnv, timer })
      r.warnings.forEach((w) => console.warn(w))
      void r.textures.then((late) => late.forEach((w) => console.warn(w)))
    } catch (e) {
      env.signal?.throwIfAborted()
      console.warn(`[addons] ${a.file}:`, e)
      app.notify(`Could not put on ${a.name || a.file}: ${(e as Error).message ?? e}`, 'warn', 8000)
    } finally {
      restore()
      timer.end()
    }
  }
  for (const file of new Set(addons.flatMap((a) => a.presets))) {
    env.signal?.throwIfAborted()
    const doc = await store.load(file).catch(() => null)
    if (!doc) {
      console.warn(`[addons] preset ${file} not found`)
      continue
    }
    app.busy = `Applying ${file.split('/').pop()}`
    await wardrobe.applyPreset(doc as Parameters<Wardrobe['applyPreset']>[0], file, wearEnv)
  }
  env.timer?.mark('add-ons')
  wardrobeChanged()
}

/**
 * Puts a wearable on the figure; one that is already worn comes off instead. Returns once it is
 * on, with `textures` for when they have arrived (none for a take-off).
 */
async function wearItem(wardrobe: Wardrobe, rel: string, env: LoadEnv): Promise<{ textures?: Promise<string[]> }> {
  const name = rel.split('/').pop()!.replace(/\.duf$/i, '')
  const worn = wardrobe.wearing(rel)
  if (worn) {
    takeOff(worn)
    return {}
  }
  app.busy = `Putting on ${name}`
  // the wear poses and fits the item as it goes, before the scene knows about it
  edits.emit({ type: 'adding' })
  let r: Awaited<ReturnType<Wardrobe['wear']>>
  try {
    r = await wardrobe.wear(rel, env)
  } catch (e) {
    // whatever got onto the figure before it failed: copies of the scene start over
    wardrobeChanged()
    throw e
  }
  wardrobeChanged([...(r.replaced.length ? [removal(r.replaced)] : []), addition(r.items)])
  const labels = r.items.map((i) => i.label).join(', ')
  const swapped = r.replaced.length ? ` (replacing the ${r.replaced.map((i) => i.label).join(', ')} already worn)` : ''
  app.notify(`Wearing ${labels}${swapped}`)
  if (r.fitDetail) app.notify(r.fit < 0.5 ? `${r.fitDetail.note} Some bones have no match, so the pose is only approximate.` : r.fitDetail.note, r.fit < 0.5 ? 'warn' : 'info', 9000)
  else if (r.fit < 0.5) app.notify(`${name} was made for a different figure, so it won't follow the pose. Look for a version for ${wardrobe.figureFolder || 'this figure'}.`, 'warn', 9000)
  if (r.missingBones.length) app.notify(`${name} hangs from ${r.missingBones.join(', ')}, which this figure doesn't have; it was put on the figure instead.`, 'warn', 9000)
  notifyWarnings(r.warnings, 4)
  void r.textures.then((late) => notifyWarnings(late, 4))
  return { textures: r.textures }
}

/** Takes a worn item off the figure. */
export function takeOff(item: WornItem) {
  const wardrobe = app.model?.wardrobe
  if (!wardrobe) return
  wardrobe.remove(item)
  wardrobeChanged([removal([item])])
  app.notify(`Took off ${item.label}`)
}

/**
 * What taking `items` off changes for a copy of the scene (the RTX renderer's): only that their
 * objects are gone, which it can hide instead of loading everything else again. A geograft also
 * gives the body back the polygons it hid, a new index the copy can only get from a fresh export.
 */
function removal(items: WornItem[]): Edit {
  if (items.some((i) => i.hiddenPolys)) return { type: 'structure' }
  return { type: 'removed', objects: items.flatMap((i) => i.objects.map((o) => o.object)) }
}

/** The same for items put on: only their objects are new, except that a geograft cuts the body. */
function addition(items: WornItem[]): Edit {
  if (items.some((i) => i.hiddenPolys)) return { type: 'structure' }
  return { type: 'added', objects: items.flatMap((i) => i.objects.map((o) => o.object)) }
}

/** Takes off everything of one kind (or everything). */
export function takeOffAll(kind?: WornItem['kind']) {
  const wardrobe = app.model?.wardrobe
  if (!wardrobe) return
  const items = wardrobe.items.filter((i) => !kind || i.kind === kind)
  for (const i of items) wardrobe.remove(i)
  if (items.length) wardrobeChanged([removal(items)])
}

export function setItemVisible(item: WornItem, visible: boolean) {
  const wardrobe = app.model?.wardrobe
  if (!wardrobe) return
  const objects = wardrobe.setVisible(item, visible)
  // a geograft's body hole opens and closes with it, which changes the body's index
  if (item.hiddenPolys) app.viewer?.sceneChanged()
  else {
    app.viewer?.invalidateGeometry()
    edits.emit({ type: 'visibility', objects })
  }
  app.bump()
}

/** Applies a material, shape, property or pose preset to the item (or figure) it was made for. */
async function applyItemPreset(wardrobe: Wardrobe, name: string, doc: Parameters<Wardrobe['applyPreset']>[0], file: string, env: LoadEnv, kind: string) {
  app.busy = `Applying ${name}`
  const r = await wardrobe.applyPreset(doc, file, env)
  // new materials: the RTX copy takes them live when it can (same images), else exports again
  if (r.materials) wardrobeChanged(r.swaps.length ? [{ type: 'swapped', pairs: r.swaps }] : undefined)
  else app.bump()
  // the rest is bone channels: a pose for the figure
  if (r.pose.length) return applyPosePreset(name, { scene: { animations: r.pose } })
  const where = r.targets.map((t) => t?.label ?? 'the figure').join(', ')
  if (r.materials || r.morphs) app.notify(`Applied ${name} to ${where}`)
  else app.notify(`${name}: nothing in this ${kind} matches the figure or what it wears.`, 'warn', 8000)
}

/** Applies a DAZ pose preset to the loaded figure. */
function applyPosePreset(name: string, doc: Parameters<PoseRig['applyPreset']>[0]) {
  const rig = app.model?.rig
  if (!rig) {
    app.notify(`${name} is a DAZ pose preset. Load a DAZ figure first, then open the pose.`, 'warn', 8000)
    return
  }
  const r = rig.applyPreset(doc)
  app.bump()
  app.tab = 'pose'
  if (!r.applied) app.notify(`${name}: nothing in this pose matches the loaded figure.`, 'warn', 8000)
  else if (r.skipped.length) {
    app.notify(`Applied pose ${name}. ${r.skipped.length} pose controls aren't supported yet and were skipped.`, 'info', 7000)
    console.info(`[pose] skipped in ${name}:`, r.skipped)
  } else app.notify(`Applied pose ${name}`)
}

/** Applies a DAZ lighting preset's Iray environment: its HDR, intensity and dome rotation. */
async function applyEnvironmentPreset(library: AssetSource, presetName: string, env: EnvironmentPreset) {
  const viewer = app.viewer
  if (!viewer) return
  const rel = env.image.replace(/\\/g, '/').replace(/^\/+/, '')
  const hdrName = rel.split('/').pop()!
  app.busy = `Loading ${hdrName}`
  try {
    // another environment was chosen while this one loaded: that one stands
    if (!(await viewer.lighting.loadEnvironment(library.url(rel), hdrName))) return
    viewer.lightingChanged()
    app.lighting.envName = hdrName
    // DAZ HDR presets light the scene with the dome alone, so the viewer's extra sun goes off
    app.setLighting({
      envIntensity: env.intensity ?? 1,
      envRotation: ((((env.rotation ?? 0) + 180) % 360) + 360) % 360 - 180,
      sunEnabled: false,
      ...(env.drawDome ? { background: 'environment' as const } : {}),
    })
    app.notify(`Applied lighting preset ${presetName} (${hdrName}). The sun light is off; turn it back on in the Light tab.`)
  } catch (e) {
    app.notify(`Could not load ${hdrName} from ${presetName}: ${(e as Error).message ?? e}`, 'error', 10000)
  }
}

/** Loads a model from an absolute path on disk (Tauri). */
export async function loadPath(path: string, opts: OpenOptions = {}) {
  const ext = extOf(path)
  if (app.settings.nativeViewport && (ext === 'duf' || ext === 'dsf' || ext === 'gltf' || ext === 'glb' || ext === 'obj')) return nativeLoad({ path })
  if (HDRI_EXTENSIONS.includes(ext)) return loadHdri(path)
  if (ext === SCENE_EXTENSION) return loadScene(path)
  if (!MODEL_EXTENSIONS.includes(ext)) {
    app.notify(`Unsupported file type .${ext}`, 'warn')
    return
  }
  const { dir, name } = splitPath(path)
  // all of it in the load's turn, mounting included: two files dropped together load in the order
  // they were dropped, whichever mounts faster
  await loads.run(kindOf(name, opts), async (signal) => {
    app.busy = 'Indexing folder'
    try {
      let library: FolderSource | null = null
      const abs = path.replace(/\\/g, '/')
      if (ext === 'duf' || ext === 'dsf') {
        const root = (await inferLibraryRoot(path)) ?? opts.libraryRoot ?? app.settings.dazLibraryRoot
        if (!root) throw new Error('Could not find the DAZ library this file belongs to. Set the library folder in Render settings.')
        const others = await contentDirs()
        const isAssets = root.replace(/\\/g, '/').toLowerCase() === (await getAssetsDir())?.toLowerCase()
        if (!app.settings.dazLibraryRoot && !isAssets) app.updateSettings({ dazLibraryRoot: root })
        // the file's own library first, then the other content folders for whatever it references
        library = await FolderSource.mountAll([root, ...others])
        signal.throwIfAborted()
        const rel = abs.slice(library.dir.length + 1)
        await loadNow(signal, library, rel, [], library, opts, { path: abs, rel, libraryRoot: root.replace(/\\/g, '/') })
      } else {
        const source = await FolderSource.mount(dir)
        await source.indexImages()
        signal.throwIfAborted()
        await loadNow(signal, source, name, [], null, {}, { path: abs, rel: name, libraryRoot: null })
      }
      app.updateSettings({ lastDir: dir })
    } catch (e) {
      if (signal.aborted) return
      app.notify(`${(e as Error).message ?? e}`, 'error', 12000)
    }
  })
}

/**
 * Opens a .duf from the content library by library-relative path. With a DAZ figure loaded,
 * clothing, hair and anatomy go on it and presets apply to it; `replace` opens the file on its own.
 */
export async function loadLibraryItem(rel: string, opts: OpenOptions = {}) {
  if (app.settings.nativeViewport) return nativeLoad({ rel })
  await loads.run(kindOf(rel, opts), async (signal) => {
    const lib = await getLibrary()
    if (!lib) return
    await loadNow(signal, lib.root, rel, [], lib.root, opts, { path: null, rel, libraryRoot: null })
  })
}

/**
 * Puts a library item on the loaded figure by library-relative path, for a scene file: an item
 * already worn stays on (a figure's post-load add-ons come with it), and `visible` is applied
 * to whatever the file put on.
 */
export async function wearByRel(rel: string, visible = true, onto?: LoadedModel) {
  await loads.run('add', async (signal) => {
    const viewer = app.viewer
    const model = app.model
    const wardrobe = model?.wardrobe
    if (!viewer || !model || !wardrobe) throw new Error('no DAZ figure is loaded')
    // the figure it was meant for was replaced meanwhile: nothing to put it on
    if (onto && model !== onto) return
    if (!wardrobe.wearing(rel)) {
      // the figure's own library too, in case it isn't one of the content folders
      const dirs = await contentDirs()
      const own = model.source?.libraryRoot
      if (own && !dirs.some((d) => d.toLowerCase() === own.toLowerCase())) dirs.unshift(own)
      if (!dirs.length) throw new Error('no content library')
      const source = await FolderSource.mountAll(dirs)
      const env = await loadEnv(viewer, source, [], source, undefined, signal)
      app.busy = `Putting on ${rel.split('/').pop()!.replace(/\.duf$/i, '')}`
      const r = await wardrobe.wear(rel, env)
      r.warnings.forEach((w) => console.warn(w))
      void r.textures.then((late) => late.forEach((w) => console.warn(w)))
      wardrobeChanged()
    }
    const key = rel.toLowerCase()
    for (const item of wardrobe.items) if (item.rel?.toLowerCase() === key && item.visible !== visible) setItemVisible(item, visible)
  })
}

// ------------------------------------------------------------ scene files

/** The scene as the file records it, from the app's state. */
function currentScene(): SceneFile | null {
  const viewer = app.viewer
  const model = app.model
  if (!viewer || !model) return null
  // the stores are Svelte proxies; the serializer only reads them (and spreads the flat ones)
  return serializeScene({
    model,
    lighting: app.lighting,
    raster: app.raster,
    settings: app.settings,
    mode: rtx.running ? 'rtx' : app.mode,
    camera: viewer.getCameraState(),
    animation: viewer.animator.state,
  })
}

/** Saves the loaded model, what it wears, dials, pose, edits, lighting, camera and render mode as a .fvscene file. */
export async function saveScene() {
  if (app.settings.nativeViewport) return saveNativeScene()
  if (!app.model) return
  if (!app.model.source) {
    app.notify('This model has no file path to remember (it was dropped into the browser build), so the scene cannot be saved.', 'warn', 9000)
    return
  }
  const scene = currentScene()
  if (!scene) return
  const blob = new Blob([JSON.stringify(scene, null, 2)], { type: 'application/json' })
  const saved = await saveBlob(blob, `${exportBaseName()}.${SCENE_EXTENSION}`, { name: 'Figure Viewer scene', extensions: [SCENE_EXTENSION] }, 'Save scene')
  if (saved) app.notify(`Saved scene ${saved}`)
}

/** The renderer owns the figure: its state and the app's go into one file. */
async function saveNativeScene() {
  try {
    const { nativeScene } = await import('./native/scene')
    const scene = await nativeScene()
    if (!scene) return app.notify('Open a figure first: there is no scene to save.', 'warn')
    const name = (scene.model.name || 'scene').replace(/[\\/:*?"<>|]+/g, '_')
    const blob = new Blob([JSON.stringify(scene, null, 2)], { type: 'application/json' })
    const saved = await saveBlob(blob, `${name}.${SCENE_EXTENSION}`, { name: 'Figure Viewer scene', extensions: [SCENE_EXTENSION] }, 'Save scene')
    if (saved) app.notify(`Saved scene ${saved}`)
  } catch (e) {
    app.notify(`Could not save the scene: ${(e as Error).message ?? e}`, 'error', 9000)
  }
}

/** Opens a .fvscene file: the model and everything the file recorded about the scene. */
export async function loadScene(path: string) {
  if (app.busy) return
  const { dir, name } = splitPath(path)
  try {
    const src = await FolderSource.mount(dir)
    const res = await fetch(src.url(name))
    if (!res.ok) throw new Error(`${res.status} ${res.statusText}`)
    const scene = parseScene(await res.text())
    if (app.settings.nativeViewport) {
      const { applyNativeScene } = await import('./native/scene')
      await applyNativeScene(scene, async (args) => {
        const answer = await native.cmd<{ job?: unknown }>('load', args)
        return answer
      })
    } else {
      const { applyScene } = await import('./scene/sceneLoad')
      await applyScene(scene)
    }
    app.updateSettings({ lastDir: dir })
    app.notify(`Loaded scene ${name}`)
  } catch (e) {
    console.error(e)
    clearBusy()
    app.notify(`Could not load scene ${name}: ${(e as Error).message ?? e}`, 'error', 12000)
  }
}

export async function openSceneDialog() {
  if (!inTauri) return
  const picked = await open({
    multiple: false,
    title: 'Load scene',
    defaultPath: app.settings.lastDir ?? undefined,
    filters: [{ name: 'Figure Viewer scene', extensions: [SCENE_EXTENSION] }],
  })
  if (typeof picked === 'string') await loadScene(picked)
}

/** A DAZ file loaded by the renderer, which owns the scene in the native viewport (native.svelte.ts). */
async function nativeLoad(args: { path: string } | { rel: string }) {
  try {
    await native.cmd('load', args)
  } catch (e) {
    app.notify(String((e as Error).message ?? e), 'error')
  }
}

export async function openDialog() {
  if (!inTauri) {
    pickFilesInBrowser()
    return
  }
  const picked = await open({
    multiple: false,
    title: 'Open model',
    defaultPath: app.settings.lastDir ?? undefined,
    filters: [
      { name: 'Models', extensions: MODEL_EXTENSIONS },
      { name: 'Environment maps', extensions: HDRI_EXTENSIONS },
      { name: 'Figure Viewer scene', extensions: [SCENE_EXTENSION] },
    ],
  })
  if (typeof picked === 'string') await loadPath(picked)
}

export async function openHdriDialog() {
  const picked = await open({ multiple: false, title: 'Open environment map', filters: [{ name: 'HDR / EXR', extensions: HDRI_EXTENSIONS }] })
  if (typeof picked === 'string') await loadHdri(picked)
}

export async function loadHdri(path: string) {
  if (app.settings.nativeViewport) {
    // the renderer decodes it as a job and reports it in the lighting topic
    app.updateSettings({ hdri: path })
    app.setLighting({ envSource: 'hdr' })
    return
  }
  const viewer = app.viewer
  if (!viewer) return
  const { dir, name } = splitPath(path)
  app.busy = `Loading ${name}`
  try {
    const src = await FolderSource.mount(dir)
    if (!(await viewer.lighting.loadEnvironment(src.url(name), name))) return
    viewer.lightingChanged()
    app.lighting.envName = name
    app.lighting.envSource = 'hdr'
    app.updateSettings({ hdri: path })
    app.saveLighting()
  } catch (e) {
    app.notify(`Could not load ${name}: ${(e as Error).message}`, 'error')
  } finally {
    clearBusy()
  }
}

export function useBuiltinEnvironment() {
  app.updateSettings({ hdri: null })
  if (app.settings.nativeViewport) return app.setLighting({ envSource: 'studio' })
  app.viewer?.lighting.useBuiltin()
  app.viewer?.lightingChanged()
  app.lighting.envName = app.viewer?.lighting.state.envName ?? ''
  app.lighting.envSource = 'studio'
  app.saveLighting()
}

/**
 * Auto texture memory: the card's memory less 4 GB for render targets, geometry and the desktop,
 * and at least half of it. The path tracer's atlas and the RTX renderer's copies count against it.
 */
export const autoTextureBudget = (vram: number) => Math.max(vram / 2, vram - 4 * 2 ** 30)

/** GPU memory for textures: the setting, or the automatic share of the card's (4 GB when unknown). */
export async function applyTextureBudget() {
  const gb = app.settings.textureBudget
  if (gb > 0) return setTextureBudget(gb * 2 ** 30)
  const vram = await gpuMemory()
  setTextureBudget(vram ? autoTextureBudget(vram) : 4 * 2 ** 30)
}

export async function chooseLibraryRoot() {
  const picked = await open({ directory: true, title: 'Choose your DAZ content library (the folder that contains "data" and "People")' })
  if (typeof picked !== 'string') return
  const entries = await listDir(picked)
  if (!entries.some((e) => e.isDir && e.name.toLowerCase() === 'data')) {
    app.notify('That folder has no "data" subfolder, so it is probably not a DAZ content library', 'warn', 9000)
  }
  app.updateSettings({ dazLibraryRoot: picked.replace(/\\/g, '/') })
  librarySource = null
  app.openLibrary('daz')
}

/**
 * Tauri drag-drop: archives are installed as assets; otherwise the first model wins and an HDRI
 * dropped alone becomes the environment.
 */
export async function loadDroppedPaths(paths: string[]) {
  const archives = paths.filter((p) => ARCHIVE_EXTENSIONS.includes(extOf(p)))
  if (archives.length) return installArchives(archives)
  // a scene file carries its own model and environment
  const scene = paths.find((p) => extOf(p) === SCENE_EXTENSION)
  if (scene) return loadScene(scene)
  const model = paths.find((p) => MODEL_EXTENSIONS.includes(extOf(p)))
  const hdri = paths.find((p) => HDRI_EXTENSIONS.includes(extOf(p)))
  if (model) await loadPath(model)
  if (hdri) await loadHdri(hdri)
  if (!model && !hdri) app.notify('Drop a .glb, .gltf, .fbx, .obj, .duf, .hdr, .exr or .fvscene file, or a .zip/.rar/.7z to install', 'warn')
}

// ------------------------------------------------------------ browser (no Tauri) fallback

async function readEntry(entry: FileSystemEntry, prefix: string, out: Map<string, File>) {
  if (entry.isFile) {
    const file = await new Promise<File>((res, rej) => (entry as FileSystemFileEntry).file(res, rej))
    out.set(prefix + file.name, file)
  } else if (entry.isDirectory) {
    const reader = (entry as FileSystemDirectoryEntry).createReader()
    let batch: FileSystemEntry[]
    do {
      batch = await new Promise((res, rej) => reader.readEntries(res, rej))
      for (const e of batch) await readEntry(e, `${prefix}${entry.name}/`, out)
    } while (batch.length)
  }
}

export async function loadDataTransfer(dt: DataTransfer) {
  const files = new Map<string, File>()
  const entries = [...dt.items].map((i) => i.webkitGetAsEntry()).filter(Boolean) as FileSystemEntry[]
  for (const e of entries) await readEntry(e, '', files)
  await loadFileMap(files)
}

async function loadFileMap(files: Map<string, File>) {
  const hdri = [...files.keys()].find((k) => HDRI_EXTENSIONS.includes(extOf(k)))
  const model = [...files.keys()].find((k) => MODEL_EXTENSIONS.includes(extOf(k)) && !['duf', 'dsf'].includes(extOf(k)))
  if (!model && !hdri) {
    app.notify('No supported model found. In the browser build, drop .glb, .gltf, .fbx or .obj with their textures.', 'warn')
    return
  }
  const source = new FileMapSource('dropped files', files)
  if (hdri && app.viewer) {
    if (await app.viewer.lighting.loadEnvironment(source.url(hdri), hdri.split('/').pop()!)) {
      app.viewer.lightingChanged()
      app.lighting.envName = hdri.split('/').pop()!
    }
  }
  if (model) await runLoad(source, model)
}

function pickFilesInBrowser() {
  const input = document.createElement('input')
  input.type = 'file'
  input.multiple = true
  input.onchange = () => {
    const files = new Map<string, File>()
    for (const f of input.files ?? []) files.set(f.name, f)
    loadFileMap(files)
  }
  input.click()
}

/**
 * Browser/dev only: loads `rel` from a URL folder, e.g. `?load=samples/khronos/DamagedHelmet.glb`
 * or a DAZ fixture with `?library=test/fixtures/daz-library&load=People/Test/Cube.duf`.
 */
export async function loadFromUrl(path: string, libraryBase: string | null) {
  if (libraryBase) {
    const lib = new UrlSource('library', libraryBase)
    // several files, comma-separated: the first opens, the rest are put on it (wearables, presets)
    const [first, ...more] = path.split(',')
    await runLoad(lib, first, [], lib)
    for (const p of more) await runLoad(lib, p, [], lib)
    return
  }
  const i = path.lastIndexOf('/')
  const src = new UrlSource('url', i < 0 ? './' : path.slice(0, i + 1))
  await runLoad(src, i < 0 ? path : path.slice(i + 1))
}

export async function loadHdriUrl(url: string) {
  if (!app.viewer) return
  const name = url.split('/').pop()!
  if (!(await app.viewer.lighting.loadEnvironment(url, name))) return
  app.viewer.lightingChanged()
  app.lighting.envName = name
}

// ------------------------------------------------------------ samples and screenshots

/** Finds the downloaded sample models and HDRIs (`pnpm samples`). */
export async function discoverSamples() {
  const dir = await samplesDir()
  if (!dir) return
  const walk = async (d: string, depth: number): Promise<string[]> => {
    const out: string[] = []
    for (const e of await listDir(d)) {
      const p = `${d}/${e.name}`
      if (e.isDir && depth < 3) out.push(...(await walk(p, depth + 1)))
      else if (!e.isDir) out.push(p)
    }
    return out
  }
  const all = (await walk(dir.replace(/\\/g, '/'), 0)).sort()
  app.samples = all
    .filter((p) => ['glb', 'gltf', 'fbx', 'obj'].includes(extOf(p)))
    .map((p) => ({ name: p.slice(dir.length + 1), path: p }))
  app.hdris = all.filter((p) => HDRI_EXTENSIONS.includes(extOf(p))).map((p) => ({ name: splitPath(p).name, path: p }))
}

/** File name stem for exports: the model's name, or "render". */
export function exportBaseName(): string {
  return (app.model?.name ?? 'render').replace(/\.[^.]+$/, '')
}

export function timestamp(): string {
  return new Date().toISOString().replace(/[:T]/g, '-').slice(0, 19)
}

/**
 * Saves a blob through the native save dialog (Tauri) or as a download (browser). Returns the
 * saved file's name, or null when the dialog was cancelled.
 */
export async function saveBlob(blob: Blob, fileName: string, filter: { name: string; extensions: string[] }, title = 'Save'): Promise<string | null> {
  if (!inTauri) {
    const a = document.createElement('a')
    a.href = URL.createObjectURL(blob)
    a.download = fileName
    a.click()
    setTimeout(() => URL.revokeObjectURL(a.href), 5000)
    return fileName
  }
  const path = await save({ title, defaultPath: app.settings.lastDir ? `${app.settings.lastDir}/${fileName}` : fileName, filters: [filter] })
  if (!path) return null
  const bytes = new Uint8Array(await blob.arrayBuffer())
  await invoke('write_file', bytes, { headers: { path: encodeURIComponent(path) } })
  return splitPath(path).name
}

export async function saveScreenshot() {
  const viewer = app.viewer
  if (!viewer) return
  const blob = await viewer.capture()
  if (!blob) {
    app.notify('Could not capture the frame', 'error')
    return
  }
  const fileName = `${exportBaseName()}-${app.mode === 'pathtrace' ? 'pathtraced' : 'raster'}-${timestamp()}.png`
  const saved = await saveBlob(blob, fileName, { name: 'PNG image', extensions: ['png'] }, 'Save render')
  if (saved && inTauri) app.notify(`Saved ${saved}`)
}

/**
 * Saves the loaded model as GLB at its current pose, morphs and materials, with its skeleton
 * and animations, e.g. to take a DAZ character into Blender.
 */
/** The renderer writes the GLB: it has the figure as it stands, textures included. */
async function exportNativeModel() {
  if (!inTauri) return app.notify('Exporting needs the desktop app.', 'warn')
  const scene = native.topics.scene as { name?: string } | undefined
  const path = await save({ title: 'Export model', defaultPath: `${scene?.name || 'model'}.glb`, filters: [{ name: 'glTF binary', extensions: ['glb'] }] })
  if (!path) return
  try {
    const answer = await native.cmd<{ job?: number }>('export.glb', { path: path.replace(/\\/g, '/') })
    if (answer?.job !== undefined) await native.waitJob(answer.job)
  } catch (e) {
    app.notify(`Export failed: ${(e as Error).message ?? e}`, 'error', 10000)
  }
}

/**
 * An image from the renderer at any size: the frame is resized, left to refine (a path-traced still
 * converges), saved by the renderer as PNG or JPEG, and put back to the viewport's size.
 */
export async function exportNativeImage(opts: { width: number; height: number; format: 'png' | 'jpeg' }, onProgress: (label: string) => void) {
  if (!inTauri) throw new Error('Exporting needs the desktop app.')
  const ext = opts.format === 'png' ? 'png' : 'jpg'
  const path = await save({ title: 'Save image', defaultPath: `${exportBaseName()}-${opts.width}x${opts.height}-${timestamp()}.${ext}`, filters: [{ name: opts.format.toUpperCase(), extensions: [ext] }] })
  if (!path) return null
  const before = { ...native.size }
  try {
    onProgress('Resizing')
    native.resize(opts.width, opts.height)
    // the new size reaches the renderer, then the image settles
    const until = Date.now() + 10 * 60_000
    let settled = 0
    await new Promise((r) => setTimeout(r, 700))
    while (settled < 3 && Date.now() < until) {
      const status = await native.cmd<{ refining: boolean; rtx: boolean }>('render.status')
      settled = status.refining ? 0 : settled + 1
      onProgress(status.rtx ? (status.refining ? 'Refining' : 'Settling') : 'Settling')
      await new Promise((r) => setTimeout(r, 400))
    }
    onProgress('Saving')
    await native.cmd('params.set', { values: { screenshot: path.replace(/\\/g, '/') } })
    return path
  } finally {
    if (before.width > 0) native.resize(before.width, before.height)
  }
}

export async function exportModel() {
  if (app.settings.nativeViewport) return exportNativeModel()
  const viewer = app.viewer
  if (!viewer?.model || app.busy) return
  try {
    app.busy = 'Exporting GLB'
    const { glb, seconds } = await exportScene(viewer, (m) => (app.busy = m), { target: 'file', maxTextureSize: app.settings.maxTextureSize })
    console.info(`[export] GLB ${(glb.byteLength / 1048576).toFixed(1)} MB in ${seconds.toFixed(1)} s`)
    app.busy = null
    const saved = await saveBlob(new Blob([glb], { type: 'model/gltf-binary' }), `${exportBaseName()}.glb`, { name: 'glTF binary', extensions: ['glb'] }, 'Export model')
    if (saved) app.notify(`Exported ${saved} (${(glb.byteLength / 1048576).toFixed(1)} MB)`)
  } catch (e) {
    console.error(e)
    app.notify(`Export failed: ${(e as Error).message ?? e}`, 'error', 10000)
  } finally {
    app.busy = null
  }
}

/** Saves the RTX renderer's current frame (tonemapped, full quality) while it covers the viewport. */
export async function saveRtxImage() {
  const path = await save({
    title: 'Save RTX render',
    defaultPath: `${exportBaseName()}-rtx-${timestamp()}.png`,
    filters: [{ name: 'PNG image', extensions: ['png'] }],
  })
  if (!path) return
  await rtx.screenshot(path.replace(/\\/g, '/'))
  app.notify(`Saved ${splitPath(path).name}`)
}
