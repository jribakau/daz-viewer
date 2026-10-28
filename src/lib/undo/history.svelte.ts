// Undo for the scene of props. The renderer keeps no history of its own for props, so the app does:
// just before an edit command goes (native.beforeEdit), what it will replace is read from the
// renderer's topics, and a step is kept that sends it back (undo/stack.ts). Edits made in the
// viewport (the gizmo, a bone's rings, orbiting through an unlocked camera) send no command; they
// are read as a difference across the press and release. A step's commands are sent with
// `record: false`, so undoing is not itself recorded.
//
// What is undone: a prop's place, name, visibility, what it rides on, a camera's lens, a light;
// adding, duplicating and removing props; morphs, pose, material edits, eyes, skin, makeup, worn items' colours, presets; wearing and
// taking off, hiding worn items, dForce. Not: the Light, View and Render tabs, which are settings, not the
// scene. Opening a scene file, New, and a renderer restart start the history again.
//
// With the rendererUndo setting (the default) the renderer keeps the history instead
// (docs/command-journal-plan.md, C4): it records each edit as it applies it, the Light tab, the view
// in use, scene order and opening a scene file included, so undo and redo are two commands and their
// labels its "history" topic. What follows is the app's own, the fallback for a round of checking by
// eye.

import { app } from '../state/app.svelte'
import { native } from '../state/native.svelte'
import { recordProp, restoreProp } from '../native/scene'
import type { PropInfo, Vec3 } from '../native/props'
import type { MaterialsTopic } from '../native/materials'
import { fileTitle } from '../eyes'
import { itemSurfaces } from '../wornSurfaces'
import { UndoStack, type Step } from './stack'

const inRenderer = () => !!app.settings.rendererUndo
interface HistoryTopic {
  undo?: string[]
  redo?: string[]
  busy?: boolean
}
const rendererHistory = () => native.topics.history as HistoryTopic | undefined

// `stale`: edits were made while the renderer kept the history, so the app's own starts again
const own = $state({ undo: null as string | null, redo: null as string | null, stale: false })

/** What the Undo and Redo buttons say: the label of the step each would take, or null. */
export const undoHistory = {
  get undo(): string | null {
    return inRenderer() ? (rendererHistory()?.undo?.[0] ?? null) : own.stale ? null : own.undo
  },
  get redo(): string | null {
    return inRenderer() ? (rendererHistory()?.redo?.[0] ?? null) : own.stale ? null : own.redo
  },
}

const stack = new UndoStack({
  changed: () => {
    own.undo = stack.undoLabel
    own.redo = stack.redoLabel
  },
  failed: (label, e) => app.notify(`Could not undo or redo "${label}": ${(e as Error).message ?? e}`, 'error'),
})

// while a crash's scene waits to be recovered, a step would run against an empty renderer, fail and
// be lost; undo waits for the copy instead
const waitForScene = () => {
  app.notify('Undo waits for the scene: it comes back with the autosaved copy once the renderer runs again.', 'warn')
  return Promise.resolve()
}
export const undo = () => (native.sceneLost ? waitForScene() : inRenderer() ? rendererStep('history.undo') : ownStack().undo())
export const redo = () => (native.sceneLost ? waitForScene() : inRenderer() ? rendererStep('history.redo') : ownStack().redo())

function ownStack(): UndoStack {
  if (own.stale) {
    own.stale = false
    stack.clear()
  }
  return stack
}

/** An undo or a redo in the renderer; one that puts a prop back loads it, under a job. */
async function rendererStep(cmd: 'history.undo' | 'history.redo') {
  own.stale = true
  const what = cmd === 'history.undo' ? 'undo' : 'redo'
  try {
    const answer = await native.cmd<{ label?: string | null; job?: unknown; problems?: string[] } | null>(cmd)
    const end = answer?.job !== undefined ? ((await native.waitJob(answer.job)) as { problems?: string[] }) : answer
    if (end?.problems?.length) app.notify(`Could not ${what} all of "${answer?.label}": ${end.problems.join('; ')}`, 'warn', 9000)
  } catch (e) {
    app.notify(`Could not ${what}: ${(e as Error).message ?? e}`, 'error')
  }
}

// ------------------------------------------------------------ reading the renderer's topics

type Values = Record<string, number>
interface Transform {
  t: Vec3
  r: [number, number, number, number]
  s: Vec3
}
interface WornItem {
  rel?: string
  label?: string
  visible?: boolean
  meshes?: number[]
  color?: string | null
}
interface MaterialItem {
  name: string
  values: Record<string, unknown>
  edited: string[]
}

const topic = <T>(name: string) => native.topics[name] as T | undefined

function morphValues(figure: string): Values {
  const channels = topic<{ channels?: Record<string, { value: number }> }>(`morphs/${figure}`)?.channels ?? {}
  return Object.fromEntries(Object.entries(channels).map(([name, c]) => [name, c.value]))
}

function morphLabel(figure: string, name: string): string {
  return topic<{ channels?: Record<string, { label?: string }> }>(`morphs/${figure}`)?.channels?.[name]?.label || name
}

/** Every bone channel of a figure, as pose.set names them: "bone/axis". */
function poseValues(figure: string): Values {
  const bones = topic<{ bones?: Record<string, { axes?: Record<string, { value: number }> }> }>(`pose/${figure}`)?.bones ?? {}
  const out: Values = {}
  for (const [bone, b] of Object.entries(bones)) for (const [axis, a] of Object.entries(b.axes ?? {})) out[`${bone}/${axis}`] = a.value
  return out
}

