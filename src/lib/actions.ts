// User-level operations: open a file, load dropped files, pick an HDRI, set up the DAZ library,
// install products, save and load scenes, export. The renderer process owns the scene
// (state/native.svelte.ts): opening a file asks it to load, and it reports progress as jobs.

import { hasSurfaces, type DazKind } from './native/props'
import { ask, open, save } from '@tauri-apps/plugin-dialog'
import { downloadDir } from '@tauri-apps/api/path'
import { invoke } from '@tauri-apps/api/core'
import { app } from './state/app.svelte'
import { native } from './state/native.svelte'
import { inTauri, FolderSource, listDir, splitPath, extOf, samplesDir, assetsDir, installAssets, compactAssets } from './ipc'
import { openStepLabel, parseScene, SCENE_EXTENSION } from './scene/sceneFile'
import { nativeScene, applyNativeScene, adoptOpenedScene, OpenTimes } from './native/scene'
import { stillDone, waitForStill, type RtxStatus } from './native/rtx'
import { clipTimes, currentClip, frameFile, runSequence, sequencePlayback, turntableViews, type ClipsTopic, type SequenceResult, type V3, type View } from './sequence'

/** What the renderer opens: DAZ files, glTF and OBJ models, and a Skyrim outfit's .nif (worn by the selected figure). */
export const MODEL_EXTENSIONS = ['duf', 'dsf', 'gltf', 'glb', 'obj', 'nif']
const HDRI_EXTENSIONS = ['hdr', 'exr']
/** What the installer extracts (installer.rs ARCHIVE_EXT). */
export const ARCHIVE_EXTENSIONS = ['zip', 'rar', '7z', 'tar', 'tgz', 'gz', 'bz2', 'xz']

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

/** The content folders changed (an install, an uninstall, a new library root): the renderer resolves against the new ones. */
function contentChanged() {
  app.assetsVersion++
  if (native.base) void native.applySettings({ contentChanged: true }).catch((e) => app.notify(`Renderer: ${(e as Error).message ?? e}`, 'warn'))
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
    const old = state.summary.alreadyInstalled
    if (state.summary.cancelled) app.notify(`Install cancelled${n ? `; ${n} package${n === 1 ? '' : 's'} installed before it stopped` : ''}`, 'warn')
    else if (n) app.notify(`Installed ${n} package${n === 1 ? '' : 's'}${old.length ? `; ${old.length} already installed` : ''}`)
    else if (old.length) app.notify(`Already installed: ${old.slice(0, 3).join(', ')}${old.length > 3 ? '…' : ''}. Reinstall from the Library.`, 'warn', 8000)
    else if (state.summary.failed.length) app.notify(`Nothing installed: ${state.summary.failed[0]}`, 'error', 10000)
    else app.notify('Nothing to install in what was given', 'warn')
  } catch (e) {
    app.notify(`Install failed: ${(e as Error).message ?? e}`, 'error', 12000)
  } finally {
    state.running = false
    contentChanged()
  }
}

/**
 * Gzips the installed packages' plain geometry in place and makes duplicate files one, with the
 * progress shown where an install's is. Nothing that reads the files can tell: names stay, and
 * DAZ Studio reads gzipped geometry as it does plain.
 */
export async function compactLibrary(link = true) {
  if (app.install?.running) {
    app.notify('An install is already running', 'warn')
    return
  }
  app.install = { running: true, lines: [], summary: null, compact: null }
  const state = app.install
  try {
    state.compact = await compactAssets(link, (line) => {
      state.lines.push(line)
      if (state.lines.length > 300) state.lines.splice(0, state.lines.length - 300)
    })
    const saved = state.compact.before - state.compact.after + state.compact.linkedBytes
    app.notify(saved > 0 ? `Compacted the library: ${(saved / 1e9).toFixed(2)} GB freed` : 'The library was already compact')
  } catch (e) {
    app.notify(`Compacting failed: ${(e as Error).message ?? e}`, 'error', 12000)
  } finally {
    state.running = false
    contentChanged()
  }
}

/** Where the install pickers open: where the last pick was made, else the Downloads folder. */
async function installPickDir(): Promise<string | undefined> {
  return app.settings.lastInstallDir ?? (await downloadDir().catch(() => undefined))
}

