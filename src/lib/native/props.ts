// The scene of props as the renderer publishes it (native/vk_gltf_renderer/src/fv_host.hpp):
// topic "scene" lists every prop, a DAZ figure, a model read from a file, a camera or a light, with
// where it stands; each figure or model also has topics of its own ("nodes/<prop>",
// "materials/<prop>", "pose/<prop>", ...), dropped when it leaves the scene.

/** The renderer protocol this app speaks (kProtocolVersion in fv_protocol.cpp): 2 is the scene of props, 3 the accumulation counted in samples (ptMaxSamples, optixAutoDenoiseSpp), 4 the renderer's own switch between its views, 5 dForce's live mode (dforce.mode), 6 the wardrobe's collision, 7 the frame's size in the RTX status, 8 the Clothes tab: map, UV, fabric and sheen values, texture slots, 9 clip numbers that stay a clip's while its prop is in the scene (`current` null without clips), 10 the renderer's edit history (history.undo/redo, the `history` topic), 11 `gesture` on a slider's morph.set, pose.set and material.set, 12 history.begin/end (a scene file opening as one step) and history.clear, 13 the scene kept for a crash (recovery.file, recovery.peek, scene.recover), 14 a prop riding on a figure's bone (prop.set's and the scene topic's `bone`). The `session` topic also carries `features` ({dforceGpu}), what the build has beyond the protocol. 15 prop.add's place and scene.clear's keepView, so a scene opens in its own view and places. 16 view.set's frameAspect, render.save (an image answered once it is on disk), and the stream's `synced` after the snapshots it starts or starts over with. 17 the path tracer only: no `rtx` in render.status, no sun.shadows or shadow section in the lighting. 18 render.mode refuses "raster". 19 a DAZ animation played on a figure: load's `as: 'animation'`, the animation topic's clips with a `kind` ('clip' or 'figure'), and anim.remove. 20 body contact: figure.contact, the `contact/<prop>` topic and the figure's `contact` in scene.state. 21 Physics mode: physics.set, the `physics/<prop>` topic, the figure's `physics` in scene.state, and view.set's pick 'pull'. 22 water on the ground: the lighting's ground.water and ground.ripples. 23 a Hold per body group: physics.set's, the physics topic's and the figure's scene.state `parts`. 24 the chest's soft bones: physics.secondary, the `secondary/<prop>` topic and the figure's `secondary` in scene.state. 25 a body of water over the ground: the lighting's ground.mode 'water', ground.depth and ground.waves. 26 pins and two ragdolls: physics.pin, the physics topic's and the figure's scene.state `pins`. 27 soft flesh: physics.soft, the `soft/<prop>` topic and the figure's `soft` in scene.state. 28 VaM Timeline clips: load's `as: 'vam'`, and the animation topic's clip `vam`. 29 self-contact: figure.contact's, the `contact/<prop>` topic's and the figure's scene.state `contact.self`. 30 light cloth: dforce.light, the `dforce/<prop>` topic's `light` and the figure's scene.state `dforceLight`. 31 clouds over the physical sky: the lighting's `clouds` section (coverage, thickness, seed). 36 haze in the air: the lighting's `haze` section (enabled, visibility, glow). 37 ptSamplesDlss, the samples a DLSS frame traces (an older renderer refuses the whole batch of render parameters for it). 38 uneven haze: the lighting's haze.height and haze.patches. 39 looks: the lighting's tonemap.look and tonemap.lookStrength, and lighting.preview. 40 bloom: the lighting's tonemap.bloom and tonemap.star. 41 local exposure: the lighting's tonemap.localShadows and tonemap.localHighlights. 42 a named metal: material.set's `metal` and the materials topic's values.metal (an older renderer refuses the whole material.set, as every look sends it). 43 the Shaped tone curve: the lighting's tonemap.method 'shaped', tonemap.toe and tonemap.shoulder. 44 the pixel readout: view.inspect and the `inspect` topic. 45 props by kind: character, creature, vehicle, set, prop or group beside model, camera and light (a DAZ file is never "figure"), the `morphs` and `body` flags, load's and prop.add's `kind` (the library's reading), prop.set's `kind` (Treat as), scene.state's `kind`, prop.add's kind 'group'. 46 placing: prop.drop, prop.aim, view.set's solo (Isolate) and the scene topic's `solo`. 47 node.set (a node inside a prop hidden or moved), the nodes topic's `hidden`, the selection's `state`, scene.state's `nodes`. 48 several selected: select's props, add and toggle, the selection topic's `props`, a Ctrl+click toggling; prop.setMany; prop.add's group `props` and prop.ungroup. 49 view.set's space and snap (the gizmo). 50 prop.place (Shift+drag the selection onto what the pointer meets). 51 rain on a person's skin: figure.rain, the `rain/<prop>` topic and the figure's `rain` in scene.state. 52 view.set's display 'material', 'object', 'density' and 'facing' (the Display menu's check views). 53 view.set's display 'time' (each pixel timed by the GPU's clock) and the `time` topic, the frame's time by what the pixels show. 54 a gesture is one step whatever commands it sends (a face capture's morph.set and pose.set every frame), under its `label` when it gives one; Genesis 8.1's facs_jnt_ face units are dials. 55 the pose topic's bones name their counterpart on the other side (`mirror`, by the renderer's skeleton spec), which the Pose tab's mirror swaps by. 56 a worn item's Fit: wardrobe.fit, and the wardrobe topic's item `fit` (how an item made for another generation took the figure's shape: the common layer or the old way). 63 the lighting's tonemap.highlightsToWhite (Neutral's and Shaped's highlights to white) and render.whiteBalance (the White balance's Auto). 64 a backdrop: the lighting's `backdrop` section (kind, seed, size, density, relief; read-only state and plants) and settings.apply's backdropKit, the folder its plants are in, 65 the haze of a backdrop's distance (backdrop.air) and the sky's visibility (env.skyVisibility). 66 view.set's display 'samples' (each pixel of a still by the samples it took). 67 mature woods (backdrop.mature: grown firs among the near woods' young ones, from the kit's `grown` plants). 68 the physical sky's clouds drifting on the wind (clouds.drift and clouds.driftFrom). 69 the backdrop's trees, saplings and bushes swaying in the wind (backdrop.wind and backdrop.windFrom), 70 the backdrop as a state of its own (`backdrop.set` and the `backdrop` topic, no longer a section of the lighting). 71 the physical sky's moon: the lighting's `moon` section (enabled, azimuth, elevation, phase, light). 72 the physical sky's night: the lighting's `night` section (enabled, siderealTime, latitude, turn). 73 rain in the air: the lighting's `rain` section (rate, wind, windFrom, shutter, falling). 74 hidden from the camera alone: `offCamera` on prop.set, node.set, the scene topic's props and a "nodes/<prop>" node (it still shades, bounces light and shows in mirrors). 75 a planet: the backdrop's `planet` kind, with `radius` and `sea`. 76 the cornea's caustic: the renderer's `ptEyeCaustic` parameter, the Render tab's Eye caustic. 77 light and shadow linking: a light's `litMode`, `litProps`, `shadowMode` and `shadowProps` (what it lights and what casts its shadows). 78 a planet's `bodies`, the moons and planets in its sky, and the backdrop topic's `latitude`. 79 the light groups' mix: the lighting's `mix` and a light's `group`. 80 a planet's `waves`, how its sea runs (an older renderer refuses the whole backdrop.set for it). 81 play mode: play.start ({ship}: a GLB put down when the scene has no ship) and play.stop, the input event `play` ({k, dx, dy, wheel}) and the `play` topic. 82 what people left on a planet: the backdrop's `places` and settings.apply's placesDir (an older renderer refuses the whole backdrop.set for it). 83 a planet an author made: the backdrop's `planet`, a planet file's id, and settings.apply's planetsDir, the folder the files are in (an older renderer refuses the whole backdrop.set for it). 84 the exposure adapting to the view: the lighting's tonemap.adapt (an older renderer refuses the lighting patch that has it). 85 a planet's map: planet.map, an image of a window of latitude and longitude and what stands on the planet. 86 play mode puts no ship down at play.start: the `play` event's bit 12 (B) puts one ahead, bit 11 (L) the torch on or off (the topic's `torch`); and lighting.set's `gesture`, one step of the history however long it runs (play mode's clock; an older renderer refuses the patch). 87 play mode's eye: the view's exposure adapting as the walker's eye does unless play.start's `eye` is false, the `play` event's bit 13 (X) turning it on or off, the topic's `eye`. 88 a planet's Go to: planet.places (where the figures stand, what its file names, the nearest ground of each biome) and planet.goto. 89 play mode's cars: the `play` event's bit 14 (N) puts one ahead, the scene's nearest or the next of play.start's `cars`; the topic's mode 'drive', `vehicle`, `cars`, `gear` and `handbrake`. 90 dynamic hair (experimental): dforce.hair, the `dforce/<prop>` topic's `hair` and the figure's scene.state `dforceHair`. 91 dynamic hair apart from the cloth (dforce.hair no longer turns dForce on), and its `density` (the share of strands drawn) and `strands` (how many are simulated) in dforce.hair, the topic and scene.state. 92 dynamic hair's `cling` to the body (0 to 1) in dforce.hair, the topic and scene.state. 93 a figure's gaits (anim.gait: idle, walk, light run, made from its skeleton and held as its animation, a scene file keeping it as `gait`) and walking a figure from behind in play mode (play.start's `figure`, the play topic's mode `figure` and `figure`). */
export const PROTOCOL = 93