function boneLabel(figure: string, key: string): string {
  const bone = key.split('/')[0]
  return topic<{ bones?: Record<string, { label?: string }> }>(`pose/${figure}`)?.bones?.[bone]?.label || bone
}

function materials(prop: string): Record<string, MaterialItem> {
  return topic<{ items?: Record<string, MaterialItem> }>(`materials/${prop}`)?.items ?? {}
}

/** The eyes a figure has on: the preset they came from, null for the character's own; undefined for a prop without eyes. */
function eyesOf(prop: string | null): { from: string | null; surfaces: string[] } | undefined {
  const eyes = prop ? topic<MaterialsTopic>(`materials/${prop}`)?.eyes : undefined
  return eyes ? { from: eyes.rel ?? eyes.preset ?? null, surfaces: eyes.surfaces ?? [] } : undefined
}

/** The skin and makeup a figure has on, as `eyesOf` has its eyes. */
function skinOf(prop: string | null): { from: string | null; makeup: string | null; surfaces: string[] } | undefined {
  const skin = prop ? topic<MaterialsTopic>(`materials/${prop}`)?.skin : undefined
  return skin ? { from: skin.rel ?? skin.preset ?? null, makeup: skin.makeup ?? null, surfaces: skin.surfaces ?? [] } : undefined
}

type Edits = { id: string; values: Record<string, unknown> }[]

/** The edits of some surfaces of a prop: what a swap of eyes or of a worn item's colour clears. */
function editsOf(prop: string, ids: string[]): Edits {
  const items = topic<MaterialsTopic>(`materials/${prop}`)?.items ?? {}
  return ids.filter((id) => items[id]?.edited.length).map((id) => ({ id, values: pick(items[id].values, items[id].edited) }))
}

/** The eye surfaces' own edits (an iris colour, a sclera). */
const eyeEdits = (prop: string | null): Edits => (prop ? editsOf(prop, topic<MaterialsTopic>(`materials/${prop}`)?.eyes?.surfaces ?? []) : [])

/** A worn item's surfaces, those on its meshes. */
const surfacesOf = (prop: string, item: WornItem) => itemSurfaces(topic<MaterialsTopic>(`materials/${prop}`)?.items ?? {}, item)

/** Each worn item's colour preset (null: as worn), its surfaces and their edits. */
function colorsOf(prop: string | null): Record<string, { color: string | null; surfaces: string[]; edits: Edits }> {
  if (!prop) return {}
  return Object.fromEntries(
    Object.entries(worn(prop)).map(([id, w]) => {
      const surfaces = surfacesOf(prop, w)
      return [id, { color: w.color ?? null, surfaces, edits: editsOf(prop, surfaces) }]
    }),
  )
}

function worn(prop: string): Record<string, WornItem> {
  return topic<{ items?: Record<string, WornItem> }>(`wardrobe/${prop}`)?.items ?? {}
}

const copyTransform = (p: PropInfo): Transform => ({ t: [...p.transform.t], r: [...p.transform.r], s: [...p.transform.s] })
const sameTransform = (a: Transform, b: Transform) => [...a.t, ...a.r, ...a.s].every((v, i) => Math.abs(v - [...b.t, ...b.r, ...b.s][i]) < 1e-6)
const pick = <T extends object>(from: T, keys: string[]) => Object.fromEntries(keys.filter((k) => k in from).map((k) => [k, (from as Record<string, unknown>)[k]]))
const changedValues = (before: Values, after: Values) => Object.keys(after).filter((k) => k in before && Math.abs(after[k] - before[k]) > 1e-9)
const settle = (ms = 400) => new Promise((r) => setTimeout(r, ms))
// a prop's name as an edit is recorded: its id is the renderer's now (a step that runs meanwhile
// resolves ids as it recorded them, which may be another renderer's)
const nameOf = (id: string) => native.prop(id)?.name ?? 'the prop'

// ------------------------------------------------------------ sending, with ids made again

/**
 * The ids a command names, as they are now: a prop that undo put back has a new one. Each id goes
 * through it once, as the step recorded it: one resolved already may mean another prop to a step
 * from before a crash (UndoStack.remap).
 */
function resolveArgs(args: Record<string, unknown>): Record<string, unknown> {
  const out = { ...args }
  for (const k of ['prop', 'figure', 'parent']) if (typeof out[k] === 'string') out[k] = stack.resolve(out[k] as string)
  return out
}

const send = <T = unknown>(name: string, args: Record<string, unknown>) => native.cmd<T>(name, resolveArgs(args), { record: false })

/** The worn item of a figure that came from `rel`, waiting a little for the wardrobe to say so. */
async function itemByRel(prop: string, rel: string, waitMs = 2000): Promise<string | null> {
  const until = Date.now() + waitMs
  for (;;) {
    const hit = Object.entries(worn(stack.resolve(prop))).find(([, i]) => i.rel?.toLowerCase() === rel.toLowerCase())?.[0]
    if (hit || Date.now() > until) return hit ?? null
    await settle(100)
  }
}

async function finished(answer: unknown): Promise<Record<string, unknown> | null> {
  const job = (answer as { job?: unknown } | null)?.job
  if (job === undefined) return (answer as Record<string, unknown>) ?? null
  return native.waitJob(job).catch(() => null)
}

/** Sends a command that answers with a job, and waits for it; throws when the renderer refuses. */
async function sendJob(name: string, args: Record<string, unknown>) {
  const answer = await send<{ job?: unknown } | null>(name, args)
  if (answer?.job !== undefined) await native.waitJob(answer.job)
}

