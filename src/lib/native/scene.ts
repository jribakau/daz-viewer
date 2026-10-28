// The scene file (.fvscene) on the native path: the renderer owns the props, so what it knows of a
// figure or model (how it was opened, what it wears, dials, pose, material edits) comes from
// `scene.state`, where each prop stands and what cameras and lights hold from the scene topic, and
// the app adds what it holds itself (lighting, Render tab options, the view, render mode).

import { app } from '../state/app.svelte'
import { native } from '../state/native.svelte'
import { SCENE_VERSION, type SceneFigure, type SceneFile, type SceneMaterial, type SceneProp } from '../scene/sceneFile'
import type { CameraLens, PropInfo, Vec3 } from './props'

interface HostState {
  source: { rel?: string; path?: string }
  worn: { rel: string; visible: boolean; label: string; cloth?: { on: boolean | null; strength: number }; color?: string | null }[]
  morphs: Record<string, number>
  pose: { bone: string; kind: string; axis: string; value: number }[]
  materials: Record<string, Record<string, unknown>>
  materialPresets?: string[]
  /** The eye preset chosen, null for the character's own; absent while none was. */
  eyes?: string | null
  /** The same for the skin and the makeup. */
  skin?: string | null
  makeup?: string | null
  collision?: boolean
  dforce?: boolean
  dforceMode?: 'settle' | 'live' | 'gpu'
}

const round = (n: number, digits = 5) => +n.toFixed(digits)
const round3 = (v: number[] | undefined, d: Vec3): Vec3 => (v && v.length >= 3 ? [round(v[0]), round(v[1]), round(v[2])] : d)

/** The renderer's material edits, by material name, as the file keeps them. */
const fileMaterials = (m: HostState['materials']) => Object.fromEntries(Object.entries(m).map(([key, edits]) => [key, { edits: edits as never }]))
const hostMaterials = (m: Record<string, SceneMaterial>) => Object.fromEntries(Object.entries(m).filter(([, v]) => v.edits).map(([k, v]) => [k, v.edits]))

/** What `scene.restore` puts back on a figure, in its order: worn items, presets, skin, eyes, makeup, then edits. */
const restoreArgs = (id: string, f: SceneFigure) => ({
  prop: id,
  worn: f.worn,
  morphs: f.morphs,
  pose: f.pose,
  materialPresets: f.materialPresets,
  ...(f.eyes !== undefined ? { eyes: f.eyes } : {}),
  ...(f.skin !== undefined ? { skin: f.skin } : {}),
  ...(f.makeup !== undefined ? { makeup: f.makeup } : {}),
  materials: hostMaterials(f.materials),
  ...(f.collision !== undefined ? { collision: f.collision } : {}),
  ...(f.dforce !== undefined ? { dforce: f.dforce } : {}),
  ...(f.dforceMode !== undefined ? { dforceMode: f.dforceMode } : {}),
})

/** The lens of the free view, as the app last set it. */
function freeLens(): CameraLens {
  const c = app.settings.camera
  return { focalLength: c.focalLength, dof: c.dof, fStop: c.fStop, focusMode: c.focusMode, focusDistance: c.focusDistance, blades: c.blades, bladeRotation: c.bladeRotation }
}