function rememberInstallDir(path: string) {
  app.updateSettings({ lastInstallDir: splitPath(path).dir })
}

/**
 * Asks what to install, archives or a folder, in one dialog (install_picker.rs); the installer works
 * out what it was given. Where that dialog doesn't exist, the plain picker's archives.
 */
export async function pickToInstall() {
  const start = await installPickDir()
  // the combined dialog failing is the plain picker's turn, not a silent nothing
  let paths = await invoke<string[] | null>('pick_install_paths', { start, extensions: ARCHIVE_EXTENSIONS }).catch((e) => {
    console.warn('[install]', e)
    return null
  })
  if (!paths) {
    const picked = await open({ multiple: true, title: 'Install product archives', defaultPath: start, filters: [{ name: 'Archives', extensions: ARCHIVE_EXTENSIONS }] })
    paths = Array.isArray(picked) ? picked : typeof picked === 'string' ? [picked] : []
  }
  if (!paths.length) return
  rememberInstallDir(paths[0])
  await installArchives(paths)
}

/** A dropped path with no known file type is a folder when it can be listed. */
async function isFolder(path: string): Promise<boolean> {
  if (extOf(path) && [...MODEL_EXTENSIONS, ...HDRI_EXTENSIONS, ...ARCHIVE_EXTENSIONS, SCENE_EXTENSION].includes(extOf(path))) return false
  return listDir(path).then(() => true).catch(() => false)
}

/** Call after uninstalling so loads stop seeing the removed files. */
export function assetsChanged() {
  contentChanged()
}

// ------------------------------------------------------------ opening

export interface OpenOptions {
  /** Add a wearable to the scene as a prop of its own instead of putting it on the figure. */
  asProp?: boolean
  /** Material presets a 3Delight-era wearable may take as it goes on: the renderer picks the installed Iray one that keeps its look (irayCandidates). */
  iray?: string[]
  /** Play a DAZ pose file's keys on the figure, as an animation, instead of applying its pose. */
  asAnimation?: boolean
  /** What the Library reads a DAZ object as (libraryWire.ts): the renderer takes it over a plain prop. */
  kind?: DazKind
}

/** Whether the figure wears the item at `rel`: its worn item's id ("i:3"), or null. A second click on it takes it off, as in DAZ Studio. */
export function wornItemFor(figure: string | null, rel: string): string | null {
  return wornItemsFor(figure, rel)[0] ?? null
}

/** Every worn item the file at `rel` put on (a hair worn as a cap, a base and its curls). */
export function wornItemsFor(figure: string | null, rel: string): string[] {
  const items = native.propTopic<{ items?: Record<string, { rel?: string }> }>('wardrobe/', figure)?.items ?? {}
  const key = rel.replace(/\\/g, '/').replace(/^\/+/, '').toLowerCase()
  return Object.entries(items)
    .filter(([, i]) => i.rel?.replace(/^\/+/, '').toLowerCase() === key)
    .map(([id]) => id)
}

/**
 * Asks the renderer to open a file. A figure or model becomes a new prop of the scene; clothing,
 * hair and presets go on the figure the panels are for. It loads on its own threads and reports
 * the load as a job.
 */
async function nativeLoad(args: { path: string } | { rel: string }, opts: OpenOptions = {}) {
  try {
    if (!native.base) throw new Error('The renderer is not running')
    const where = 'path' in args ? args.path : args.rel
    // a preset or a pose goes on the figure the panels are for (a rigged chair poses too); clothing
    // goes on a body, which the renderer finds when that figure is none
    const figure = native.figure
    const body = native.body
    if (/\.duf$/i.test(where) && !opts.asProp && !opts.asAnimation && body) {
      const worn = wornItemFor(body, 'rel' in args ? args.rel : where)
      if (worn) {
        await native.cmd('wardrobe.remove', { prop: body, item: worn })
        return
      }
    }
    const as = opts.asProp ? 'prop' : opts.asAnimation ? 'animation' : undefined
    await native.cmd('load', {
      ...args,
      ...(figure ? { prop: figure } : {}),
      ...(as ? { as } : {}),
      ...(opts.kind && !opts.asAnimation ? { kind: opts.kind } : {}),
      ...(opts.iray?.length && !opts.asProp ? { iray: opts.iray } : {}),
    })
  } catch (e) {
    app.notify(String((e as Error).message ?? e), 'error')
  }
}