/** Puts eyes on a figure (a preset, or null for the character's own). */
const sendEyes = (prop: string, rel: string | null) => sendJob('material.eyes', { prop, rel })
/** Puts a colour on a worn item, or on several as one (a preset, or null for as worn). */
const sendItemColor = (prop: string, item: string | string[], rel: string | null) => sendJob('wardrobe.color', { prop, item, rel })
/** Puts a skin, or makeup, on a figure (a preset, or null for its own). */
const sendSkin = (prop: string, rel: string | null) => sendJob('material.skin', { prop, rel })
const sendMakeup = (prop: string, rel: string | null) => sendJob('material.makeup', { prop, rel })

// ------------------------------------------------------------ a whole figure's state, for presets and wears

interface Snapshot {
  props: Set<string>
  worn: Map<string, Set<string>>
  figure: string | null
  morphs: Values
  pose: Values
  materials: Record<string, Record<string, unknown>>
  eyes: ReturnType<typeof eyesOf>
  eyeEdits: Edits
  skin: ReturnType<typeof skinOf>
  skinEdits: Edits
  colors: ReturnType<typeof colorsOf>
}

function snapshot(figure: string | null): Snapshot {
  const wornNow = new Map<string, Set<string>>()
  for (const p of native.props) if (p.kind === 'figure') wornNow.set(p.id, new Set(Object.values(worn(p.id)).map((i) => (i.rel ?? '').toLowerCase())))
  return {
    props: new Set(native.props.map((p) => p.id)),
    worn: wornNow,
    figure,
    morphs: figure ? morphValues(figure) : {},
    pose: figure ? poseValues(figure) : {},
    materials: figure ? Object.fromEntries(Object.entries(materials(figure)).map(([id, m]) => [id, { ...m.values }])) : {},
    eyes: eyesOf(figure),
    eyeEdits: eyeEdits(figure),
    skin: skinOf(figure),
    skinEdits: figure ? editsOf(figure, skinOf(figure)?.surfaces ?? []) : [],
    colors: colorsOf(figure),
  }
}

interface Changes {
  added: string[]
  wornAdded: { prop: string; rel: string; label: string }[]
  morphs: Values
  pose: Values
  materials: Record<string, Record<string, unknown>>
  /**
   * The eyes before, when a preset sent to the eyes changed them (File > Open, a drop): the eye
   * surfaces go back with them, and then the edits they had, which the swap back clears.
   */
  eyes?: { from: string | null; surfaces: string[]; edits: Edits }
  /** The same for the skin, with the makeup that was over it. */
  skin?: { from: string | null; makeup: string | null; surfaces: string[]; edits: Edits }
  /** The same for each worn item whose colour a preset changed. */
  colors?: { item: string; from: string | null; surfaces: string[]; edits: Edits }[]
}

function changesSince(before: Snapshot): Changes {
  const added = native.props.filter((p) => !before.props.has(p.id)).map((p) => p.id)
  const wornAdded: Changes['wornAdded'] = []
  for (const [prop, rels] of before.worn)
    for (const item of Object.values(worn(prop))) if (item.rel && !rels.has(item.rel.toLowerCase())) wornAdded.push({ prop, rel: item.rel, label: item.label ?? item.rel })
  const f = before.figure
  const morphs = f ? morphValues(f) : {}
  const pose = f ? poseValues(f) : {}
  const matsNow = f ? materials(f) : {}
  const matOld: Changes['materials'] = {}
  for (const [id, old] of Object.entries(before.materials)) {
    const now = matsNow[id]?.values ?? {}
    const keys = Object.keys(old).filter((k) => JSON.stringify(old[k]) !== JSON.stringify(now[k]))
    if (keys.length) matOld[id] = pick(old, keys)
  }
  const eyesNow = eyesOf(f)
  const eyes = before.eyes && eyesNow && eyesNow.from !== before.eyes.from ? { from: before.eyes.from, surfaces: [...new Set([...before.eyes.surfaces, ...eyesNow.surfaces])], edits: before.eyeEdits } : undefined
  const skinNow = skinOf(f)
  const skin =
    before.skin && skinNow && skinNow.from !== before.skin.from
      ? { from: before.skin.from, makeup: before.skin.makeup, surfaces: [...new Set([...before.skin.surfaces, ...skinNow.surfaces])], edits: before.skinEdits }
      : undefined
  const colorsNow = colorsOf(f)
  const colors = Object.entries(before.colors)
    .filter(([id, c]) => colorsNow[id] && colorsNow[id].color !== c.color)
    .map(([item, c]) => ({ item, from: c.color, surfaces: c.surfaces, edits: c.edits }))
  return {
    added,
    wornAdded,
    morphs: Object.fromEntries(changedValues(before.morphs, morphs).map((k) => [k, before.morphs[k]])),
    pose: Object.fromEntries(changedValues(before.pose, pose).map((k) => [k, before.pose[k]])),
    materials: matOld,
    ...(eyes ? { eyes } : {}),
    ...(skin ? { skin } : {}),
    ...(colors.length ? { colors } : {}),
  }
}

const isEmpty = (c: Changes) =>
  !c.added.length && !c.wornAdded.length && !Object.keys(c.morphs).length && !Object.keys(c.pose).length && !Object.keys(c.materials).length && !c.eyes && !c.skin && !c.colors?.length

