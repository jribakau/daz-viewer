// The app's scene file (.fvscene): a JSON record of everything the viewer shows that it can put
// back by itself. Every prop of the scene (a DAZ figure, a model, a camera, a light) is stored with
// where it stands and what it rides on; figures and models as where they came from, not as
// geometry, with the state the panels edit: what a figure wears, dial values, pose channels,
// material edits. Then lighting, the backdrop, the view, render options and the skin model.
// native/scene.ts writes and applies it.
//
// Morph dials are stored whole (every non-zero dial), not as a diff: a character preset sets
// hundreds of dials at load, and whether the user moved one later makes no difference to what
// the figure looks like. Pose channels are stored where they differ from what loaded.
//
// Version 2 is the scene of props. Files from before it (one figure, version 1) are not read.
// Version 3 names each prop's kind: a character, a creature, a vehicle, a set, a prop or a group beside
// models, cameras and lights. A version 2 file reads as it is: its DAZ objects say "figure", and the
// renderer reads what each is from its file.

import type { BackdropOptions, LightingState, RasterOptions } from '../options'
import type { Settings } from '../ipc'
import { DAZ_KINDS, type CameraLens, type PropCamera, type PropKind, type PropLight, type Vec3 } from '../native/props'

export const SCENE_EXTENSION = 'fvscene'
export const SCENE_VERSION = 3
/** The versions this build reads. */
const READS = [2, 3]

/** A scene file's Subdivision, if it is one the Render tab offers (0 to 2); else null, the setting's. */
export const sceneSubdivision = (value: unknown): number | null => (typeof value === 'number' && Number.isInteger(value) && value >= 0 && value <= 2 ? value : null)

/** Opening a scene file is one step of the renderer's history, named this. */
export const openStepLabel = (fileName: string) => `Open ${fileName.replace(/\.fvscene$/i, '')}`

export type PoseChannelKind = 'rotation' | 'translation' | 'scale'

export interface SceneMaterial {
  /** The Material panel's edits, as `material.set` takes them. */
  edits?: Record<string, unknown>
}

/** A DAZ object's part of the file: what it wears, its dials, pose and surfaces (named `figure` since version 2; any DAZ kind has one). */
export interface SceneFigure {
  /** Items put on from the content library (items in the figure's own file come with it). `cloth` is dForce on the item as the user set it: on (null leaves it to the file), the dynamics strength and, for strand hair, its volume (0 to 1; absent is the default). `id` is the item's number ("i:N"), which it goes back on under (renderer protocol 11 and on), and `key` the name its fit dials carry in `morphs` ("Loosen Neck@w3"), which it goes back on under too. `tight` is how skin tight it was made, 0 to 1; absent is as it was made. `fit` is 'common' for an item of another generation fitted through the common layer; absent is the old fit. */
  worn: { rel: string; visible: boolean; label: string; cloth?: { on: boolean | null; strength: number; volume?: number }; color?: string | null; id?: number; key?: string; tight?: number; fit?: 'common' }[]
  morphs: Record<string, number>
  pose: { bone: string; kind: PoseChannelKind; axis: string; value: number }[]
  materials: Record<string, SceneMaterial>
  /** Material presets opened onto the figure from the library, in order; applied before `materials`. */
  materialPresets: string[]
  /** Those laid over the skin or eyes chosen (a lash colour, a nail polish), which stay chosen: applied after them. Absent when there are none. */
  materialPresetsOver?: string[]
  /**
   * The eye preset chosen in the Material tab; null is the character's own. Applied after
   * `materialPresets`, before `materials`; absent when the eyes were never changed.
   */
  eyes?: string | null
  /** The same for the skin preset (applied before the eyes) and the makeup (after them). */
  skin?: string | null
  makeup?: string | null
  /** The tattoos on the skin, bottom up, over all of those. */
  tattoos?: { rel: string; on?: boolean; opacity?: number }[]
  /** The shader presets chosen for surfaces, by material name: a whole one ("" for none) and the options over it. Applied before `materials`. */
  shaders?: Record<string, { rel: string; options: string[] }>
  /** Whether worn items are pushed out of the posed body; absent leaves the renderer's default (on). */
  collision?: boolean
  /** The body's contact dents (renderer protocol 20); absent, as in a file from before them, opens with them off. */
  contact?: SceneContact
  /** Rain on the skin (renderer protocol 51); absent, as in a file from before it, the skin is dry. */
  rain?: SceneRain
  /** Physics mode (renderer protocol 21); absent, as in a file from before it, opens in Skeletal mode. */
  physics?: ScenePhysics
  /** The chest's soft bones (renderer protocol 24); absent, they're off. */
  secondary?: SceneSecondary
  /** Soft flesh (renderer protocol 27); absent, it's off. */
  soft?: SceneSoft
  /** The DAZ animation opened onto it; absent, none. `pose` is the pose it shows, at `time`. */
  animation?: SceneAnimation
  /** Whether dForce drapes the dynamic garments; absent leaves the renderer's default. */
  dforce?: boolean
  /** How: one settle once the pose stops changing, a step every frame, or that on the GPU; absent leaves the renderer's default. */
  dforceMode?: 'settle' | 'live' | 'gpu'
  /** Light cloth (renderer protocol 30): each garment simulates as a coarse copy of itself, its detail riding on it; absent, as in a file from before it, off. */
  dforceLight?: boolean
  /** Dynamic hair (renderer protocol 90, experimental): the strand hair simulated every frame, its pull toward its shape (1 as tuned) and its damping; absent, as in a file from before it, off. */
  dforceHair?: SceneDforceHair
}