/** One prop as a scene file records it: where it stands, and for a figure or model what the renderer knows of it. */
export async function recordProp(p: PropInfo): Promise<SceneProp> {
  const prop: SceneProp = {
    id: p.id,
    kind: p.kind,
    name: p.name,
    parent: p.parent,
    visible: p.visible,
    transform: {
      t: round3(p.transform.t, [0, 0, 0]),
      r: p.transform.r.map((n) => round(n, 7)) as [number, number, number, number],
      e: round3(p.transform.e, [0, 0, 0]),
      s: round3(p.transform.s, [1, 1, 1]),
    },
  }
  if (p.kind === 'figure' || p.kind === 'model') {
    const host = await native.cmd<HostState>('scene.state', { prop: p.id })
    prop.source = {
      path: host.source.path ?? null,
      rel: host.source.rel ?? null,
      format: p.kind === 'model' ? (host.source.path?.split('.').pop()?.toLowerCase() ?? 'gltf') : 'duf',
    }
    if (p.kind === 'figure')
      prop.figure = {
        worn: host.worn,
        morphs: host.morphs,
        pose: host.pose as NonNullable<SceneProp['figure']>['pose'],
        // the renderer's edits are the panel's own values, by material name
        materials: fileMaterials(host.materials),
        materialPresets: host.materialPresets ?? [],
        ...(host.eyes !== undefined ? { eyes: host.eyes } : {}),
        ...(host.skin !== undefined ? { skin: host.skin } : {}),
        ...(host.makeup !== undefined ? { makeup: host.makeup } : {}),
        ...(host.collision !== undefined ? { collision: host.collision } : {}),
        ...(host.dforce !== undefined ? { dforce: host.dforce } : {}),
        ...(host.dforceMode !== undefined ? { dforceMode: host.dforceMode } : {}),
      }
    else prop.model = { materials: fileMaterials(host.materials) }
  }
  if (p.camera) prop.camera = { ...p.camera }
  if (p.light) prop.light = { ...p.light }
  return prop
}

/** The scene as a file records it, or null when the scene is empty. */
export async function nativeScene(): Promise<SceneFile | null> {
  const props = native.props
  if (!props.length) return null
  const out: SceneProp[] = []
  for (const p of props) out.push(await recordProp(p))
  const cam = native.topics.camera as { position?: number[]; target?: number[]; up?: number[]; free?: { position?: number[]; target?: number[]; up?: number[] } } | undefined
  // looking through a camera, the free view is where it was left
  const free = cam?.free ?? cam
  const render = native.topics.render as { mode?: string } | undefined
  return {
    version: SCENE_VERSION,
    app: 'Figure Viewer',
    subdivision: app.settings.subdivision,
    props: out,
    view: {
      active: native.viewCamera,
      free: { position: round3(free?.position, [0, 1, 3]), target: round3(free?.target, [0, 1, 0]), up: round3(free?.up, [0, 1, 0]), lens: freeLens() },
    },
    lighting: { ...app.lighting, hdri: app.settings.hdri },
    raster: { ...app.raster },
    render: { mode: render?.mode === 'rtx' ? 'rtx' : 'raster', rtxSkinMode: app.settings.rtxSkinMode },
  }
}

/**
 * When each step of a scene open finished, counted from its start, for the renderer's timing log
 * (`app.timing`): the part of an open the renderer's own timers do not see.
 */
export class OpenTimes {
  private readonly start = performance.now()
  readonly lines: string[] = []
  mark(step: string) {
    this.lines.push(`${step} at ${Math.round(performance.now() - this.start)} ms`)
  }
  /** Into the log; a renderer from before `app.timing` ignores it. */
  send() {
    this.mark('done')
    void native.cmd('app.timing', { lines: this.lines }, { touch: false, record: false }).catch(() => {})
  }
}

/** The prop a load job made, from its end state. */
async function loadedProp(answer: { job?: unknown; prop?: string } | undefined): Promise<string> {
  if (answer?.prop) return answer.prop
  if (answer?.job === undefined) throw new Error('the renderer did not start a load')
  const done = await native.waitJob(answer.job)
  const id = done.prop
  if (typeof id !== 'string') throw new Error('the load added nothing to the scene')
  return id
}

/**
 * Puts one recorded prop back into the scene (undoing its removal): loads it, sets where it stands,
 * what it rides on and what it holds, and returns its new id. Its commands are not recorded for undo.
 */