/**
 * Puts back what a load or a wear changed: takes off and removes what it added, and resets what it
 * set. Eyes, a skin or a colour that can't go back (their preset since uninstalled) don't stop the
 * rest; the step still fails after, saying so.
 */
async function revert(c: Changes, figure: string | null) {
  // the skin (with the makeup over it), the eyes and the worn items' colours first: they put their
  // surfaces back whole, texture maps and all, which values can't; then the edits those surfaces
  // had, which the swap back clears
  let failed: unknown = null
  const whole = new Set<string>()
  const edits: Edits = []
  const swap = async (go: () => Promise<void>, surfaces: string[], had: Edits) => {
    if (!(await go().then(() => true, (e) => ((failed = e), false)))) return
    surfaces.forEach((id) => whole.add(id))
    edits.push(...had)
  }
  const skin = c.skin
  if (figure && skin)
    await swap(
      async () => {
        await sendSkin(figure, skin.from)
        if (skin.makeup) await sendMakeup(figure, skin.makeup)
      },
      skin.surfaces,
      skin.edits,
    )
  if (figure && c.eyes) await swap(() => sendEyes(figure, c.eyes!.from), c.eyes.surfaces, c.eyes.edits)
  if (figure) for (const k of c.colors ?? []) await swap(() => sendItemColor(figure, k.item, k.from), k.surfaces, k.edits)
  for (const w of c.wornAdded) {
    const item = await itemByRel(w.prop, w.rel, 0)
    if (item) await send('wardrobe.remove', { prop: w.prop, item })
  }
  for (const id of c.added) await send('prop.remove', { prop: id })
  if (figure && Object.keys(c.morphs).length) await send('morph.set', { figure, values: c.morphs })
  if (figure && Object.keys(c.pose).length) await send('pose.set', { figure, values: c.pose })
  if (figure) {
    // surfaces a swap put back are as before the load but for their edits; the rest get the values
    for (const [id, values] of Object.entries(c.materials)) if (!whole.has(id)) await send('material.set', { prop: figure, material: [id], values })
    for (const e of edits) await send('material.set', { prop: figure, material: [e.id], values: e.values })
  }
  if (failed) throw failed
}

// ------------------------------------------------------------ one capture per kind of edit

type After = ((result: unknown) => void) | void

function propSet(args: Record<string, unknown>): After {
  const id = args.prop as string
  const p = native.prop(id)
  if (!p) return
  const old: Record<string, unknown> = {}
  const parts: string[] = []
  for (const [k, v] of Object.entries(args)) {
    if (k === 'prop') continue
    if (k === 'name') old.name = p.name
    else if (k === 'visible') old.visible = p.visible
    else if (k === 'parent') old.parent = p.parent
    else if (k === 'order') old.order = native.props.findIndex((q) => q.id === id)
    else if (k === 'transform') old.transform = copyTransform(p)
    else if (k === 'camera' && p.camera && v && typeof v === 'object') old.camera = pick(p.camera, Object.keys(v))
    else if (k === 'light' && p.light && v && typeof v === 'object') old.light = pick(p.light, Object.keys(v))
    else continue
    parts.push(v && typeof v === 'object' && !Array.isArray(v) ? `${k}.${Object.keys(v).sort().join('+')}` : k)
  }
  if (!parts.length) return
  // a new parent keeps the prop's place in the world: going back, its old place under the old parent
  // has to follow the old parent
  if ('parent' in old) old.transform = copyTransform(p)
  const t = args.transform as Record<string, unknown> | undefined
  const label =
    'name' in args
      ? `Rename ${p.name}`
      : 'visible' in args
        ? `${args.visible ? 'Show' : 'Hide'} ${p.name}`
        : 'parent' in args
          ? `Change what ${p.name} rides on`
          : t
            ? `${Object.keys(t).length > 1 || 't' in t ? 'Move' : 's' in t ? 'Scale' : 'Rotate'} ${p.name}`
            : 'camera' in args
              ? `Lens of ${p.name}`
              : 'light' in args
                ? `Light ${p.name}`
                : `Reorder ${p.name}`
  const redo = Object.fromEntries(Object.entries(args).filter(([k]) => k !== 'prop'))
  return () => stack.push({ label, key: `prop.set:${id}:${parts.sort().join(',')}`, undo: () => applyPropSet(id, old), redo: () => applyPropSet(id, redo) })
}

async function applyPropSet(id: string, values: Record<string, unknown>) {
  const { parent, transform, ...rest } = values
  if (parent !== undefined) await send('prop.set', { prop: id, parent: typeof parent === 'string' ? parent : null })
  if (transform || Object.keys(rest).length) await send('prop.set', { prop: id, ...rest, ...(transform ? { transform } : {}) })
}

/** A camera or a light from the Add menu: its undo removes it, its redo adds it again where it was. */
function propAdd(args: Record<string, unknown>): After {
  return (result) => {
    const id = (result as { prop?: string } | null)?.prop
    if (!id) return
    const kind = args.kind === 'light' ? `${args.type ?? ''} light`.trim() : String(args.kind ?? 'prop')
    let place: Transform | null = null
    let name = native.prop(id)?.name ?? kind
    stack.push({
      label: `Add ${kind}`,
      undo: async () => {
        const p = native.prop(stack.resolve(id))
        if (p) {
          place = copyTransform(p)
          name = p.name
        }
        await send('prop.remove', { prop: id })
      },
      redo: async () => {
        const again = await send<{ prop?: string }>('prop.add', args)
        if (!again?.prop) throw new Error('the renderer added nothing')
        stack.alias(id, again.prop)
        await send('prop.set', { prop: id, name, ...(place ? { transform: place } : {}) })
      },
    })
  }
}