/** Dynamic hair: on, its pull toward its shape (0 to 4, 1 as tuned), the share of its speed lost every 1/60 s (0 to 1), and
 * (protocol 91) the share of its strands drawn while it is on (0.1 to 1) and how many are simulated (512 to 8192), and
 * (protocol 92) how much it clings to the body (0 to 1); a number absent, as in a file from before it, is the renderer's default. */
export interface SceneDforceHair {
  on: boolean
  stiffness?: number
  damping?: number
  cling?: number
  density?: number
  strands?: number
}

/** Body contact: the body dents where a prop presses into it, and bulges around the dent by `bulge` of the volume pushed in, at least `reach` cm along the skin. `self` (protocol 29): its own parts press on one another too; absent, as in a file from before it, they don't. */
export interface SceneContact {
  on: boolean
  self?: boolean
  softness: number
  bulge: number
  reach: number
}

/** Rain on the skin: how hard (`amount`, 0.05 to 1), how long it rained (`time`, s), how long since it stopped (`dried`, s), and the `seed` its drops land by; the same give the same drops. */
export interface SceneRain {
  on: boolean
  amount?: number
  time?: number
  dried?: number
  seed?: number
}

/** Physics mode: the figure is a ragdoll whose motors hold its pose with `strength` (0 limp, 1 rigid), or a body group's own (`parts`, protocol 23); `physical` is where its parts were, by channel ("lShldrBend/rotation/z"). */
export interface ScenePhysics {
  on: boolean
  strength?: number
  parts?: Record<string, number>
  /** parts held where they are (protocol 26): the part's bone, and where its point and turn are held in the figure's root (cm) */
  pins?: { bone: string; turn: boolean; at: [number, number, number]; rotation: [number, number, number, number]; maxForce?: number }[]
  gravity?: boolean
  letFall?: boolean
  physical?: Record<string, number>
}

/** The chest's soft bones answer its motion: `bounce` how loose (0 firm, 1 loose), `damping` how soon they settle. */
/** Soft flesh: how soft each part is (0 held to the skin, 1 loosest) and how soon it settles. */
export interface SceneSoft {
  on: boolean
  softness?: Partial<Record<'chest' | 'glutes' | 'belly' | 'thighs', number>>
  damping?: number
}

/**
 * A DAZ animation on a figure: its file (a library path, or a path on disk outside the content
 * folders), where it was (s) and whether it played, and the pose it found where that isn't the one
 * the figure shows (what Stop and Remove put back): bone channels by "bone/kind/axis", dials by name.
 */