/** Opens a file from an absolute path on disk. */
export async function loadPath(path: string, opts: OpenOptions = {}) {
  const ext = extOf(path)
  if (HDRI_EXTENSIONS.includes(ext)) return loadHdri(path)
  if (ext === SCENE_EXTENSION) return loadScene(path)
  if (!MODEL_EXTENSIONS.includes(ext)) {
    app.notify(`Unsupported file type .${ext}`, 'warn')
    return
  }
  await nativeLoad({ path }, opts)
  app.updateSettings({ lastDir: splitPath(path).dir })
}

/**
 * Opens a .duf from the content library by library-relative path. A figure or prop is added to the
 * scene; clothing, hair and anatomy go on the selected figure and presets apply to it, and `asProp`
 * adds a wearable as a prop of its own.
 */
export async function loadLibraryItem(rel: string, opts: OpenOptions = {}) {
  await nativeLoad({ rel }, opts)
}

/** Takes the item at `rel` off the body the panels are for; nothing happens when it isn't worn. */
export async function takeOffLibraryItem(rel: string) {
  const figure = native.body
  const worn = wornItemFor(figure, rel)
  if (!worn) return
  try {
    await native.cmd('wardrobe.remove', { prop: figure, item: worn })
  } catch (e) {
    app.notify(String((e as Error).message ?? e), 'error')
  }
}

export async function openDialog() {
  if (!inTauri) return
  const picked = await open({
    multiple: true,
    title: 'Add to the scene',
    defaultPath: app.settings.lastDir ?? undefined,
    filters: [
      { name: 'Models', extensions: MODEL_EXTENSIONS },
      { name: 'Environment maps', extensions: HDRI_EXTENSIONS },
      { name: 'Figure Viewer scene', extensions: [SCENE_EXTENSION] },
    ],
  })
  const paths = Array.isArray(picked) ? picked : typeof picked === 'string' ? [picked] : []
  // a scene file replaces the scene: it goes first, and what else was picked is added to it
  const scenes = paths.filter((p) => extOf(p) === SCENE_EXTENSION)
  if (scenes.length > 1) app.notify(`Opening ${scenes[0].split(/[\\/]/).pop()} only: one scene at a time`, 'warn')
  if (scenes.length) await loadPath(scenes[0])
  for (const path of paths.filter((p) => extOf(p) !== SCENE_EXTENSION)) await loadPath(path)
}

/**
 * Drag-drop: archives and folders are installed as assets, a scene file opens with everything it
 * recorded, every model dropped is added to the scene and an HDRI becomes the environment.
 */
export async function loadDroppedPaths(paths: string[]) {
  // as the Open command is: not into an export's render, nor a scene still opening
  if (app.exportOpen || native.sizeHeld || app.busy) {
    app.notify(`Not while ${app.busy ? `${app.busy.charAt(0).toLowerCase()}${app.busy.slice(1)}` : 'exporting'}: drop it again once that is done`, 'warn')
    return
  }
  const folders: string[] = []
  for (const p of paths) if (await isFolder(p)) folders.push(p)
  const archives = [...paths.filter((p) => ARCHIVE_EXTENSIONS.includes(extOf(p))), ...folders]
  // a scene file replaces the scene: it goes first, and the models dropped with it are added to it
  const scene = paths.find((p) => extOf(p) === SCENE_EXTENSION)
  if (scene) await loadScene(scene)
  const models = paths.filter((p) => MODEL_EXTENSIONS.includes(extOf(p)))
  const hdri = paths.find((p) => HDRI_EXTENSIONS.includes(extOf(p)))
  for (const model of models) await loadPath(model)
  if (hdri) await loadHdri(hdri)
  if (archives.length) return installArchives(archives)
  if (!scene && !models.length && !hdri) app.notify('Drop a .duf, .glb, .gltf, .obj, .nif, .hdr, .exr or .fvscene file, or a product archive or folder to install', 'warn')
}

// ------------------------------------------------------------ environment

export async function openHdriDialog() {
  const picked = await open({ multiple: false, title: 'Open environment map', filters: [{ name: 'HDR / EXR', extensions: HDRI_EXTENSIONS }] })
  if (typeof picked === 'string') await loadHdri(picked)
}