export async function restoreProp(p: SceneProp, parent: string | null): Promise<string> {
  const quiet = { record: false } as const
  let answer: { job?: unknown; prop?: string }
  if (p.kind === 'figure' || p.kind === 'model') {
    const s = p.source!
    answer = await native.cmd('prop.add', s.rel && p.kind === 'figure' ? { rel: s.rel } : { path: s.path ?? s.rel }, quiet)
  } else answer = await native.cmd('prop.add', { kind: p.kind, name: p.name, ...(p.light ? { type: p.light.type } : {}) }, quiet)
  const id = await loadedProp(answer)
  await native.cmd('prop.set', { prop: id, name: p.name, visible: p.visible, parent }, quiet)
  const t = p.transform
  await native.cmd('prop.set', { prop: id, transform: { t: t.t, r: t.r, ...(t.e ? { e: t.e } : {}), s: t.s }, ...(p.camera ? { camera: p.camera } : {}), ...(p.light ? { light: p.light } : {}) }, quiet)
  if (p.figure) {
    const restore = await native.cmd<{ job?: unknown }>('scene.restore', restoreArgs(id, p.figure), quiet)
    if (restore?.job !== undefined) await native.waitJob(restore.job)
  } else if (p.model) await native.cmd('scene.restore', { prop: id, materials: hostMaterials(p.model.materials) }, quiet)
  return id
}

/**
 * Opens what a scene file lists, in place of the scene there is, and puts everything it recorded
 * back. In the renderer's history opening it is one step, `label`; the autosaved copy after a crash
 * starts that history again, the one it had having gone with the renderer. In the app's own history
 * opening a file is not an edit to undo, and the history before it was of another scene; except with
 * `keepHistory` (the autosaved copy), when it was of this scene and its props answer to their new ids.
 */
export async function applyNativeScene(scene: SceneFile, opts: { keepHistory?: boolean; times?: OpenTimes; label?: string } = {}) {
  native.history = false
  let ids = new Map<string, string>()
  const history = (cmd: string, args: Record<string, unknown> = {}) => native.cmd(cmd, args).catch((e) => console.warn(`[scene] ${cmd}`, e))
  try {
    await history('history.begin', { label: opts.label ?? 'Open scene' })
    ids = await openScene(scene, opts.times)
    // the file's lighting goes out a frame after it is set: in the step too
    await native.lightingSent()
  } finally {
    await history('history.end')
    if (opts.keepHistory) await history('history.clear')
    native.history = true
    if (opts.keepHistory) native.onHistoryRemap?.(ids)
    else native.onHistoryReset?.()
  }
}