import type { IconName } from '../ui/icons'

/**
 * What a prop is. The DAZ kinds (character to prop) hold a DAZ file's figure: its dials, rig and
 * surfaces. Character and creature are bodies: they wear, and their clothes collide and drape; only a
 * character has contact and Physics mode. A group is an empty carrier to put props under.
 */
export type PropKind = 'character' | 'creature' | 'vehicle' | 'set' | 'prop' | 'group' | 'model' | 'camera' | 'light'
export type DazKind = 'character' | 'creature' | 'vehicle' | 'set' | 'prop'
export const DAZ_KINDS: readonly DazKind[] = ['character', 'creature', 'vehicle', 'set', 'prop']
export const BODY_KINDS: readonly PropKind[] = ['character', 'creature']
/** What has surfaces the Material tab edits: a DAZ object or a model. */
export const SURFACE_KINDS: readonly PropKind[] = [...DAZ_KINDS, 'model']
/** What a DAZ object can be treated as (prop.set's kind), in the order the menus offer. */
export const TREAT_AS: readonly DazKind[] = DAZ_KINDS

export const isDaz = (kind: string | undefined): kind is DazKind => DAZ_KINDS.includes(kind as DazKind)
export const hasSurfaces = (kind: string | undefined) => SURFACE_KINDS.includes(kind as PropKind)
/** A character or a creature: it wears, and its clothes collide and drape. */
export const isBody = (p: { kind: string; body?: boolean } | null | undefined) => !!p && (p.body ?? BODY_KINDS.includes(p.kind as PropKind))