function propDuplicate(args: Record<string, unknown>): After {
  const source = args.prop as string
  const name = nameOf(source)
  return (result) =>
    void finished(result).then((done) => {
      const id = done?.prop
      if (typeof id !== 'string') return
      stack.push({
        label: `Duplicate ${name}`,
        undo: () => send('prop.remove', { prop: id }).then(() => {}),
        redo: async () => {
          const again = await finished(await send('prop.duplicate', { prop: source }))
          if (typeof again?.prop !== 'string') throw new Error('the duplicate failed')
          stack.alias(id, again.prop)
        },
      })
    })
}

/** Removing a prop: what it was (for a figure, everything a scene file keeps), what rode on it and where. */
async function propRemove(args: Record<string, unknown>): Promise<After> {
  const id = args.prop as string
  const p = native.prop(id)
  if (!p) return
  const record = await recordProp(p)
  const index = native.props.findIndex((q) => q.id === id)
  const riders = native.props.filter((q) => q.parent === id).map((q) => ({ id: q.id, transform: copyTransform(q) }))
  return () =>
    stack.push({
      label: `Remove ${p.name}`,
      undo: async () => {
        const again = await restoreProp(record, record.parent ? stack.resolve(record.parent) : null)
        stack.alias(id, again)
        await send('prop.set', { prop: id, order: index })
        for (const r of riders) {
          await send('prop.set', { prop: r.id, parent: id })
          await send('prop.set', { prop: r.id, transform: r.transform })
        }
      },
      redo: () => send('prop.remove', { prop: id }).then(() => {}),
    })
}

function morphSet(args: Record<string, unknown>): After {
  const figure = args.figure as string
  const values = (args.values ?? {}) as Values
  const names = Object.keys(values)
  if (!figure || !names.length) return
  const before = morphValues(figure)
  const old = Object.fromEntries(names.map((n) => [n, before[n] ?? 0]))
  const label = names.length === 1 ? `Morph ${morphLabel(figure, names[0])}` : `${names.length} morphs`
  return () =>
    stack.push({
      label,
      key: `morph:${figure}:${names.sort().join(',')}`,
      undo: () => send('morph.set', { figure, values: old }).then(() => {}),
      redo: () => send('morph.set', args).then(() => {}),
    })
}

function morphReset(args: Record<string, unknown>): After {
  const figure = args.figure as string
  const old = Object.fromEntries(Object.entries(morphValues(figure)).filter(([, v]) => v !== 0))
  if (!Object.keys(old).length) return
  return () =>
    stack.push({
      label: 'Reset morphs',
      undo: () => send('morph.set', { figure, values: old }).then(() => {}),
      redo: () => send('morph.reset', args).then(() => {}),
    })
}

function poseSet(args: Record<string, unknown>): After {
  const figure = args.figure as string
  const values = (args.values ?? {}) as Values
  const keys = Object.keys(values)
  if (!figure || !keys.length) return
  const before = poseValues(figure)
  const old = Object.fromEntries(keys.filter((k) => k in before).map((k) => [k, before[k]]))
  // a whole-pose edit sent as one pose.set (Mirror pose) names itself and is a step of its own (two
  // mirrors in a row are two steps); a slider is named by its bone and its drag is one step
  const whole = typeof args.label === 'string'
  const label = whole ? (args.label as string) : `Pose ${boneLabel(figure, keys[0])}`
  return () =>
    stack.push({
      label,
      key: whole ? undefined : `pose:${figure}:${keys.sort().join(',')}`,
      undo: () => send('pose.set', { figure, values: old }).then(() => {}),
      redo: () => send('pose.set', args).then(() => {}),
    })
}

/** A reset or the eyes aimed: what moved is read from the pose once the renderer has it. */
function poseWhole(name: string, args: Record<string, unknown>): After {
  const figure = args.figure as string
  if (!figure) return
  const before = poseValues(figure)
  return () =>
    void settle().then(() => {
      const after = poseValues(figure)
      const keys = changedValues(before, after)
      if (!keys.length) return
      const old = Object.fromEntries(keys.map((k) => [k, before[k]]))
      const now = Object.fromEntries(keys.map((k) => [k, after[k]]))
      stack.push({
        label: name === 'pose.eyes' ? 'Eyes on camera' : 'Reset pose',
        undo: () => send('pose.set', { figure, values: old }).then(() => {}),
        redo: () => send('pose.set', { figure, values: now }).then(() => {}),
      })
    })
}

function materialSet(args: Record<string, unknown>): After {
  const prop = args.prop as string
  const ids = (Array.isArray(args.material) ? args.material : [args.material]).filter((m): m is string => typeof m === 'string')
  const keys = Object.keys((args.values ?? {}) as object)
  if (!prop || !ids.length || !keys.length) return
  const items = materials(prop)
  // a surface nobody had edited goes back with a reset, so it isn't marked as edited after. A key the
  // topic doesn't hold was null (a patch drops nulls: an iris never coloured), and null drops the edit.
  const old = ids.map((id) => {
    const values = items[id]?.values ?? {}
    return { id, untouched: !items[id]?.edited.length, values: Object.fromEntries(keys.map((k) => [k, k in values ? values[k] : null])) }
  })
  const first = items[ids[0]]?.name ?? 'surface'
  return () =>
    stack.push({
      label: ids.length > 1 ? `Material ${first} and ${ids.length - 1} more` : `Material ${first}`,
      key: `material:${prop}:${ids.join(',')}:${keys.sort().join(',')}`,
      undo: async () => {
        for (const o of old) await (o.untouched ? send('material.reset', { prop, material: [o.id] }) : send('material.set', { prop, material: [o.id], values: o.values }))
      },
      redo: () => send('material.set', args).then(() => {}),
    })
}

