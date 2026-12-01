// The scene file (.fvscene) on the native path: the renderer owns the props, so what it knows of a
// figure or model (how it was opened, what it wears, dials, pose, material edits) comes from
// `scene.state`, where each prop stands and what cameras and lights hold from the scene topic, and
// the app adds what it holds itself (lighting, Render tab options, the view, the skin model).

import { app } from '../state/app.svelte'
import { cloudsFromBefore, defaultLighting, defaultRaster, identityGrade } from '../options'
import { backdropFromRaster, readBackdrop } from './backdrop'
import { foldLook, readGrade, readLook } from '../imageLooks'
import { neutralMix } from '../lightMix'
import { native } from '../state/native.svelte'
import { SCENE_VERSION, sceneSubdivision, type SceneContact, type SceneRain, type SceneFigure, type ScenePhysics, type SceneSecondary, type SceneSoft, type SceneDforceHair, type SceneAnimation, type SceneFile, type SceneMaterial, type SceneProp } from '../scene/sceneFile'
import { isDaz, type CameraLens, type PropInfo, type Vec3 } from './props'
import { remappedLinkLists, withoutLinkLists } from './lightLink'

interface HostState {
  nodes?: SceneProp['nodes']
  source: { rel?: string; path?: string }
  worn: { rel: string; visible: boolean; label: string; cloth?: { on: boolean | null; strength: number }; color?: string | null; id?: number; key?: string; tight?: number; fit?: 'common' }[]
  morphs: Record<string, number>
  pose: { bone: string; kind: string; axis: string; value: number }[]
  materials: Record<string, Record<string, unknown>>
  materialPresets?: string[]
  materialPresetsOver?: string[]
  /** The eye preset chosen, null for the character's own; absent while none was. */
  eyes?: string | null
  /** The same for the skin and the makeup. */
  skin?: string | null
  makeup?: string | null
  /** The tattoos on the skin, bottom up; absent when none are on. */
  tattoos?: { rel: string; on?: boolean; opacity?: number }[]
  /** The shader presets chosen for surfaces, by material name; absent when none are. */
  shaders?: Record<string, { rel: string; options: string[] }>
  collision?: boolean
  contact?: SceneContact
  rain?: SceneRain
  physics?: ScenePhysics
  secondary?: SceneSecondary
  soft?: SceneSoft
  animation?: SceneAnimation
  dforce?: boolean
  dforceMode?: 'settle' | 'live' | 'gpu'
  dforceLight?: boolean
  dforceHair?: SceneDforceHair
}

const round =(n: number, digits = 5) => +n.toFixed(digits)
const round3 = (v: number[] | undefined, d: Vec3): Vec3 => (v && v.length >= 3 ? [round(v[0]), round(v[1]), round(v[2])] : d)

/** The renderer's material edits, by material name, as the file keeps them. */
const fileMaterials = (m: HostState['materials']) => Object.fromEntries(Object.entries(m).map(([key, edits]) => [key, { edits: edits as never }]))
const hostMaterials = (m: Record<string, SceneMaterial>) => Object.fromEntries(Object.entries(m).filter(([, v]) => v.edits).map(([k, v]) => [k, v.edits]))

/** What `scene.restore` puts back on a figure, in its order: worn items, presets, skin, eyes, makeup, tattoos, shaders, then edits. */
const restoreArgs = (id: string, f: SceneFigure) => ({
  prop: id,
  worn: f.worn,
  morphs: f.morphs,
  pose: f.pose,
  materialPresets: f.materialPresets,
  ...(f.materialPresetsOver !== undefined ? { materialPresetsOver: f.materialPresetsOver } : {}),
  ...(f.eyes !== undefined ? { eyes: f.eyes } : {}),
  ...(f.skin !== undefined ? { skin: f.skin } : {}),
  ...(f.makeup !== undefined ? { makeup: f.makeup } : {}),
  ...(f.tattoos !== undefined ? { tattoos: f.tattoos } : {}),
  ...(f.shaders !== undefined ? { shaders: f.shaders } : {}),
  materials: hostMaterials(f.materials),
  ...(f.collision !== undefined ? { collision: f.collision } : {}),
  ...(f.contact !== undefined ? { contact: f.contact } : {}),
  ...(f.rain !== undefined ? { rain: f.rain } : {}),
  ...(f.physics !== undefined ? { physics: f.physics } : {}),
  ...(f.secondary !== undefined ? { secondary: f.secondary } : {}),
  ...(f.soft !== undefined ? { soft: f.soft } : {}),
  ...(f.animation !== undefined ? { animation: f.animation } : {}),
  ...(f.dforce !== undefined ? { dforce: f.dforce } : {}),
  ...(f.dforceMode !== undefined ? { dforceMode: f.dforceMode } : {}),
  ...(f.dforceLight !== undefined ? { dforceLight: f.dforceLight } : {}),
  ...(f.dforceHair !== undefined ? { dforceHair: f.dforceHair } : {}),
})