export const KIND_LABEL: Record<PropKind, string> = {
  character: 'Character',
  creature: 'Creature',
  vehicle: 'Vehicle',
  set: 'Set',
  prop: 'Prop',
  group: 'Group',
  model: 'Model',
  camera: 'Camera',
  light: 'Light',
}

export type Vec3 = [number, number, number]

export interface PropTransform {
  /** translation, metres */
  t: Vec3
  /** rotation as a quaternion, x y z w */
  r: [number, number, number, number]
  /** rotation as the panel shows it: degrees about X, then Y, then Z */
  e: Vec3
  s: Vec3
}

export interface CameraLens {
  focalLength: number
  dof: boolean
  fStop: number
  focusMode: 'target' | 'manual'
  focusDistance: number
  /** 0 round, else 3 to 16 straight blades (a scene file from before them has none) */
  blades: number
  /** degrees */
  bladeRotation: number
  /** A light on the camera: 0 none, else its strength as a spot light's (a scene file from before it has none) */
  flash: number
}

export interface PropCamera extends CameraLens {
  locked: boolean
  targetDistance: number
}

export type LightType = 'point' | 'spot' | 'directional'

export interface PropLight {
  type: LightType
  /** "#rrggbb", sRGB */
  color: string
  /** candela for point and spot lights, lux for a directional one */
  intensity: number
  /** metres: how wide the light is, so how soft its shadows */
  radius: number
  /** a spot's cones, radians from its axis */
  inner: number
  outer: number
  /** Light linking (protocol 77): what it lights. Everything, only the props in `litProps` (with what rides on them, a group's members), or all but them. */
  litMode?: 'all' | 'only' | 'except'
  litProps?: string[]
  /** Shadow linking: what casts its shadows, likewise. Three lamps at once can have shadows of their own. */
  shadowMode?: 'all' | 'only' | 'except'
  shadowProps?: string[]
  /** Its group in the light mix (protocol 79, lightMix.ts LAMP_GROUPS): 0 Lamps, 1 Lamps 2, 2 Lamps 3. */
  group?: number
}