/**
 * A swap (eyes, a skin, makeup, a worn item's colour), never merged: on the stack now, in the order
 * the edit was made, so an edit made while it still runs (it bakes textures) comes after it. Undo
 * waits for it to end, then runs `back`; a swap the renderer refused changed nothing and goes.
 */
function swapStep(label: string, back: () => Promise<void>, again: () => Promise<void>): After {
  return (result) => {
    const done = finished(result)
    const step = stack.push({
      label,
      undo: async () => {
        if (!(await done)) return
        await back()
      },
      redo: again,
    })
    void done.then((ok) => {
      if (!ok) stack.drop(step)
    })
  }
}

/** Puts edits back on a prop's surfaces: those a swap cleared. */
async function putBack(prop: string, edits: Edits) {
  for (const e of edits) await send('material.set', { prop, material: [e.id], values: e.values })
}

/** Another pair of eyes: back to the ones before, then the eye surfaces' edits the swap cleared. */
function materialEyes(args: Record<string, unknown>): After {
  const prop = args.prop as string
  const t = topic<MaterialsTopic>(`materials/${prop}`)
  if (!prop || !t?.eyes) return
  // eyes a mixed preset (a character's skin) set go back as that preset's eye part
  const was = t.eyes.rel ?? t.eyes.preset ?? null
  const edits = eyeEdits(prop)
  const rel = typeof args.rel === 'string' ? args.rel : null
  return swapStep(
    `Eyes: ${rel ? fileTitle(rel) : "character's own"}`,
    async () => {
      await sendEyes(prop, was)
      await putBack(prop, edits)
    },
    () => sendEyes(prop, rel),
  )
}

/** Another skin: back to the one before and the makeup that was over it, then the skin's edits. */
function materialSkin(args: Record<string, unknown>): After {
  const prop = args.prop as string
  const skin = prop ? skinOf(prop) : undefined
  if (!skin) return
  const edits = editsOf(prop, skin.surfaces)
  const rel = typeof args.rel === 'string' ? args.rel : null
  return swapStep(
    `Skin: ${rel ? fileTitle(rel) : "character's own"}`,
    async () => {
      await sendSkin(prop, skin.from)
      if (skin.makeup) await sendMakeup(prop, skin.makeup)
      await putBack(prop, edits)
    },
    () => sendSkin(prop, rel),
  )
}

/** Other makeup: back to the makeup before, then the makeup colours the swap cleared. */
function materialMakeup(args: Record<string, unknown>): After {
  const prop = args.prop as string
  const skin = prop ? skinOf(prop) : undefined
  if (!skin) return
  const edits = editsOf(prop, skin.surfaces)
    .map((e) => ({ id: e.id, values: pick(e.values, ['makeupColor', 'makeupWeight']) }))
    .filter((e) => Object.keys(e.values).length)
  const rel = typeof args.rel === 'string' ? args.rel : null
  return swapStep(
    `Makeup: ${rel ? fileTitle(rel) : "the skin's own"}`,
    async () => {
      await sendMakeup(prop, skin.makeup)
      await putBack(prop, edits)
    },
    () => sendMakeup(prop, rel),
  )
}

/**
 * A worn item's colour, or several items' as one (a hair's pieces): each back to the colour it had
 * (those that had the same, together), then their surfaces' edits the swap cleared.
 */
function wardrobeColor(args: Record<string, unknown>): After {
  const prop = args.prop as string
  const ids = (Array.isArray(args.item) ? args.item : [args.item]).filter((i): i is string => typeof i === 'string')
  const pieces = prop ? ids.map((id) => ({ id, w: worn(prop)[id] })).filter((p) => p.w) : []
  if (!pieces.length) return
  // items are found again by what they are when the step runs: a figure loaded again (undo bringing
  // it back, a recovered scene) numbers its items afresh
  const all = worn(prop)
  const refs = pieces.map((p) => itemRef(all, p.id))
  const was = new Map<string | null, ItemRef[]>()
  pieces.forEach((p, i) => was.set(p.w.color ?? null, [...(was.get(p.w.color ?? null) ?? []), refs[i]]))
  const edits = editsOf(prop, [...new Set(pieces.flatMap((p) => surfacesOf(prop, p.w)))])
  const rel = typeof args.rel === 'string' ? args.rel : null
  const now = (items: ItemRef[]) => {
    const found = itemsNow(prop, items)
    return found.length === 1 ? found[0] : found
  }
  return swapStep(
    `${pieces[0].w.label ?? 'Item'}: ${rel ? fileTitle(rel) : 'as worn'}`,
    async () => {
      for (const [color, items] of was) await sendItemColor(prop, now(items), color)
      await putBack(prop, edits)
    },
    () => sendItemColor(prop, now(refs), rel),
  )
}

/**
 * What identifies a worn item across loads, as the scene file does: the file it was worn from and
 * its label (a hair worn from one file in several pieces has a piece per label), and which of the
 * items alike it is, should two have both the same.
 */