export interface SceneAnimation {
  rel?: string
  path?: string
  time?: number
  playing?: boolean
  before?: { bones?: Record<string, number>; dials?: Record<string, number> }
}

export interface SceneSecondary {
  on: boolean
  bounce?: number
  damping?: number
}

export interface SceneProp {
  /** The prop's id when it was saved: what `parent` and `view.active` refer to. */
  id: string
  /** "figure" in a version 2 file: a DAZ object whose kind the renderer reads from its file */
  kind: PropKind | 'figure'
  name: string
  parent: string | null
  /** The posable bone of the parent figure it rides on (renderer protocol 14), its transform relative to the bone; absent for the figure itself. */
  bone?: string
  visible: boolean
  /** Hidden from the camera alone (renderer protocol 74): it still shades, bounces light and shows in mirrors. Absent when the camera sees it. */
  offCamera?: boolean
  /** translation (metres), rotation as a quaternion x y z w and as the panel's degrees, scale */
  transform: { t: Vec3; r: [number, number, number, number]; e?: Vec3; s: Vec3 }
  /** a figure's or model's file: a DAZ library path, or a path on disk */
  source?: { path: string | null; rel: string | null; format: string }
  figure?: SceneFigure
  model?: { materials: Record<string, SceneMaterial> }
  camera?: PropCamera
  light?: PropLight
  /** Nodes inside it the Scene tab hid or moved (version 3), by the node's number in its "nodes/<prop>" topic: as scene.state gives them. */
  nodes?: Record<string, SceneNodeEdit>
}

export interface SceneNodeEdit {
  visible?: boolean
  /** hidden from the camera alone; absent when the camera sees it */
  offCamera?: boolean
  /** in its parent's space: metres, a quaternion x y z w, scale */
  transform?: { t: Vec3; r: [number, number, number, number]; s: Vec3 }
}

export interface SceneView {
  /** The camera prop the viewport looks through, or null for the free view. */
  active: string | null
  free: { position: Vec3; target: Vec3; up?: Vec3; lens: CameraLens }
}

export interface SceneFile {
  version: 2 | typeof SCENE_VERSION
  /** Name of the app that wrote it, for a reader that finds the file by chance. */
  app: 'Figure Viewer'
  subdivision: number
  props: SceneProp[]
  view: SceneView
  lighting: LightingState & { hdri: string | null }
  raster: RasterOptions
  /**
   * The land round the scene (the World tab). Absent from a file before 2026-11-12, which has it among
   * `raster` (`backdrop`, `backdropSeed` and so on) or, older still, has none.
   */
  backdrop?: BackdropOptions
  /** A file before 2026-11-02 also has the view it was saved in, `mode` "raster" or "rtx": the renderer path traces only now. */
  render: { rtxSkinMode: Settings['rtxSkinMode'] }
}

const isObj = (v: unknown): v is Record<string, unknown> => !!v && typeof v === 'object' && !Array.isArray(v)
const isVec3 = (v: unknown): v is Vec3 => Array.isArray(v) && v.length === 3 && v.every((n) => typeof n === 'number' && Number.isFinite(n))
const KINDS: (PropKind | 'figure')[] = [...DAZ_KINDS, 'group', 'model', 'camera', 'light', 'figure']
/** What loads from a file: a DAZ object (a version 2 file's "figure") or a model. */
const LOADS: (PropKind | 'figure')[] = [...DAZ_KINDS, 'model', 'figure']