export interface PropStats {
  meshes: number
  triangles: number
  materials: number
  bones: number
  morphs: number
}

export interface PropInfo {
  id: string
  kind: PropKind
  name: string
  parent: string | null
  /** the posable bone of the parent figure it rides on (its id), null for the figure itself */
  bone?: string | null
  visible: boolean
  /** the camera looks through it and what rides on it; it still shades, bounces light and shows in mirrors */
  offCamera?: boolean
  order: number
  transform: PropTransform
  stats?: PropStats
  /** a figure's library path, or a model's file */
  source?: string
  format?: string
  /** a DAZ figure's generation, "Genesis 9 Female" */
  generation?: string
  /** a DAZ object with a rig: it poses (a character, a rigged chair) */
  posable?: boolean
  /** a DAZ object with dials (the Morphs tab) */
  morphs?: boolean
  /** a character or a creature (the Wardrobe and Physics tabs) */
  body?: boolean
  camera?: PropCamera
  light?: PropLight
}

/** What the outliner and the inspector call a prop: a figure's generation ("Genesis 9 Female"), else its kind. */
export function kindLabel(p: Pick<PropInfo, 'kind' | 'generation' | 'format' | 'light'>): string {
  if (isDaz(p.kind)) return p.generation || KIND_LABEL[p.kind]
  if (p.kind === 'model') return `${p.format ?? 'glTF'} model`
  if (p.kind === 'light') return `${p.light?.type ?? ''} light`.trim().replace(/^./, (c) => c.toUpperCase())
  return KIND_LABEL[p.kind] ?? p.kind
}

/** A prop's icon: its kind's, a light's by its type. */
export function kindIcon(p: Pick<PropInfo, 'kind' | 'light'>): IconName {
  switch (p.kind) {
    case 'character':
      return 'figure'
    case 'model':
      return 'cube'
    case 'light':
      return p.light?.type === 'spot' ? 'spot' : p.light?.type === 'directional' ? 'sun' : 'bulb'
    default:
      return p.kind
  }
}

export interface SceneTopic {
  props: Record<string, Omit<PropInfo, 'id'>>
  order: string[]
  /** the camera prop the viewport looks through; absent for the free view */
  view?: string | null
}

/** The props of a scene topic, in scene order. */
export function propsOf(scene: unknown): PropInfo[] {
  const s = scene as Partial<SceneTopic> | null | undefined
  if (!s?.props) return []
  const ids = Array.isArray(s.order) ? s.order.filter((id) => id in s.props!) : Object.keys(s.props)
  return ids.map((id) => ({ ...(s.props![id] as Omit<PropInfo, 'id'>), id }))
}

/** A prop is in a row of its own, below the prop it rides on. */
export interface PropRow {
  prop: PropInfo
  depth: number
}

/** The props as an outliner lists them: each under its parent, in scene order. */
export function propRows(props: PropInfo[]): PropRow[] {
  const ids = new Set(props.map((p) => p.id))
  const children = new Map<string | null, PropInfo[]>()
  for (const p of props) {
    const parent = p.parent && ids.has(p.parent) && p.parent !== p.id ? p.parent : null
    const list = children.get(parent) ?? []
    list.push(p)
    children.set(parent, list)
  }
  const rows: PropRow[] = []
  const seen = new Set<string>()
  const walk = (parent: string | null, depth: number) => {
    for (const p of children.get(parent) ?? []) {
      if (seen.has(p.id)) continue
      seen.add(p.id)
      rows.push({ prop: p, depth })
      walk(p.id, depth + 1)
    }
  }
  walk(null, 0)
  // a loop of parents never reaches the root: listed at the top level
  for (const p of props) if (!seen.has(p.id)) rows.push({ prop: p, depth: 0 })
  return rows
}

/** The selection topic as the panels read it: the primary prop, every prop selected (the primary first), and the node. */
export function selectionOf(topic: unknown): { primary: string | null; props: string[]; node: number | null } {
  const t = (topic ?? {}) as { prop?: string | null; props?: unknown; node?: number | null }
  const primary = typeof t.prop === 'string' ? t.prop : null
  const props = Array.isArray(t.props) ? t.props.filter((id): id is string => typeof id === 'string') : primary ? [primary] : []
  return { primary, props: primary && !props.includes(primary) ? [primary, ...props] : props, node: typeof t.node === 'number' ? t.node : null }
}