/** Returns the file's prop ids mapped to the ones the renderer gave them. */
async function openScene(scene: SceneFile, times?: OpenTimes): Promise<Map<string, string>> {
  app.updateSettings({ subdivision: scene.subdivision ?? app.settings.subdivision })
  await native.applySettings()
  times?.mark('settings')
  await native.cmd('scene.clear')
  times?.mark('clear')

  // everything loads at once; the file's ids map to the new ones as each arrives
  const ids = new Map<string, string>()
  const problems: string[] = []
  // each prop's restore goes as soon as it is in: a figure's worn items take seconds, and need
  // neither its parent nor where it stands
  const restores: Promise<void>[] = []
  const restore = async (p: SceneProp, id: string) => {
    try {
      if (p.figure) {
        const answer = await native.cmd<{ job?: unknown }>('scene.restore', restoreArgs(id, p.figure))
        if (answer?.job !== undefined) await native.waitJob(answer.job)
        times?.mark(`restored ${p.name}`)
      } else if (p.model) await native.cmd('scene.restore', { prop: id, materials: hostMaterials(p.model.materials) })
    } catch (e) {
      problems.push(`${p.name}: ${(e as Error).message ?? e}`)
    }
  }
  await Promise.all(
    scene.props.map(async (p) => {
      try {
        let answer: { job?: unknown; prop?: string }
        if (p.kind === 'figure' || p.kind === 'model') {
          const s = p.source!
          // a figure's worn files are read from the start of its load (a renderer from before
          // `prefetch` ignores it)
          const prefetch = [...new Set(p.figure?.worn.map((w) => w.rel) ?? [])]
          answer = await native.cmd('prop.add', s.rel && p.kind === 'figure' ? { rel: s.rel, ...(prefetch.length ? { prefetch } : {}) } : { path: s.path ?? s.rel })
        } else answer = await native.cmd('prop.add', { kind: p.kind, name: p.name, ...(p.light ? { type: p.light.type } : {}) })
        const id = await loadedProp(answer)
        if (p.kind === 'figure' || p.kind === 'model') times?.mark(`added ${p.name}`)
        ids.set(p.id, id)
        restores.push(restore(p, id))
      } catch (e) {
        problems.push(`${p.name}: ${(e as Error).message ?? e}`)
      }
    }),
  )
  times?.mark('all added')
  // what each rides on and the order the file has them in, then where each stands. The parent goes
  // first: a new parent keeps the prop where it is in the world, so the file's transform, relative to
  // the parent, has to come after it.
  for (const p of scene.props) {
    const id = ids.get(p.id)
    if (!id) continue
    try {
      await native.cmd('prop.set', { prop: id, name: p.name, visible: p.visible, parent: p.parent ? (ids.get(p.parent) ?? null) : null })
    } catch (e) {
      problems.push(`${p.name}: ${(e as Error).message ?? e}`)
    }
  }
  // the loads arrive in any order: the file's order goes in one command, one composition. A renderer
  // from before scene.order takes each prop's place in turn.
  const order = scene.props.map((p) => ids.get(p.id)).filter((id): id is string => !!id)
  try {
    await native.cmd('scene.order', { order })
  } catch {
    for (const [i, id] of order.entries()) await native.cmd('prop.set', { prop: id, order: i }).catch(() => {})
  }
  for (const p of scene.props) {
    const id = ids.get(p.id)
    if (!id) continue
    const t = p.transform
    try {
      await native.cmd('prop.set', {
        prop: id,
        // the rotation itself; the degrees only say how the panel showed it
        transform: { t: t.t, r: t.r, ...(t.e ? { e: t.e } : {}), s: t.s },
        ...(p.camera ? { camera: p.camera } : {}),
        ...(p.light ? { light: p.light } : {}),
      })
    } catch (e) {
      problems.push(`${p.name}: ${(e as Error).message ?? e}`)
    }
  }
  times?.mark('placed')

  // the look and the view need no figure: they go while the worn items are still being made, not after
  if (scene.lighting) {
    const { hdri, envName: _envName, ...rest } = scene.lighting
    app.updateSettings({ hdri: hdri ?? null })
    app.setLighting(rest)
  }
  if (scene.raster) {
    const { shadows, ground, shadowSize, contactHardening, toneMap, exposure } = scene.raster
    app.setRaster(Object.fromEntries(Object.entries({ shadows, ground, shadowSize, contactHardening, toneMap, exposure }).filter(([, v]) => v !== undefined)))
  }
  if (scene.view) {
    const free = scene.view.free
    try {
      await native.cmd('view.use', { camera: null })
      // a file from before aperture blades: a round aperture, not the one the app has now
      app.setCamera({ ...free.lens, blades: free.lens.blades ?? 0, bladeRotation: free.lens.bladeRotation ?? 0 }, { free: true })
      await native.cmd('camera.goto', { position: free.position, target: free.target, up: free.up ?? [0, 1, 0], focalLength: free.lens.focalLength })
      const active = scene.view.active ? ids.get(scene.view.active) : undefined
      if (active) await native.cmd('view.use', { camera: active })
    } catch (e) {
      problems.push(`The view: ${(e as Error).message ?? e}`)
    }
  }
  times?.mark('view')
  await native.setMode(scene.render?.mode === 'rtx' ? 'rtx' : 'raster').catch((e) => problems.push(`The render mode: ${(e as Error).message ?? e}`))
  times?.mark('render mode')
  await Promise.all(restores)
  times?.mark('all restored')
  for (const p of problems.slice(0, 5)) app.notify(p, 'warn', 9000)
  if (problems.length > 5) app.notify(`${problems.length - 5} more problems opening the scene; the console lists them all.`, 'warn', 9000)
  if (problems.length) console.warn('[scene] problems opening the scene', problems)
  return ids
}