/** Parses a scene file's text; throws with a readable message when it isn't one this version reads. */
export function parseScene(text: string): SceneFile {
  let doc: unknown
  try {
    doc = JSON.parse(text)
  } catch {
    throw new Error('not a JSON file')
  }
  if (!isObj(doc) || (doc.app !== 'Figure Viewer' && !isObj(doc.model))) throw new Error('not a Figure Viewer scene file')
  if (doc.version === 1 || (doc.version === undefined && isObj(doc.model)))
    throw new Error('it was saved by an older Figure Viewer, with one figure in it, and is no longer supported')
  if (!READS.includes(doc.version as number))
    throw new Error(`scene file version ${String(doc.version)} is not supported (this build reads versions ${READS.join(' and ')})`)
  if (!Array.isArray(doc.props)) throw new Error('not a Figure Viewer scene file: it lists no props')
  const s = doc as unknown as SceneFile
  // hand-edited files: a prop that can't be read is left out; absent sections apply nothing
  s.props = s.props.filter((p): p is SceneProp => isObj(p) && typeof p.id === 'string' && KINDS.includes(p.kind as PropKind))
  for (const p of s.props) {
    p.name = typeof p.name === 'string' ? p.name : p.kind
    p.parent = typeof p.parent === 'string' ? p.parent : null
    p.visible = p.visible !== false
    if (p.offCamera !== true) delete p.offCamera
    const t = isObj(p.transform) ? p.transform : ({} as Partial<SceneProp['transform']>)
    p.transform = {
      t: isVec3(t.t) ? t.t : [0, 0, 0],
      r: Array.isArray(t.r) && t.r.length === 4 && t.r.every((n) => typeof n === 'number') ? t.r : [0, 0, 0, 1],
      ...(isVec3(t.e) ? { e: t.e } : {}),
      s: isVec3(t.s) ? t.s : [1, 1, 1],
    }
    if (LOADS.includes(p.kind) && !(isObj(p.source) && (typeof p.source.rel === 'string' || typeof p.source.path === 'string')))
      throw new Error(`${p.name} doesn't say which file it is`)
    if (p.figure) {
      const f = p.figure
      f.worn = Array.isArray(f.worn) ? f.worn : []
      for (const w of f.worn)
        if (isObj(w) && w.cloth !== undefined) {
          const c = w.cloth as { on?: unknown; strength?: unknown } | null
          if (!isObj(c) || !(typeof c.on === 'boolean' || c.on === null) || typeof c.strength !== 'number') delete w.cloth
        }
      // a worn item's colour preset, null for as it was worn
      for (const w of f.worn) if (isObj(w) && w.color !== undefined && w.color !== null && typeof w.color !== 'string') delete w.color
      for (const w of f.worn) if (isObj(w) && w.key !== undefined && typeof w.key !== 'string') delete w.key
      for (const w of f.worn) if (isObj(w) && w.tight !== undefined && typeof w.tight !== 'number') delete w.tight
      for (const w of f.worn) if (isObj(w) && w.fit !== undefined && w.fit !== 'common') delete w.fit
      f.morphs = isObj(f.morphs) ? f.morphs : {}
      f.pose = Array.isArray(f.pose) ? f.pose : []
      f.materials = isObj(f.materials) ? f.materials : {}
      f.materialPresets = Array.isArray(f.materialPresets) ? f.materialPresets.filter((m) => typeof m === 'string') : []
      if (Array.isArray(f.materialPresetsOver)) f.materialPresetsOver = f.materialPresetsOver.filter((m) => typeof m === 'string')
      else delete f.materialPresetsOver
      for (const key of ['eyes', 'skin', 'makeup'] as const) if (f[key] !== undefined && f[key] !== null && typeof f[key] !== 'string') delete f[key]
      if (Array.isArray(f.tattoos)) f.tattoos = f.tattoos.filter((t) => typeof t?.rel === 'string')
      else delete f.tattoos
      if (!isObj(f.shaders)) delete f.shaders
      if (typeof f.collision !== 'boolean') delete f.collision
      // contact: a block without its switch is dropped (and opens off); a hand-edited number goes to the renderer's
      if (!isObj(f.contact) || typeof f.contact.on !== 'boolean') delete f.contact
      else {
        for (const key of ['softness', 'bulge', 'reach'] as const) if (typeof f.contact[key] !== 'number' || !Number.isFinite(f.contact[key])) delete (f.contact as Partial<SceneContact>)[key]
        if (typeof f.contact.self !== 'boolean') delete f.contact.self
      }
      // rain: the same; a seed is a whole number
      if (!isObj(f.rain) || typeof f.rain.on !== 'boolean') delete f.rain
      else {
        for (const key of ['amount', 'time', 'dried'] as const) if (typeof f.rain[key] !== 'number' || !Number.isFinite(f.rain[key])) delete (f.rain as Partial<SceneRain>)[key]
        if (!Number.isInteger(f.rain.seed) || (f.rain.seed as number) < 0) delete f.rain.seed
      }
      // physics: the same; where the parts were keeps only numbers
      if (!isObj(f.physics) || typeof f.physics.on !== 'boolean') delete f.physics
      else {
        const ph = f.physics as Partial<ScenePhysics>
        if (typeof ph.strength !== 'number' || !Number.isFinite(ph.strength)) delete ph.strength
        for (const key of ['gravity', 'letFall'] as const) if (typeof ph[key] !== 'boolean') delete ph[key]
        if (isObj(ph.physical)) ph.physical = Object.fromEntries(Object.entries(ph.physical).filter(([, v]) => typeof v === 'number' && Number.isFinite(v)))
        else delete ph.physical
        if (isObj(ph.parts)) ph.parts = Object.fromEntries(Object.entries(ph.parts).filter(([, v]) => typeof v === 'number' && Number.isFinite(v)))
        else delete ph.parts
        const numbers = (v: unknown, n: number) => Array.isArray(v) && v.length === n && v.every((x) => typeof x === 'number' && Number.isFinite(x))
        if (Array.isArray(ph.pins)) ph.pins = ph.pins.filter((p) => isObj(p) && typeof p.bone === 'string' && numbers(p.at, 3) && numbers(p.rotation, 4)).map((p) => ({ ...p, turn: p.turn === true }))
        else delete ph.pins
      }
      // the soft bones: the same, numbers or nothing
      if (!isObj(f.secondary) || typeof f.secondary.on !== 'boolean') delete f.secondary
      else for (const key of ['bounce', 'damping'] as const) if (typeof f.secondary[key] !== 'number' || !Number.isFinite(f.secondary[key])) delete (f.secondary as Partial<SceneSecondary>)[key]
      // the soft flesh: the same, and only the parts it has
      if (!isObj(f.soft) || typeof f.soft.on !== 'boolean') delete f.soft
      else {
        const soft = f.soft as Partial<SceneSoft>
        if (typeof soft.damping !== 'number' || !Number.isFinite(soft.damping)) delete soft.damping
        if (isObj(soft.softness))
          soft.softness = Object.fromEntries(
            Object.entries(soft.softness).filter(([k, v]) => ['chest', 'glutes', 'belly', 'thighs'].includes(k) && typeof v === 'number' && Number.isFinite(v)),
          )
        else delete soft.softness
      }
      // the animation: one that doesn't say which file it is is dropped; what it found keeps only numbers
      if (!isObj(f.animation) || !(typeof f.animation.rel === 'string' || typeof f.animation.path === 'string')) delete f.animation
      else {
        const a = f.animation as SceneAnimation
        if (typeof a.rel !== 'string') delete a.rel
        if (typeof a.path !== 'string') delete a.path
        if (typeof a.time !== 'number' || !Number.isFinite(a.time) || a.time < 0) delete a.time
        if (typeof a.playing !== 'boolean') delete a.playing
        const numbers = (v: unknown) =>
          isObj(v) ? (Object.fromEntries(Object.entries(v).filter(([, n]) => typeof n === 'number' && Number.isFinite(n))) as Record<string, number>) : undefined
        if (isObj(a.before)) {
          const bones = numbers(a.before.bones), dials = numbers(a.before.dials)
          a.before = { ...(bones ? { bones } : {}), ...(dials ? { dials } : {}) }
        } else delete a.before
      }
      if (typeof f.dforce !== 'boolean') delete f.dforce
      // Settle, or Live on the GPU solver; live on the CPU is too slow to offer, so a scene saved in it settles
      if (f.dforceMode !== 'settle' && f.dforceMode !== 'gpu') delete f.dforceMode
      if (typeof f.dforceLight !== 'boolean') delete f.dforceLight
      // dynamic hair: without its switch it is dropped, so it opens off; a number it can't read is left to the renderer
      if (isObj(f.dforceHair) && typeof f.dforceHair.on === 'boolean') {
        const h = f.dforceHair as Record<string, unknown>
        const within = (v: unknown, lo: number, hi: number) => (typeof v === 'number' && Number.isFinite(v) ? Math.min(Math.max(v, lo), hi) : undefined)
        const stiffness = within(h.stiffness, 0, 4), damping = within(h.damping, 0, 1), density = within(h.density, 0.1, 1)
        const cling = within(h.cling, 0, 1)
        const strands = within(h.strands, 512, 8192)
        f.dforceHair = {
          on: h.on as boolean,
          ...(stiffness !== undefined ? { stiffness } : {}),
          ...(damping !== undefined ? { damping } : {}),
          ...(cling !== undefined ? { cling } : {}),
          ...(density !== undefined ? { density } : {}),
          ...(strands !== undefined ? { strands: Math.round(strands) } : {}),
        }
      } else delete f.dforceHair
    }
    if (p.model) p.model.materials = isObj(p.model.materials) ? p.model.materials : {}
    // materials are {surface: {values}}; anything else is left out
    for (const holder of [p.figure, p.model])
      if (holder) holder.materials = Object.fromEntries(Object.entries(holder.materials).filter(([, v]) => isObj(v)))
    // node edits: a number's entry with a flag or a whole transform; anything else is left out
    if (isObj(p.nodes)) {
      const nodes: Record<string, SceneNodeEdit> = {}
      for (const [id, n] of Object.entries(p.nodes)) {
        if (!/^\d+$/.test(id) || !isObj(n)) continue
        const t = isObj(n.transform) ? n.transform : null
        const edit: SceneNodeEdit = {
          ...(typeof n.visible === 'boolean' ? { visible: n.visible } : {}),
          ...(n.offCamera === true ? { offCamera: true } : {}),
          ...(t && isVec3(t.t) && isVec3(t.s) && Array.isArray(t.r) && t.r.length === 4 && t.r.every((x) => typeof x === 'number') ? { transform: { t: t.t, r: t.r as [number, number, number, number], s: t.s } } : {}),
        }
        if (Object.keys(edit).length) nodes[id] = edit
      }
      if (Object.keys(nodes).length) p.nodes = nodes
      else delete p.nodes
    } else delete p.nodes
    if (p.camera !== undefined && !isObj(p.camera)) delete p.camera
    if (p.light !== undefined && !(isObj(p.light) && (p.light.color === undefined || /^#[0-9a-f]{6}$/i.test(String(p.light.color))))) delete p.light
  }
  const ids = new Set(s.props.map((p) => p.id))
  for (const p of s.props) if (p.parent && !ids.has(p.parent)) p.parent = null
  // a loop of parents rides on nothing: each prop in it goes to the scene's root
  const parentOf = new Map(s.props.map((p) => [p.id, p.parent ?? null]))
  for (const p of s.props) {
    const seen = new Set([p.id])
    for (let at = p.parent ?? null; at; at = parentOf.get(at) ?? null) {
      if (seen.has(at)) {
        p.parent = null
        parentOf.set(p.id, null)
        break
      }
      seen.add(at)
    }
  }
  // a bone is the parent figure's: none without one
  for (const p of s.props) if (typeof p.bone !== 'string' || !p.parent) delete p.bone
  const free = isObj(s.view) && isObj(s.view.free) ? s.view.free : null
  if (!free || !isVec3(free.position) || !isVec3(free.target) || !isObj(free.lens) || typeof free.lens.focalLength !== 'number')
    delete (s as Partial<SceneFile>).view
  else {
    if (!isVec3(free.up)) delete (free as { up?: unknown }).up
    if (typeof s.view!.active !== 'string' || !ids.has(s.view!.active)) s.view!.active = null
  }
  return s
}
