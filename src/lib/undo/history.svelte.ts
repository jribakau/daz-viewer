// Undo for the scene of props. The renderer keeps no history of its own for props, so the app does:
// just before an edit command goes (native.beforeEdit), what it will replace is read from the
// renderer's topics, and a step is kept that sends it back (undo/stack.ts). Edits made in the
// viewport (the gizmo, a bone's rings, orbiting through an unlocked camera) send no command; they
// are read as a difference across the press and release. A step's commands are sent with
// `record: false`, so undoing is not itself recorded.
//
// What is undone: a prop's place, name, visibility, what it rides on, a camera's lens, a light;
// adding, duplicating and removing props; morphs, pose, material edits, eyes, presets; wearing and
// taking off, hiding worn items, dForce. Not: the Light, View and Render tabs, which are settings, not the
// scene. Opening a scene file, New, and a renderer restart start the history again.

import { app } from '../state/app.svelte'
import { native } from '../state/native.svelte'
import { recordProp, restoreProp } from '../native/scene'
import type { PropInfo, Vec3 } from '../native/props'
import type { MaterialsTopic } from '../native/materials'
import { fileTitle } from '../eyes'
import { UndoStack, type Step } from './stack'

/** What the Undo and Redo buttons say: the label of the step each would take, or null. */
export const undoHistory = $state({ undo: null as string | null, redo: null as string | null })

const stack = new UndoStack({
  changed: () => {
    undoHistory.undo = stack.undoLabel
    undoHistory.redo = stack.redoLabel
  },
  failed: (label, e) => app.notify(`Could not undo or redo "${label}": ${(e as Error).message ?? e}`, 'error'),
})

export const undo = () => stack.undo()
export const redo = () => stack.redo()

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

/** The eye surfaces' own edits (an iris colour, a sclera): what a swap of the eyes clears. */
function eyeEdits(prop: string | null): { id: string; values: Record<string, unknown> }[] {
  const t = prop ? topic<MaterialsTopic>(`materials/${prop}`) : undefined
  const items = t?.items ?? {}
  return (t?.eyes?.surfaces ?? []).filter((id) => items[id]?.edited.length).map((id) => ({ id, values: pick(items[id].values, items[id].edited) }))
}

function worn(prop: string): Record<string, WornItem> {
  return topic<{ items?: Record<string, WornItem> }>(`wardrobe/${prop}`)?.items ?? {}
}

const copyTransform = (p: PropInfo): Transform => ({ t: [...p.transform.t], r: [...p.transform.r], s: [...p.transform.s] })
const sameTransform = (a: Transform, b: Transform) => [...a.t, ...a.r, ...a.s].every((v, i) => Math.abs(v - [...b.t, ...b.r, ...b.s][i]) < 1e-6)
const pick = <T extends object>(from: T, keys: string[]) => Object.fromEntries(keys.filter((k) => k in from).map((k) => [k, (from as Record<string, unknown>)[k]]))
const changedValues = (before: Values, after: Values) => Object.keys(after).filter((k) => k in before && Math.abs(after[k] - before[k]) > 1e-9)
const settle = (ms = 400) => new Promise((r) => setTimeout(r, ms))
const nameOf = (id: string) => native.prop(stack.resolve(id))?.name ?? 'the prop'

// ------------------------------------------------------------ sending, with ids made again

/** The ids a command names, as they are now: a prop that undo put back has a new one. */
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

/** Puts eyes on a figure (a preset, or null for the character's own); throws when the renderer refuses. */
async function sendEyes(prop: string, rel: string | null) {
  const answer = await send<{ job?: unknown } | null>('material.eyes', { prop, rel })
  if (answer?.job !== undefined) await native.waitJob(answer.job)
}

// ------------------------------------------------------------ a whole figure's state, for presets and wears

interface Snapshot {
  props: Set<string>
  worn: Map<string, Set<string>>
  figure: string | null
  morphs: Values
  pose: Values
  materials: Record<string, Record<string, unknown>>
  eyes: ReturnType<typeof eyesOf>
  eyeEdits: ReturnType<typeof eyeEdits>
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
  eyes?: { from: string | null; surfaces: string[]; edits: ReturnType<typeof eyeEdits> }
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
  return {
    added,
    wornAdded,
    morphs: Object.fromEntries(changedValues(before.morphs, morphs).map((k) => [k, before.morphs[k]])),
    pose: Object.fromEntries(changedValues(before.pose, pose).map((k) => [k, before.pose[k]])),
    materials: matOld,
    ...(eyes ? { eyes } : {}),
  }
}