/**
 * The props selected after a click on `id` in the outliner, the primary first. Alone: it, or nothing
 * when it was the one selected. With Ctrl: it in or out. With Shift: the run of rows from the primary
 * to it, in `order`.
 */
export function nextSelection(current: string[], id: string, mods: { ctrl?: boolean; shift?: boolean }, order: string[]): string[] {
  if (mods.shift && current.length) {
    const from = order.indexOf(current[0]), to = order.indexOf(id)
    if (from >= 0 && to >= 0) {
      const run = order.slice(Math.min(from, to), Math.max(from, to) + 1)
      return [current[0], ...run.filter((x) => x !== current[0])]
    }
  }
  if (mods.ctrl) return current.includes(id) ? current.filter((x) => x !== id) : [id, ...current]
  return current.length === 1 && current[0] === id ? [] : [id]
}

/** Whether `id` rides on `ancestor`, however far up. */
export function ridesOn(props: PropInfo[], id: string, ancestor: string): boolean {
  const byId = new Map(props.map((p) => [p.id, p]))
  let at = byId.get(id)?.parent ?? null
  for (let steps = 0; at && steps <= props.length; steps++) {
    if (at === ancestor) return true
    at = byId.get(at)?.parent ?? null
  }
  return false
}

type Json = null | boolean | number | string | Json[] | { [key: string]: Json }

export interface TopicEvent {
  topic: string
  kind: 'snapshot' | 'patch' | 'drop' | 'reset' | 'synced'
  data: Json
}

/** RFC 7386: the patch's keys replace the target's, null removes, objects merge recursively. */
export function mergePatch(target: Json, patch: Json): Json {
  if (patch === null || typeof patch !== 'object' || Array.isArray(patch)) return patch
  const out: { [key: string]: Json } = target && typeof target === 'object' && !Array.isArray(target) ? { ...target } : {}
  for (const [k, v] of Object.entries(patch)) {
    if (v === null) delete out[k]
    else out[k] = mergePatch(out[k] ?? null, v)
  }
  return out
}

/** One event from the renderer's stream on the topics it keeps. A topic is replaced, never changed in place. */
export function applyEvent(topics: Map<string, Json>, e: TopicEvent) {
  if (e.kind === 'reset') topics.clear()
  else if (e.kind === 'drop') topics.delete(e.topic)
  else if (e.kind !== 'synced') topics.set(e.topic, e.kind === 'snapshot' ? e.data : mergePatch(topics.get(e.topic) ?? null, e.data))
}

/**
 * The topics through the renderer's stream. Starting over (a reconnect: `open`, or a `reset` for a
 * subscriber that fell behind) it sends every live topic's snapshot again, then `synced`: what the
 * app shows stays until then, and only the topics whose snapshot didn't come are dropped. Emptied
 * first, the panels would see an empty scene in between, and the sidebar leave a tab that has
 * nothing for a moment.
 */
export function topicStream(topics: Map<string, Json>) {
  let stale: Set<string> | null = null
  return {
    /** The stream (re)connected: every live topic's snapshot comes again. */
    open() {
      stale = new Set(topics.keys())
    },
    /** One event on the topics. */
    apply(e: TopicEvent) {
      if (e.kind === 'reset') return this.open()
      if (e.kind === 'synced') {
        for (const k of stale ?? []) topics.delete(k)
        stale = null
        return
      }
      applyEvent(topics, e)
      stale?.delete(e.topic)
    },
  }
}

/** A rotation the panel shows, from a quaternion: degrees about X, then Y, then Z (glm's eulerAngles). */
export function eulerOf(q: [number, number, number, number]): Vec3 {
  const [x, y, z, w] = q
  const deg = 180 / Math.PI
  const roll = Math.atan2(2 * (y * z + w * x), w * w - x * x - y * y + z * z)
  const pitch = Math.asin(Math.max(-1, Math.min(1, -2 * (x * z - w * y))))
  const yaw = Math.atan2(2 * (x * y + w * z), w * w + x * x - y * y - z * z)
  return [roll * deg, pitch * deg, yaw * deg]
}