/** The lens of the free view, as the app last set it. */
function freeLens(): CameraLens {
  const c = app.settings.camera
  return { focalLength: c.focalLength, dof: c.dof, fStop: c.fStop, focusMode: c.focusMode, focusDistance: c.focusDistance, blades: c.blades, bladeRotation: c.bladeRotation, flash: c.flash }
}

/** One prop as a scene file records it: where it stands, and for a DAZ object or a model what the renderer knows of it. */
export async function recordProp(p: PropInfo): Promise<SceneProp> {
  const prop: SceneProp = {
    id: p.id,
    kind: p.kind,
    name: p.name,
    parent: p.parent,
    ...(p.parent && p.bone ? { bone: p.bone } : {}),
    visible: p.visible,
    ...(p.offCamera ? { offCamera: true } : {}),
    transform: {
      t: round3(p.transform.t, [0, 0, 0]),
      r: p.transform.r.map((n) => round(n, 7)) as [number, number, number, number],
      e: round3(p.transform.e, [0, 0, 0]),
      s: round3(p.transform.s, [1, 1, 1]),
    },
  }
  if (isDaz(p.kind) || p.kind === 'model') {
    const host = await native.cmd<HostState>('scene.state', { prop: p.id })
    prop.source = {
      path: host.source.path ?? null,
      rel: host.source.rel ?? null,
      format: p.kind === 'model' ? (host.source.path?.split('.').pop()?.toLowerCase() ?? 'gltf') : 'duf',
    }
    if (isDaz(p.kind))
      prop.figure = {
        worn: host.worn,
        morphs: host.morphs,
        pose: host.pose as NonNullable<SceneProp['figure']>['pose'],
        // the renderer's edits are the panel's own values, by material name
        materials: fileMaterials(host.materials),
        materialPresets: host.materialPresets ?? [],
        ...(host.materialPresetsOver !== undefined ? { materialPresetsOver: host.materialPresetsOver } : {}),
        ...(host.eyes !== undefined ? { eyes: host.eyes } : {}),
        ...(host.skin !== undefined ? { skin: host.skin } : {}),
        ...(host.makeup !== undefined ? { makeup: host.makeup } : {}),
        ...(host.tattoos !== undefined ? { tattoos: host.tattoos } : {}),
        ...(host.shaders !== undefined ? { shaders: host.shaders } : {}),
        ...(host.collision !== undefined ? { collision: host.collision } : {}),
        ...(host.contact !== undefined ? { contact: host.contact } : {}),
        ...(host.rain !== undefined ? { rain: host.rain } : {}),
        ...(host.physics !== undefined ? { physics: host.physics } : {}),
        ...(host.secondary !== undefined ? { secondary: host.secondary } : {}),
        ...(host.soft !== undefined ? { soft: host.soft } : {}),
        ...(host.animation !== undefined ? { animation: host.animation } : {}),
        ...(host.dforce !== undefined ? { dforce: host.dforce } : {}),
        ...(host.dforceMode !== undefined ? { dforceMode: host.dforceMode } : {}),
        ...(host.dforceLight !== undefined ? { dforceLight: host.dforceLight } : {}),
        ...(host.dforceHair !== undefined ? { dforceHair: host.dforceHair } : {}),
      }
    else prop.model = { materials: fileMaterials(host.materials) }
    if (host.nodes && Object.keys(host.nodes).length) prop.nodes = host.nodes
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
  const cam = native.topics.get('camera') as { position?: number[]; target?: number[]; up?: number[]; free?: { position?: number[]; target?: number[]; up?: number[] } } | undefined
  // looking through a camera, the free view is where it was left
  const free = cam?.free ?? cam
  return {
    version: SCENE_VERSION,
    app: 'Figure Viewer',
    subdivision: app.subdivision,
    props: out,
    view: {
      active: native.viewCamera,
      free: { position: round3(free?.position, [0, 1, 3]), target: round3(free?.target, [0, 1, 0]), up: round3(free?.up, [0, 1, 0]), lens: freeLens() },
    },
    lighting: { ...app.lighting, hdri: app.settings.hdri },
    raster: { ...app.raster },
    backdrop: { ...app.backdrop },
    render: { rtxSkinMode: app.settings.rtxSkinMode },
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
    void native.cmd('app.timing', { lines: this.lines }, { touch: false }).catch(() => {})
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
 * Opens what a scene file lists, in place of the scene there is, and puts everything it recorded
 * back. In the renderer's history opening it is one step, `label`.
 */
export async function applyNativeScene(scene: SceneFile, opts: { times?: OpenTimes; label?: string } = {}): Promise<string[]> {
  const history = (cmd: string, args: Record<string, unknown> = {}) => native.cmd(cmd, args, OWN).catch((e) => console.warn(`[scene] ${cmd}`, e))
  native.openingScene = true
  try {
    await history('history.begin', { label: opts.label ?? 'Open scene', open: true })
    const problems = await openScene(scene, opts.times)
    // the file's lighting and backdrop go out a frame after they are set: in the step too
    await native.lightingSent()
    await native.backdropSent()
    return problems
  } finally {
    native.openingScene = false
    await history('history.end')
  }
}

/**
 * The scene just opened from `path` is the one on screen. Whole, it is that file's, and saved. With
 * `problems` it holds less than the file, and a save over the file would lose the rest for good: it
 * has no file, so Save asks where, and it stays unsaved.
 */
export function adoptOpenedScene(path: string, name: string, problems: string[]) {
  if (!problems.length) {
    app.scenePath = path
    native.markSaved({ quiet: true })
    app.notify(`Loaded scene ${name}`)
    return
  }
  app.scenePath = null
  native.markUnsaved()
  const what = problems.length === 1 ? '1 thing' : `${problems.length} things`
  app.notify(`${name} opened without ${what} it holds. Save asks for a new name, so that file keeps them.`, 'error')
}

/** The open's own commands: what native.cmd refuses of anything else while a scene opens. */
const OWN = { opening: true }

/** What could not be put back, for the caller; the ones only this function hears of are shown here. */
async function openScene(scene: SceneFile, times?: OpenTimes): Promise<string[]> {
  // the scene's own figures load at its level; the Render tab's setting stays the user's
  const before = app.sceneSubdivision
  app.sceneSubdivision = sceneSubdivision(scene.subdivision)
  try {
    await native.applySettings()
    times?.mark('settings')
    // (a saved view stays: the first thing to come isn't framed)
    await native.cmd('scene.clear', scene.view ? { keepView: true } : {}, OWN)
  } catch (e) {
    // nothing of the file came: the scene there is keeps the level it had
    app.sceneSubdivision = before
    await native.applySettings().catch(() => {})
    throw e
  }
  times?.mark('clear')
  const problems: string[] = []

  // the look and the view first, so what comes shows as the file has it from its first frame. The skin
  // model first of all: a figure asks for its textures by it, and would be lowered again for another
  await native.setSkin().catch((e) => problems.push(`The skin model: ${(e as Error).message ?? e}`))
  times?.mark('skin model')
  if (scene.lighting) {
    const { hdri, envName: _envName, ...rest } = scene.lighting
    app.updateSettings({ hdri: hdri ?? null })
    // a file from before the physical sky's clock had its exposure as it was saved; one from before
    // clouds, a clear sky; one from before haze, clear air
    const clear = {
      hazeEnabled: false,
      hazeVisibility: defaultLighting.hazeVisibility,
      hazeGlow: defaultLighting.hazeGlow,
      hazeHeight: 0,
      hazePatches: 0,
      cloudCoverage: 0,
      cloudThickness: defaultLighting.cloudThickness,
      cloudSeed: 0,
      cloudType: defaultLighting.cloudType,
      cloudMidCoverage: 0,
      cloudHighCoverage: 0,
      cloudDrift: 0,
      cloudDriftFrom: defaultLighting.cloudDriftFrom,
      skyVisibility: 0,
      // one from before the light mix, every group as it is lit
      mix: neutralMix(),
      mixKeep: false,
    }
    app.setLighting(cloudsFromBefore({ ...clear, ...rest, exposureFollowsSun: 'exposureFollowsSun' in rest && rest.exposureFollowsSun }))
    // the file's lighting is its own, not a change from the preset put on before it
    app.lightingPreset = null
  }
  if (scene.raster) {
    const { ground, groundWater, groundRipples, groundDepth, groundWaves, toneMap, exposure, exposureMode, shutter, iso, whiteBalance, tint, contrast, saturation, vignette, grade, bloom, star, localShadows, localHighlights, adaptExposure, toe, shoulder, highlightsToWhite } = scene.raster
    const { look, lookStrength } = scene.raster as { look?: unknown; lookStrength?: unknown }
    // a file from before the camera's settings looks as it did: simple exposure, neutral colour; one
    // from before water on the ground, dry; one from before looks, none
    const before = { exposureMode: 'simple' as const, whiteBalance: 6500, tint: 0, contrast: 1, saturation: 1, vignette: 0, groundWater: 0, groundRipples: defaultRaster.groundRipples, groundDepth: defaultRaster.groundDepth, groundWaves: defaultRaster.groundWaves, grade: identityGrade, bloom: 0, star: 0, localShadows: 0, localHighlights: 0, adaptExposure: false, toe: 0.5, shoulder: 0.5, highlightsToWhite: 0.5 }
    const saved = { ground, groundWater, groundRipples, groundDepth, groundWaves, toneMap, exposure, exposureMode, shutter, iso, whiteBalance, tint, contrast, saturation, vignette, grade: grade === undefined ? undefined : readGrade(grade), bloom, star, localShadows, localHighlights, adaptExposure: typeof adaptExposure === 'boolean' ? adaptExposure : undefined, toe, shoulder, highlightsToWhite }
    const raster = { ...before, ...Object.fromEntries(Object.entries(saved).filter(([, v]) => v !== undefined)) }
    // one from before looks were the sliders' has a look over them at a strength: it folds into them,
    // the picture as it was
    const old = look === undefined ? null : readLook(look)
    if (old) Object.assign(raster, foldLook(raster, old, typeof lookStrength === 'number' && Number.isFinite(lookStrength) ? Math.min(1, Math.max(0, lookStrength)) : 1))
    app.setRaster(raster)
  }
  // the land round the scene, whole: a file from before the World tab has it among its raster options,
  // and one from before backdrops stands on the floor alone
  app.setBackdrop(readBackdrop(scene.backdrop ?? backdropFromRaster(scene.raster)))
  if (scene.view) {
    const free = scene.view.free
    try {
      await native.cmd('view.use', { camera: null })
      // a file from before aperture blades or the flash: a round aperture and no flash, not the ones the app has now
      app.setCamera({ ...free.lens, blades: free.lens.blades ?? 0, bladeRotation: free.lens.bladeRotation ?? 0, flash: free.lens.flash ?? 0 }, { free: true })
      await native.cmd('camera.goto', { position: free.position, target: free.target, up: free.up ?? [0, 1, 0], focalLength: free.lens.focalLength })
    } catch (e) {
      problems.push(`The view: ${(e as Error).message ?? e}`)
    }
  }
  times?.mark('free view')

  // everything loads at once; the file's ids map to the new ones as each arrives
  const ids = new Map<string, string>()
  const restoreProblems: string[] = []  // the renderer gave notice of these
  // each prop's restore goes as soon as it is in: a figure's worn items take seconds, and need
  // neither its parent nor where it stands
  const restores: Promise<void>[] = []
  const restore = async (p: SceneProp, id: string) => {
    try {
      if (p.figure) {
        // the kind the user treated it as: one the library reads alone comes with the add
        const answer = await native.cmd<{ job?: unknown }>(
          'scene.restore',
          { ...restoreArgs(id, p.figure), ...(isDaz(p.kind) ? { kind: p.kind } : {}), ...(p.nodes ? { nodes: p.nodes } : {}) },
          OWN,
        )
        if (answer?.job !== undefined) {
          const end = (await native.waitJob(answer.job)) as { problems?: string[] }
          restoreProblems.push(...(end.problems ?? []))
        }
        times?.mark(`restored ${p.name}`)
      } else if (p.model) {
        const answer = await native.cmd<{ problems?: string[] } | null>('scene.restore', { prop: id, materials: hostMaterials(p.model.materials), ...(p.nodes ? { nodes: p.nodes } : {}) }, OWN)
        restoreProblems.push(...(answer?.problems ?? []))
      }
    } catch (e) {
      problems.push(`${p.name}: ${(e as Error).message ?? e}`)
    }
  }
  const standing = (p: SceneProp) => {
    const t = p.transform
    // the rotation itself; the degrees only say how the panel showed it
    return { transform: { t: t.t, r: t.r, ...(t.e ? { e: t.e } : {}), s: t.s } }
  }
  // a DAZ object or a model loads from its file; a camera, a light or a group is made at once
  const loads = (p: SceneProp) => isDaz(p.kind) || p.kind === 'figure' || p.kind === 'model'
  // each prop is made as the file has it. Where one that rides on another stands is relative to that
  // one, which may not be here yet: it comes with its parent, below
  const add = async (p: SceneProp) => {
    try {
      const place = { name: p.name, visible: p.visible, ...(p.offCamera ? { offCamera: true } : {}), ...(p.camera ? { camera: p.camera } : {}), ...(p.light ? { light: withoutLinkLists(p.light) } : {}), ...(p.parent ? {} : standing(p)) }
      let answer: { job?: unknown; prop?: string }
      if (loads(p)) {
        const s = p.source!
        // a figure's worn files are read from the start of its load
        const prefetch = [...new Set(p.figure?.worn.map((w) => w.rel) ?? [])]
        // a DAZ object says what it is (a file from before the kinds says "figure": the renderer reads it)
        const kind = isDaz(p.kind) ? { kind: p.kind } : {}
        answer = await native.cmd('prop.add', s.rel && p.kind !== 'model' ? { rel: s.rel, place, ...kind, ...(prefetch.length ? { prefetch } : {}) } : { path: s.path ?? s.rel, place, ...kind }, OWN)
      } else answer = await native.cmd('prop.add', { kind: p.kind, name: p.name, place, ...(p.light ? { type: p.light.type } : {}) }, OWN)
      const id = await loadedProp(answer)
      if (loads(p)) times?.mark(`added ${p.name}`)
      ids.set(p.id, id)
      restores.push(restore(p, id))
    } catch (e) {
      problems.push(`${p.name}: ${(e as Error).message ?? e}`)
    }
  }
  const made = Promise.all(scene.props.filter((p) => !loads(p)).map(add))
  const loaded = Promise.all(scene.props.filter(loads).map(add))
  // a camera is there at once: looking through it needn't wait for the figures
  await made
  if (scene.view?.active) {
    const active = ids.get(scene.view.active)
    if (active) await native.cmd('view.use', { camera: active }).catch((e) => problems.push(`The view: ${(e as Error).message ?? e}`))
  }
  times?.mark('view')
  await loaded
  times?.mark('all added')
  // what each rides on (a figure's bone too), then where it stands, in that order: a new parent keeps
  // the prop where it is in the world, so the file's transform, relative to the parent, has to come after it
  for (const p of scene.props) {
    const id = ids.get(p.id)
    if (!id || !p.parent) continue
    try {
      const parent = ids.get(p.parent) ?? null
      await native.cmd('prop.set', { prop: id, parent }, OWN)
      // on its own: a bone the figure hasn't leaves the prop on the figure, the rest set
      if (parent && p.bone) await native.cmd('prop.set', { prop: id, bone: p.bone })
      await native.cmd('prop.set', { prop: id, ...standing(p) })
    } catch (e) {
      problems.push(`${p.name}: ${(e as Error).message ?? e}`)
    }
  }
  // what a lamp lights and what shadows it: the file lists its own ids, the scene's once all are in
  for (const p of scene.props) {
    const id = ids.get(p.id)
    const lists = id && p.light ? remappedLinkLists(p.light, ids) : null
    if (lists) await native.cmd('prop.set', { prop: id, light: lists }, OWN).catch((e) => problems.push(`${p.name}: ${(e as Error).message ?? e}`))
  }
  // the loads arrive in any order: the file's order goes in one command, one composition. A renderer
  // from before scene.order takes each prop's place in turn.
  const order = scene.props.map((p) => ids.get(p.id)).filter((id): id is string => !!id)
  try {
    await native.cmd('scene.order', { order }, OWN)
  } catch {
    for (const [i, id] of order.entries()) await native.cmd('prop.set', { prop: id, order: i }).catch(() => {})
  }
  times?.mark('placed')
  await Promise.all(restores)
  times?.mark('all restored')
  for (const p of problems.slice(0, 5)) app.notify(p, 'warn', 9000)
  if (problems.length > 5) app.notify(`${problems.length - 5} more problems opening the scene; the console lists them all.`, 'warn', 9000)
  if (problems.length) console.warn('[scene] problems opening the scene', problems)
  return [...problems, ...restoreProblems]
}