interface ItemRef {
  id: string
  key: string
  nth: number
}
const itemKey = (w: WornItem) => `${(w.rel ?? '').toLowerCase()}|${w.label ?? ''}`

function itemRef(items: Record<string, WornItem>, id: string): ItemRef {
  const key = itemKey(items[id])
  return { id, key, nth: Math.max(0, Object.keys(items).filter((i) => itemKey(items[i]) === key).indexOf(id)) }
}

/** The ids those worn items have now; one that is no longer found keeps the id it had. */
function itemsNow(prop: string, items: ItemRef[]): string[] {
  const current = Object.entries(worn(stack.resolve(prop)))
  return items.map((r) => current.filter(([, c]) => itemKey(c) === r.key)[r.nth]?.[0] ?? r.id)
}

function materialReset(args: Record<string, unknown>): After {
  const prop = args.prop as string
  const items = materials(prop)
  const named = args.material === undefined ? null : (Array.isArray(args.material) ? args.material : [args.material]).filter((m): m is string => typeof m === 'string')
  const old = Object.entries(items)
    .filter(([id, m]) => (named ? named.includes(id) : true) && m.edited.length)
    .map(([id, m]) => ({ id, values: pick(m.values, m.edited) }))
  if (!old.length) return
  return () =>
    stack.push({
      label: named ? 'Reset material' : 'Reset all materials',
      undo: async () => {
        for (const o of old) await send('material.set', { prop, material: [o.id], values: o.values })
      },
      redo: () => send('material.reset', args).then(() => {}),
    })
}

function wardrobeVisible(args: Record<string, unknown>): After {
  const prop = args.prop as string
  const item = worn(prop)[args.item as string]
  if (!item?.rel) return
  const rel = item.rel
  const was = item.visible !== false
  const set = async (visible: boolean) => {
    const id = await itemByRel(prop, rel, 0)
    if (id) await send('wardrobe.visible', { prop, item: id, visible })
  }
  return () => stack.push({ label: `${args.visible ? 'Show' : 'Hide'} ${item.label ?? rel}`, undo: () => set(was), redo: () => set(!!args.visible) })
}

function wardrobeRemove(args: Record<string, unknown>): After {
  const prop = args.prop as string
  const item = worn(prop)[args.item as string]
  if (!item?.rel) return
  const rel = item.rel
  const visible = item.visible !== false
  return () =>
    stack.push({
      label: `Take off ${item.label ?? rel}`,
      undo: async () => {
        await finished(await send('load', { rel, prop }))
        if (!visible) {
          const id = await itemByRel(prop, rel)
          if (id) await send('wardrobe.visible', { prop, item: id, visible: false })
        }
      },
      redo: async () => {
        const id = await itemByRel(prop, rel, 0)
        if (id) await send('wardrobe.remove', { prop, item: id })
      },
    })
}

function wardrobeCollision(args: Record<string, unknown>): After {
  const prop = args.prop as string
  const was = topic<{ collision?: { enabled?: boolean } }>(`wardrobe/${prop}`)?.collision?.enabled ?? true
  return () =>
    stack.push({
      label: `Collision ${args.on ? 'on' : 'off'}`,
      undo: () => send('wardrobe.collision', { prop, on: was }).then(() => {}),
      redo: () => send('wardrobe.collision', args).then(() => {}),
    })
}

function wardrobeCloth(args: Record<string, unknown>): After {
  const prop = args.prop as string
  const item = worn(prop)[args.item as string] as (WornItem & { cloth?: { on: boolean; native: boolean; strength: number } }) | undefined
  if (!item?.rel) return
  const rel = item.rel
  // what the item had: on as the file says (null) unless the user set it, and its strength
  const was = item.cloth ? { on: item.cloth.on === item.cloth.native ? null : item.cloth.on, strength: item.cloth.strength } : { on: null, strength: 1 }
  const set = async (v: { on?: unknown; strength?: unknown }) => {
    const id = await itemByRel(prop, rel, 0)
    if (id) await send('wardrobe.cloth', { prop, item: id, ...v })
  }
  const label = 'on' in args ? `Cloth ${args.on ? 'on' : 'off'}: ${item.label ?? rel}` : `Cloth strength ${args.strength}: ${item.label ?? rel}`
  return () => stack.push({ label, undo: () => set(was), redo: () => set({ ...('on' in args ? { on: args.on } : {}), ...('strength' in args ? { strength: args.strength } : {}) }) })
}

function dforceEnable(args: Record<string, unknown>): After {
  const prop = args.prop as string
  const was = !!topic<{ enabled?: boolean }>(`dforce/${prop}`)?.enabled
  return () =>
    stack.push({
      label: `dForce ${args.on ? 'on' : 'off'}`,
      undo: () => send('dforce.enable', { prop, on: was }).then(() => {}),
      redo: () => send('dforce.enable', args).then(() => {}),
    })
}

function dforceMode(args: Record<string, unknown>): After {
  const prop = args.prop as string
  const was = topic<{ mode?: string }>(`dforce/${prop}`)?.mode ?? 'settle'
  return () =>
    stack.push({
      label: `dForce ${args.mode === 'live' ? 'live' : args.mode === 'gpu' ? 'live on the GPU' : 'settle'}`,
      undo: () => send('dforce.mode', { prop, mode: was }).then(() => {}),
      redo: () => send('dforce.mode', args).then(() => {}),
    })
}