/** The renderer decodes the HDRI as a job and reports it in the lighting topic. */
export async function loadHdri(path: string) {
  app.updateSettings({ hdri: path })
  app.setLighting({ envSource: 'hdr' })
}

export function useBuiltinEnvironment() {
  app.updateSettings({ hdri: null })
  app.setLighting({ envSource: 'studio' })
}

export async function chooseLibraryRoot() {
  const picked = await open({ directory: true, title: 'Choose your DAZ content library (the folder that contains "data" and "People")' })
  if (typeof picked !== 'string') return
  const entries = await listDir(picked).catch((e) => {
    app.notify(`Could not read ${picked}: ${(e as Error).message ?? e}`, 'error', 9000)
    return null
  })
  if (!entries) return
  if (!entries.some((e) => e.isDir && e.name.toLowerCase() === 'data')) {
    app.notify('That folder has no "data" subfolder, so it is probably not a DAZ content library', 'warn', 9000)
  }
  app.updateSettings({ dazLibraryRoot: picked.replace(/\\/g, '/') })
  contentChanged()
  app.openLibrary('daz')
}

// ------------------------------------------------------------ scene files

/** Writes text to a file on disk (the Rust shell's write_file). */
export async function writeTextFile(path: string, text: string) {
  await invoke('write_file', new TextEncoder().encode(text), { headers: { path: encodeURIComponent(path) } })
}

/**
 * Saves every prop with what it wears, dials, pose and edits, the lighting, view and skin model as a
 * .fvscene file. Into the scene's own file once it has one (Ctrl+Shift+S); `as` asks where first
 * (Save scene…), starting from that file.
 */
export async function saveScene(opts: { as?: boolean } = {}) {
  try {
    // edits made while it saves are not in the file: the scene stays unsaved for them
    const edits = native.editCount
    const scene = await nativeScene()
    if (!scene) return app.notify('The scene is empty: there is nothing to save.', 'warn')
    let path = opts.as ? null : app.scenePath
    if (!path) {
      const current = app.scenePath ? splitPath(app.scenePath) : null
      const fileName = current?.name ?? `${exportBaseName('scene')}.${SCENE_EXTENSION}`
      const dir = current?.dir ?? app.settings.lastDir
      path = await save({ title: 'Save scene', defaultPath: dir ? `${dir}/${fileName}` : fileName, filters: [{ name: 'Figure Viewer scene', extensions: [SCENE_EXTENSION] }] })
      if (!path) return
    }
    await writeTextFile(path, JSON.stringify(scene, null, 2))
    app.scenePath = path
    app.updateSettings({ lastDir: splitPath(path).dir })
    if (native.editCount === edits) native.markSaved()
    app.notify(`Saved scene ${splitPath(path).name}`)
  } catch (e) {
    app.notify(`Could not save the scene: ${(e as Error).message ?? e}`, 'error', 9000)
  }
}

/**
 * Opens a .fvscene file in place of the scene: every prop and everything the file recorded about
 * them, or as much as it can (adoptOpenedScene). Whether it opened.
 */