const isEmpty = (c: Changes) =>
  !c.added.length && !c.wornAdded.length && !Object.keys(c.morphs).length && !Object.keys(c.pose).length && !Object.keys(c.materials).length && !c.eyes

/**
 * Puts back what a load or a wear changed: takes off and removes what it added, and resets what it
 * set. Eyes that can't go back (their preset since uninstalled) don't stop the rest; the step still
 * fails after, saying so.
 */
async function revert(c: Changes, figure: string | null) {
  // the eyes first: they put their surfaces back whole, texture maps and all, which values can't
  let eyesFailed: unknown = null
  const eyesBack = figure && c.eyes ? await sendEyes(figure, c.eyes.from).then(() => true, (e) => ((eyesFailed = e), false)) : false
  for (const w of c.wornAdded) {
    const item = await itemByRel(w.prop, w.rel, 0)
    if (item) await send('wardrobe.remove', { prop: w.prop, item })
  }
  for (const id of c.added) await send('prop.remove', { prop: id })
  if (figure && Object.keys(c.morphs).length) await send('morph.set', { figure, values: c.morphs })
  if (figure && Object.keys(c.pose).length) await send('pose.set', { figure, values: c.pose })
  if (figure) {
    // eyes put back have their surfaces as before the load but for the edits; eyes that failed get the values
    for (const [id, values] of Object.entries(c.materials)) if (!(eyesBack && c.eyes?.surfaces.includes(id))) await send('material.set', { prop: figure, material: [id], values })
    if (eyesBack) for (const e of c.eyes!.edits) await send('material.set', { prop: figure, material: [e.id], values: e.values })
  }
  if (eyesFailed) throw eyesFailed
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
  if (parent !== undefined) await send('prop.set', { prop: id, parent: typeof parent === 'string' ? stack.resolve(parent) : null })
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
          await send('prop.set', { prop: r.id, parent: again })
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
  return () =>
    stack.push({
      label: `Pose ${boneLabel(figure, keys[0])}`,
      key: `pose:${figure}:${keys.sort().join(',')}`,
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

/** Another pair of eyes: back to the ones before, then the eye surfaces' edits the swap cleared. Never merged. */
function materialEyes(args: Record<string, unknown>): After {
  const prop = args.prop as string
  const t = topic<MaterialsTopic>(`materials/${prop}`)
  if (!prop || !t?.eyes) return
  // eyes a mixed preset (a character's skin) set go back as that preset's eye part
  const was = t.eyes.rel ?? t.eyes.preset ?? null
  const edits = eyeEdits(prop)
  const rel = typeof args.rel === 'string' ? args.rel : null
  const label = `Eyes: ${rel ? fileTitle(rel) : "character's own"}`
  // the step goes on the stack now, in the order the edit was made: an edit made while the swap
  // still runs (it bakes textures) comes after it. Undo waits for the swap to end first.
  return (result) => {
    const done = finished(result)
    const step = stack.push({
      label,
      undo: async () => {
        if (!(await done)) return
        await sendEyes(prop, was)
        for (const e of edits) await send('material.set', { prop, material: [e.id], values: e.values })
      },
      redo: () => sendEyes(prop, rel),
    })
    // a swap the renderer refused changed nothing
    void done.then((ok) => {
      if (!ok) stack.drop(step)
    })
  }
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
        undo: () => revert(changes, figure ? stack.resolve(figure) : null),
        redo: async () => {
          const at = snapshot(figure ? stack.resolve(figure) : null)
          await finished(await send(name, args))
          await settle()
          const again = changesSince(at)
          // the props it adds this time stand for the ones it added the first time
          changes.added.forEach((id, i) => again.added[i] && stack.alias(id, again.added[i]))
          changes = { ...again, added: changes.added }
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
  if (!native.base || !native.history) return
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
  native.beforeEdit = beforeEdit
  native.onHistoryReset = () => stack.clear()
}