/** A load or a wear: a new prop, a worn item, or a preset's dials, pose and surfaces; read once its job ends. */
function loadLike(name: string, args: Record<string, unknown>): After {
  const figure = (typeof args.prop === 'string' ? args.prop : null) ?? native.figure
  const before = snapshot(figure)
  const file = String(args.rel ?? args.path ?? '').replace(/\\/g, '/').split('/').pop() ?? ''
  return (result) =>
    void finished(result).then(async (done) => {
      if (!done) return
      await settle()
      let changes = changesSince(before)
      if (isEmpty(changes)) return
      const label = changes.added.length ? `Add ${nameOf(changes.added[0])}` : changes.wornAdded.length ? `Wear ${changes.wornAdded[0].label}` : `Apply ${file.replace(/\.duf$/i, '')}`
      stack.push({
        label,
        undo: () => revert(changes, figure),
        redo: async () => {
          const at = snapshot(figure ? stack.resolve(figure) : null)
          await finished(await send(name, args))
          await settle()
          const again = changesSince(at)
          // the props it adds this time stand for the ones it added the first time, and what it
          // wore went on the figure as the step names it
          changes.added.forEach((id, i) => again.added[i] && stack.alias(id, again.added[i]))
          const wornAdded = again.wornAdded.map((w) => (figure && w.prop === at.figure ? { ...w, prop: figure } : w))
          changes = { ...again, added: changes.added, wornAdded }
        },
      })
    })
}

async function beforeEdit(name: string, args: Record<string, unknown>): Promise<After> {
  switch (name) {
    case 'scene.clear':
      stack.clear()
      return
    case 'prop.set':
      return propSet(args)
    case 'prop.add':
      // a file's prop.add comes from putting a prop back, which is not recorded; the Add menu's are cameras and lights
      return args.kind ? propAdd(args) : undefined
    case 'prop.duplicate':
      return propDuplicate(args)
    case 'prop.remove':
      return propRemove(args)
    case 'morph.set':
      return morphSet(args)
    case 'morph.reset':
      return morphReset(args)
    case 'pose.set':
      return poseSet(args)
    case 'pose.reset':
    case 'pose.eyes':
      return poseWhole(name, args)
    case 'material.set':
      return materialSet(args)
    case 'material.reset':
      return materialReset(args)
    case 'material.eyes':
      return materialEyes(args)
    case 'material.skin':
      return materialSkin(args)
    case 'material.makeup':
      return materialMakeup(args)
    case 'wardrobe.color':
      return wardrobeColor(args)
    case 'wardrobe.visible':
      return wardrobeVisible(args)
    case 'wardrobe.remove':
      return wardrobeRemove(args)
    case 'wardrobe.collision':
      return wardrobeCollision(args)
    case 'wardrobe.cloth':
      return wardrobeCloth(args)
    case 'dforce.enable':
      return dforceEnable(args)
    case 'dforce.mode':
      return dforceMode(args)
    case 'load':
    case 'wear':
      return loadLike(name, args)
  }
}

// ------------------------------------------------------------ edits made in the viewport

let pressed: { transforms: Map<string, Transform>; pose: { figure: string; values: Values } | null } | null = null

/** A press in the viewport: the props' places, and in the Pose tab the figure's pose, as they are. */
export function viewportDown() {
  // the renderer bounds its own drags, press to release
  if (!native.base || !native.history || inRenderer()) return
  const figure = app.tab === 'pose' ? native.figure : null
  pressed = {
    transforms: new Map(native.props.map((p) => [p.id, copyTransform(p)])),
    pose: figure ? { figure, values: poseValues(figure) } : null,
  }
}

/** The release: what the drag moved becomes a step, once the renderer's last patches are in. */
export function viewportUp() {
  const was = pressed
  pressed = null
  if (!was) return
  void settle(300).then(() => {
    const moved = native.props.filter((p) => was.transforms.has(p.id) && !sameTransform(was.transforms.get(p.id)!, copyTransform(p)))
    if (moved.length) {
      const old = moved.map((p) => ({ id: p.id, transform: was.transforms.get(p.id)! }))
      const now = moved.map((p) => ({ id: p.id, transform: copyTransform(p) }))
      const put = async (list: typeof old) => {
        for (const m of list) await send('prop.set', { prop: m.id, transform: m.transform })
      }
      push({ label: moved.length === 1 ? `Move ${moved[0].name}` : `Move ${moved.length} props`, undo: () => put(old), redo: () => put(now) })
    }
    if (was.pose) {
      const { figure, values } = was.pose
      const after = poseValues(figure)
      const keys = changedValues(values, after)
      if (keys.length) {
        const old = Object.fromEntries(keys.map((k) => [k, values[k]]))
        const now = Object.fromEntries(keys.map((k) => [k, after[k]]))
        push({
          label: `Pose ${boneLabel(figure, keys[0])}`,
          undo: () => send('pose.set', { figure, values: old }).then(() => {}),
          redo: () => send('pose.set', { figure, values: now }).then(() => {}),
        })
      }
    }
  })
}

function push(step: Step) {
  stack.push(step)
}

/** Starts recording. Once, at startup. */
export function installHistory() {
  native.beforeEdit = (name, args) => {
    if (!inRenderer()) {
      ownStack()
      return beforeEdit(name, args)
    }
    own.stale = true
    return Promise.resolve()
  }
  native.onHistoryReset = () => {
    own.stale = false
    stack.clear()
  }
  // a crash that took the scene keeps the history (NativeClient.stop); the recovered copy's
  // props answer to the ids the history names
  native.onHistoryRemap = (ids) => stack.remap(ids)
}