export async function loadScene(path: string): Promise<boolean> {
  if (app.busy) return false
  const { dir, name } = splitPath(path)
  // it replaces the scene there is, as New does: ask as New does
  const unsaved = native.unsaved ? ' It has changes that were not saved.' : ''
  if (native.props.length && !(await ask(`Open ${name} in place of the scene? Everything in the scene now is removed.${unsaved}`, { title: 'Open scene', kind: 'warning', okLabel: 'Open' })))
    return false
  app.busy = `Opening ${name}`
  const times = new OpenTimes()
  try {
    const src = await FolderSource.mount(dir)
    const res = await fetch(src.url(name))
    if (!res.ok) throw new Error(`${res.status} ${res.statusText}`)
    const scene = parseScene(await res.text())
    times.mark('read the file')
    const problems = await applyNativeScene(scene, { times, label: openStepLabel(name) })
    app.updateSettings({ lastDir: dir })
    adoptOpenedScene(path, name, problems)
    times.send()
    return true
  } catch (e) {
    console.error(e)
    app.notify(`Could not load scene ${name}: ${(e as Error).message ?? e}`, 'error', 12000)
    return false
  } finally {
    app.busy = null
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

// ------------------------------------------------------------ samples, images and exports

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
  app.samples = all.filter((p) => ['glb', 'gltf', 'obj'].includes(extOf(p))).map((p) => ({ name: p.slice(dir.length + 1), path: p }))
  app.hdris = all.filter((p) => HDRI_EXTENSIONS.includes(extOf(p))).map((p) => ({ name: splitPath(p).name, path: p }))
}

/** File name stem for exports: the selected prop's name, else the first figure's or model's, else `fallback`. */
export function exportBaseName(fallback = 'render'): string {
  const name = native.activeProp?.name ?? native.props.find((p) => hasSurfaces(p.kind))?.name
  return (name || fallback).replace(/\.[^.]+$/, '').replace(/[\\/:*?"<>|]+/g, '_')
}

export function timestamp(): string {
  return new Date().toISOString().replace(/[:T]/g, '-').slice(0, 19)
}

/** A file extension for an export format: an EXR is the linear image before tone mapping. */
export type ExportFormat = 'png' | 'jpeg' | 'exr'
const extOfFormat = (format: ExportFormat) => (format === 'png' ? 'png' : format === 'exr' ? 'exr' : 'jpg')

/** Saves the renderer's frame as it is, at the viewport's size (Ctrl+S). */
export async function saveScreenshot() {
  const path = await save({ title: 'Save image', defaultPath: `${exportBaseName()}-${timestamp()}.png`, filters: [{ name: 'PNG image', extensions: ['png'] }] })
  if (!path) return
  try {
    await native.cmd('render.save', { path: path.replace(/\\/g, '/') })
    app.notify(`Saved ${splitPath(path).name}`)
  } catch (e) {
    app.notify(`Could not save the image: ${(e as Error).message ?? e}`, 'error')
  }
}

/**
 * An image from the renderer at any size: the frame is resized, the renderer asked until the frame
 * has that size and is done (an RTX still converged, or under DLSS its sample cap reached), saved by
 * the renderer as PNG, JPEG or EXR, and put back to the viewport's
 * size. `converged` is false when the wait ran out and the image was saved as it was.
 */
export async function exportNativeImage(opts: { width: number; height: number; format: ExportFormat; signal?: AbortSignal }, onProgress: (label: string) => void) {
  const ext = extOfFormat(opts.format)
  const path = await save({ title: 'Save image', defaultPath: `${exportBaseName()}-${opts.width}x${opts.height}-${timestamp()}.${ext}`, filters: [{ name: opts.format.toUpperCase(), extensions: [ext] }] })
  if (!path) return null
  native.sizeHeld = true
  await holdTextures(true)
  try {
    onProgress('Resizing')
    await native.resize(opts.width, opts.height)
    // cancelled: nothing is saved, and the frame goes back to the viewport's size
    const outcome = await waitForStill(() => native.cmd<RtxStatus>('render.status'), { width: opts.width, height: opts.height, timeoutMs: 10 * 60_000, signal: opts.signal, onProgress })
    if (outcome === 'cancelled') return null
    onProgress('Saving')
    await native.cmd('render.save', { path: path.replace(/\\/g, '/') })
    return { path, converged: outcome === 'done' }
  } finally {
    // the viewport sends its size again (Viewport.svelte), the window's as it is now
    native.sizeHeld = false
    void holdTextures(false)
  }
}

/**
 * An export's whole run: textures don't follow GPU memory, so its frames match and its still isn't
 * restarted, and a frame guide's margin is taken off, so the file is the frame drawn in the viewport.
 */
const holdTextures = (on: boolean) => {
  // and the renderer awake while the window is in the background: an export left to finish isn't idled
  native.background.keepAwake(on)
  const f = app.settings.view.frame
  if (f?.aspect > 0 && f.mode === 'guide') native.cmd('view.set', { frameAspect: on ? 0 : f.aspect }).catch((e) => console.warn('[export]', e))
  return native.cmd('render.hold', { on }).catch((e) => console.warn('[export]', e))
}

/** What an image sequence turns through: the free view orbiting its target, or the current clip. */
export type SequenceKind = 'turntable' | 'clip'

/**
 * Saves an image sequence into a folder the user picks: a turntable of `frames` views around the
 * free view's target, or the current clip at `fps`, each frame refined to its still as a single
 * export is. The view, the clip's time and the frame size go back to what they were.
 */
export async function exportSequence(
  opts: { kind: SequenceKind; frames: number; fps: number; width: number; height: number; format: ExportFormat; signal?: AbortSignal },
  onProgress: (label: string) => void,
): Promise<{ dir: string; result: SequenceResult } | null> {
  const dir = await open({ directory: true, title: 'Folder for the image sequence', defaultPath: app.settings.lastDir ?? undefined })
  if (typeof dir !== 'string') return null
  const ext = extOfFormat(opts.format)
  const base = `${exportBaseName()}-${opts.kind}-${timestamp()}`
  const status = () => native.cmd<RtxStatus>('render.status')
  const sleep = (ms: number) => new Promise((r) => setTimeout(r, ms))
  const cam = native.topics.get('camera') as { position?: V3; target?: V3; up?: V3 } | undefined
  const view: View = { position: cam?.position ?? [0, 1, 3], target: cam?.target ?? [0, 1, 0], up: cam?.up ?? [0, 1, 0] }
  const anim = native.topics.get('animation') as (ClipsTopic<{ duration: number }> & { time?: number; playing?: boolean }) | undefined
  const clip = currentClip(anim)
  const views = opts.kind === 'turntable' ? turntableViews(view, opts.frames) : []
  const times = opts.kind === 'clip' ? clipTimes(clip?.duration ?? 0, opts.fps) : []
  const count = opts.kind === 'turntable' ? views.length : times.length
  const goto = (v: View) => native.cmd('camera.goto', { position: v.position, target: v.target, up: v.up })
  const playback = sequencePlayback(opts.kind, anim?.playing === true)
  native.sequenceExporting = true
  native.sizeHeld = true
  await holdTextures(true)
  try {
    onProgress('Resizing')
    await native.resize(opts.width, opts.height)
    if (playback.pause) await native.cmd('anim.pause')
    let first = true
    const result = await runSequence(
      count,
      {
        apply: async (i) => {
          if (opts.kind === 'turntable') await goto(views[i])
          else await native.cmd('anim.seek', { time: times[i] })
        },
        waitStill: async () => {
          // the status may still be the last frame's until the renderer has drawn the change: wait
          // for it to leave the still (a moment at most) before waiting for the next one
          if (!first) {
            const until = Date.now() + 1000
            while (Date.now() < until && stillDone(await status())) await sleep(100)
          }
          first = false
          return waitForStill(status, { width: opts.width, height: opts.height, timeoutMs: 10 * 60_000, signal: opts.signal })
        },
        save: async (path) => {
          await native.cmd('render.save', { path: path.replace(/\\/g, '/') })
        },
      },
      (i) => frameFile(dir, base, i, count, ext),
      opts.signal,
      onProgress,
    )
    app.updateSettings({ lastDir: dir })
    return { dir, result }
  } finally {
    native.sequenceExporting = false
    if (opts.kind === 'turntable') await goto(view).catch(() => {})
    else await native.cmd('anim.seek', { time: anim?.time ?? 0 }).catch(() => {})
    if (playback.resume) await native.cmd('anim.play').catch(() => {})
    native.sizeHeld = false
    void holdTextures(false)
  }
}

/**
 * Saves a figure or model as GLB at its current pose, morphs and materials, with its skeleton,
 * e.g. to take a DAZ character into Blender; or, with `scene`, everything in the scene. The
 * renderer writes it, textures included.
 */
export async function exportModel(opts: { prop?: string; scene?: boolean } = {}) {
  const prop = opts.scene ? null : (opts.prop ?? native.activeProp?.id ?? null)
  if (!opts.scene && !prop) return app.notify('Select a figure or a model to export.', 'warn')
  const base = opts.scene ? 'scene' : (native.prop(prop)?.name ?? exportBaseName()).replace(/[\\/:*?"<>|]+/g, '_')
  const path = await save({ title: opts.scene ? 'Export scene' : 'Export model', defaultPath: `${base}.glb`, filters: [{ name: 'glTF binary', extensions: ['glb'] }] })
  if (!path) return
  try {
    const answer = await native.cmd<{ job?: number }>('export.glb', { path: path.replace(/\\/g, '/'), ...(opts.scene ? { scene: true } : { prop }) })
    if (answer?.job !== undefined) await native.waitJob(answer.job)
  } catch (e) {
    app.notify(`Export failed: ${(e as Error).message ?? e}`, 'error', 10000)
  }
}
