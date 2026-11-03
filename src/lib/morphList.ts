// The morph panel's list as flat rows, so a long list renders only what is in view (virtualGrid.ts,
// one column): a section's heading, then its sliders. A figure has thousands of morphs, sorted here
// into the tabs of a character editor from what each morph's file says of it (placeOf).

/** A morph dial as the renderer's morphs topic lists it. */
export interface MorphChannel {
  name: string
  label: string
  /** The folder it came from, or the worn item it belongs to. */
  group: string
  value: number
  min: number
  max: number
  /** Not a dial: its file says so, or something else drives it (joint correctives follow bone rotations). */
  hidden?: boolean
  /** DAZ's parameter group, e.g. "/Full Body/People/Feminine"; missing until its file has been read, and on a worn item's. */
  path?: string
  /** DAZ's region, e.g. "Legs". */
  region?: string
  /** DAZ's presentation, e.g. "Modifier/Shape". */
  kind?: string
  /** Where its file's default stands it, when that isn't 0. */
  rest?: number
  /** What it can do, once the renderer's audit has told; missing means nobody knows. */
  reach?: MorphReach
  /** Its file was read and holds nothing. */
  inert?: boolean
  /** The worn items it moves, through their own copy of it. */
  items?: string[]
}

/** What a dial does across its range, all else at rest (figure/pose/morph_reach.hpp). */
export interface MorphReach {
  /** The furthest it moves the skin. */
  cm: number
  /** The furthest it turns a joint. */
  deg: number
  /** Morphs with deltas it adds to, though what else they read may hold them at 0. */
  morphs: number
  /** Bones it rotates, moves or scales. */
  bones: number
  /** Morphs and bones it only multiplies. */
  scales: number
}

export type MorphTab = 'shape' | 'character' | 'body' | 'face' | 'expression' | 'pose' | 'fit' | 'other'

/** What the renderer's general body sliders say they are (figure/morph/shape_sliders.hpp). */
const SHAPE_KIND = 'Modifier/FvShape'

export const MORPH_TABS: { id: MorphTab; label: string; title: string }[] = [
  { id: 'shape', label: 'Shape', title: 'General body sliders, -1 to +1 from the character as loaded' },
  { id: 'character', label: 'Character', title: 'Whole characters to blend, and their heads and bodies on their own' },
  { id: 'body', label: 'Body', title: 'Size and proportions, by body part' },
  { id: 'face', label: 'Face', title: 'The shape of the face, by feature' },
  { id: 'expression', label: 'Expression', title: 'Expressions, and what the face can do' },
  { id: 'pose', label: 'Pose', title: 'Hands, feet, flexing and other body movement' },
  { id: 'fit', label: 'Fit', title: 'What worn items offer, and the marks clothing leaves on skin' },
  { id: 'other', label: 'Other', title: 'Everything else' },
]

/** Where a dial sits in the panel. */
export interface MorphPlace {
  tab: MorphTab
  section: string
  /** A product's set of expressions: long, and folded until asked for. */
  pack?: true
}

/** Sections in the order they read best; a section not named here (a product's) follows, A to Z. */
const SECTION_ORDER: Partial<Record<MorphTab, string[]>> = {
  shape: ['Overall', 'Head & neck', 'Chest', 'Torso', 'Arms', 'Hands', 'Legs', 'Feet'],
  character: ['Whole character', 'Head only', 'Body only', 'Details'],
  body: ['Overall', 'Head & neck', 'Chest', 'Torso', 'Arms', 'Hands', 'Legs', 'Feet'],
  face: ['Overall', 'Eyes', 'Eyelashes', 'Brow', 'Nose', 'Mouth & lips', 'Cheeks & jaw', 'Ears'],
  expression: ['Eyes', 'Brow', 'Nose', 'Mouth & lips', 'Cheeks & jaw', 'Ears', 'Visemes'],
  pose: ['Neck', 'Torso', 'Hip', 'Arms', 'Hands', 'Legs', 'Feet'],
}

/** A feature of the face from words in a dial's label or path, or nothing. */
function faceFeature(text: string): string | null {
  if (/lash/.test(text)) return 'Eyelashes'
  if (/brow/.test(text)) return 'Brow'
  if (/eye|iris|pupil|lid/.test(text)) return 'Eyes'
  if (/nose|nasal|nostril/.test(text)) return 'Nose'
  if (/\bears?\b|ears\d/.test(text)) return 'Ears'
  if (/cheek|jaw|chin/.test(text)) return 'Cheeks & jaw'
  if (/mouth|\blips?\b|teeth|tongue|smile/.test(text)) return 'Mouth & lips'
  return null
}

/** DAZ's regions of the body, as a section of the Body tab. */
const BODY_REGION: Record<string, string> = {
  Actor: 'Overall',
  Head: 'Head & neck',
  Neck: 'Head & neck',
  Chest: 'Chest',
  Waist: 'Torso',
  Hip: 'Torso',
  Arms: 'Arms',
  Hands: 'Hands',
  Legs: 'Legs',
  Feet: 'Feet',
}

const FACE_REGIONS = new Set(['Face', 'Eyes', 'Ears', 'Nose', 'Mouth'])

/** A path's segment past the given start, without what only says it's a set of expressions. */
function productName(segment: string): string {
  return segment.replace(/\s*Expressions?(\s*\d+)?\s*$/i, '').trim() || segment
}

function place(ch: MorphChannel): MorphPlace {
  const path = ch.path ?? ''
  const parts = path.split('/').filter(Boolean)
  const lowerPath = path.toLowerCase()
  const label = ch.label.toLowerCase().replace(/_+/g, ' ')
  const region = ch.region ?? ''

  if (ch.kind === SHAPE_KIND) return { tab: 'shape', section: BODY_REGION[region] ?? 'Overall' }

  // a worn item's own dials, or a dial its file hasn't described (yet)
  if (!path && !region && !ch.kind) return /@/.test(ch.name) ? { tab: 'fit', section: ch.group } : { tab: 'other', section: ch.group }

  if (ch.kind === 'Modifier/Utility') return { tab: 'other', section: 'Utilities' }
  if (ch.kind === 'Modifier/Clone') return { tab: 'other', section: 'Clones' }

  // what clothing does to skin
  if (lowerPath.startsWith('/clothing') || /pressure|dig into the skin/.test(label))
    return { tab: 'fit', section: parts[1] && lowerPath.startsWith('/clothing') ? parts[parts.length - 1] : 'Skin under clothing' }

  if (lowerPath.startsWith('/pose controls')) {
    const area = parts[1] ?? ''
    if (area === 'Head') {
      const what = parts[2] ?? ''
      if (/^expressions/i.test(what)) return parts[3] ? { tab: 'expression', section: productName(parts[3]), pack: true } : { tab: 'expression', section: 'Expressions' }
      if (what === 'Visemes') return { tab: 'expression', section: 'Visemes' }
      return { tab: 'expression', section: faceFeature(what.toLowerCase()) ?? what ?? 'Other' }
    }
    // these move a body's shape about, rather than posing it
    if (/^breasts?\b/.test(label)) return { tab: 'body', section: 'Chest' }
    return { tab: 'pose', section: area === 'Hip' || area === 'Neck' || area === 'Torso' || area === 'Arms' || area === 'Hands' || area === 'Legs' || area === 'Feet' ? area : area || 'Other' }
  }

  // a character, its head or its body, whichever folder its maker chose. A proportion is not one
  const proportion = /^proportion\b/.test(label)
  const asymmetry = /asymmetry/.test(label)
  const under = lowerPath.startsWith('/people') || lowerPath.startsWith('/full body')
  if (!proportion && !asymmetry && (under || /\b(head|body)$/.test(label)) && !lowerPath.startsWith('/full body/base')) {
    if (/\b(hd|details|nails|navel|lashes|eyelashes|mouth|eyes|feet|breasts|nipples|proportions|shape|adjustment|ribs|cranium)\b/.test(label) || /\bjcm\b/.test(label))
      return { tab: 'character', section: 'Details' }
    if (/\bhead$/.test(label)) return { tab: 'character', section: 'Head only' }
    if (/\bbody\b/.test(label)) return { tab: 'character', section: 'Body only' }
    return { tab: 'character', section: 'Whole character' }
  }

  if (proportion || lowerPath.startsWith('/full body/base')) return { tab: 'body', section: BODY_REGION[region] ?? 'Overall' }

  // the face: by what the dial says it moves, then by the file's region
  const faceWords = asymmetry || lowerPath.startsWith('/eyelashes') || lowerPath.startsWith('/brow') || lowerPath.startsWith('/lips') || lowerPath.startsWith('/cheeks')
  if (faceWords || FACE_REGIONS.has(region)) {
    const feature = faceFeature(`${label} ${lowerPath}`) ?? faceFeature(region.toLowerCase())
    return { tab: 'face', section: feature ?? 'Overall' }
  }
  if (region === 'Head') return { tab: 'face', section: faceFeature(label) ?? 'Overall' }
  if (lowerPath.startsWith('/neck')) return { tab: 'body', section: 'Head & neck' }
  if (BODY_REGION[region] && region !== 'Actor') return { tab: 'body', section: BODY_REGION[region] }

  // a shape its maker gave no region, that says what it shapes
  const named = ch.kind === 'Modifier/Shape' ? faceFeature(label) : null
  if (named) return { tab: 'face', section: named }

  return { tab: 'other', section: parts[parts.length - 1] || ch.group || 'Other' }
}

// worked out once per dial: the list is built again every frame a slider moves
const places = new Map<string, MorphPlace>()

/** The tab and section a dial belongs in. */
export function placeOf(ch: MorphChannel): MorphPlace {
  const key = `${ch.name}\n${ch.label}\n${ch.path ?? ''}\n${ch.region ?? ''}\n${ch.kind ?? ''}\n${ch.group}`
  let p = places.get(key)
  if (!p) places.set(key, (p = place(ch)))
  return p
}

/** The general body sliders moved from where the character loaded, by name. */
export function changedShapeSliders(channels: readonly MorphChannel[]): string[] {
  return channels.filter((c) => c.kind === SHAPE_KIND && c.value !== 0).map((c) => c.name)
}

/** A dial's label as a row shows it: "Proportion" says nothing on the Body tab, and a maker's underscores nothing anywhere. */
export function dialLabel(ch: MorphChannel): string {
  return ch.label.replace(/^Proportion\s+/, '').replace(/_+/g, ' ').trim() || ch.label
}

/** Below this across its range a dial is left out of browsing. 1 cm would take real lip and eyelid motion with it. */
export const MORPH_TINY_CM = 0.2

export type DialStrength = 'none' | 'tiny' | 'works-with-others' | 'ok' | 'unknown'

/**
 * What a dial does by itself. A joint it rotates, moves or scales counts whatever the skin's number
 * says, as does a worn item's own copy, which the number doesn't measure. A dial that reaches morphs
 * but moves none of them works with other dials: a combo, or a gate.
 */
export function dialStrength(ch: MorphChannel): DialStrength {
  if (ch.kind === SHAPE_KIND || ch.items?.length) return 'ok'
  const r = ch.reach
  if (!r) return ch.inert ? 'none' : 'unknown'
  if (r.deg > 0 || r.bones > 0 || r.cm >= MORPH_TINY_CM) return 'ok'
  if (r.cm > 0) return 'tiny'
  return r.morphs > 0 || r.scales > 0 ? 'works-with-others' : 'none'
}

/** The row is dimmed: moving it is free, but little will come of it. */
export function dialIsWeak(ch: MorphChannel): boolean {
  const s = dialStrength(ch)
  return s === 'tiny' || s === 'none'
}

function cmText(cm: number): string {
  return cm < 0.1 ? '<0.1 cm' : `${cm < 10 ? cm.toFixed(1) : Math.round(cm)} cm`
}

const plural = (n: number, one: string) => `${n} ${one}${n === 1 ? '' : 's'}`

/** What a dial does, in words for its tooltip: the most it does, or why it does so little. Nothing when nobody knows. */
export function dialReason(ch: MorphChannel): string | null {
  if (ch.kind === SHAPE_KIND) return null
  const r = ch.reach
  if (r && r.deg > 0) return `Turns joints up to ${r.deg < 1 ? r.deg.toFixed(1) : Math.round(r.deg)}°`
  if (r && r.bones > 0) return `Moves or scales ${plural(r.bones, 'bone')}`
  if (r && r.cm >= MORPH_TINY_CM) return `Moves up to ${cmText(r.cm)} across its range`
  if (ch.items?.length) return `Moves ${ch.items.join(', ')}`
  if (r && r.cm > 0) return r.cm < 0.1 ? 'Moves under 0.1 cm across its range' : `Moves up to ${cmText(r.cm)} across its range`
  if (r && r.scales > 0) return `Scales ${plural(r.scales, 'other morph')}: no effect alone`
  if (r && r.morphs > 0) return `Works with other dials on ${plural(r.morphs, 'morph')}: no effect alone`
  return r || ch.inert ? 'Moves nothing on this figure' : null
}

/** A section's heading, or a dial. `open` is on the heading of a pack that folds, and no other. */
export type MorphRow = { kind: 'group'; group: string; count: number; open?: boolean } | { kind: 'morph'; ch: MorphChannel }

/** What the list knows a row by, from one build of it to the next. */
export function morphRowKey(row: MorphRow): string {
  return row.kind === 'group' ? `#${row.group}` : row.ch.name
}

/**
 * How far to scroll so that what's in view stays where it is when rows come or go around it (the audit
 * landing after the list did, a pack folding), with every row `rowHeight` tall and the viewport showing
 * `viewHeight` starting `top` below the list's top edge. It holds `pin`, a dial being dragged, when that
 * is in view; else the first row in view; else, with that one gone, the next that stays.
 */
export function scrollShift(before: readonly MorphRow[], after: readonly MorphRow[], top: number, viewHeight: number, rowHeight: number, pin?: string): number {
  const first = Math.max(0, Math.floor(top / rowHeight))
  const last = Math.min(before.length, Math.ceil((top + viewHeight) / rowHeight))
  let from = first
  for (let i = first; i < last; i++) if (morphRowKey(before[i]) === pin) from = i
  if (from >= before.length) return 0
  if (after[from] && morphRowKey(after[from]) === morphRowKey(before[from])) return 0
  const at = new Map(after.map((row, i) => [morphRowKey(row), i]))
  for (let i = from; i < before.length; i++) {
    const to = at.get(morphRowKey(before[i]))
    if (to !== undefined) return (to - i) * rowHeight
  }
  return 0
}

/** Which dials the list shows: a tab's, the starred ones, or the ones changed last. */
export type MorphShow = 'all' | 'favorites' | 'recent'

export interface MorphListOptions {
  filter: string
  onlyActive: boolean
  show?: MorphShow
  /** Starred dial names, kept across figures (a figure lists the ones it has). */
  favorites?: readonly string[]
  /** Dials changed from the panel, newest first. */
  recent?: readonly string[]
  /** The tab listed, when nothing asks for every tab (a search, Changed, Favourites). */
  tab?: MorphTab
  /** One section of the tab, or all of them. */
  section?: string | null
  /** The packs unfolded in the Expression tab's All view, by section. */
  expanded?: readonly string[]
  /** List the weak dials a tab leaves out. */
  showAll?: boolean
  /** Dials moved in this view: they stay where they are, even back at rest under the pointer. */
  held?: ReadonlySet<string>
}

/** How many dials the recent list keeps. */
export const RECENT_MORPHS = 24

/** A dial just changed goes to the front of the recent list; a repeat moves there. */
export function pushRecentMorphs(list: readonly string[], names: Iterable<string>, max = RECENT_MORPHS): string[] {
  const front = [...new Set(names)].reverse()
  const seen = new Set(front)
  return [...front, ...list.filter((n) => !seen.has(n))].slice(0, max)
}

/** Stars or unstars a dial. */
export function toggleFavorite(list: readonly string[], name: string): string[] {
  return list.includes(name) ? list.filter((n) => n !== name) : [...list, name]
}

function sectionRank(tab: MorphTab, section: string): number {
  const i = SECTION_ORDER[tab]?.indexOf(section) ?? -1
  return i < 0 ? 1000 : i
}

function compareSections(tab: MorphTab, a: string, b: string): number {
  return sectionRank(tab, a) - sectionRank(tab, b) || a.localeCompare(b)
}

const TAB_ORDER = new Map(MORPH_TABS.map((t, i) => [t.id, i]))

/** Whether a dial is changed: moved from its default, or applied away from it through what drives it. */
export function changed(ch: MorphChannel, weightOf: (name: string) => number): boolean {
  const rest = ch.rest ?? 0
  return ch.value !== rest || weightOf(ch.name) !== rest
}

/** Whether browsing a tab lists a dial without Show all. Unknown stays: only what's known to do little goes. */
export function listedInBrowse(ch: MorphChannel, weightOf: (name: string) => number, held?: ReadonlySet<string>): boolean {
  const s = dialStrength(ch)
  return s === 'ok' || s === 'unknown' || changed(ch, weightOf) || !!held?.has(ch.name)
}

export interface MorphSectionCount {
  section: string
  /** The dials listed. */
  count: number
  changed: number
  /** The dials left out until Show all. */
  hidden: number
}

export interface MorphTabCount {
  tab: MorphTab
  count: number
  changed: number
  hidden: number
  sections: MorphSectionCount[]
}

/** The tabs with dials to list, with their sections in order, how many of each are changed and how many left out. */
export function morphTabs(channels: readonly MorphChannel[], weightOf: (name: string) => number, opts: Pick<MorphListOptions, 'showAll' | 'held'> = {}): MorphTabCount[] {
  const tabs = new Map<MorphTab, Map<string, MorphSectionCount>>()
  for (const ch of channels) {
    if (ch.hidden) continue
    const { tab, section } = placeOf(ch)
    let sections = tabs.get(tab)
    if (!sections) tabs.set(tab, (sections = new Map()))
    let s = sections.get(section)
    if (!s) sections.set(section, (s = { section, count: 0, changed: 0, hidden: 0 }))
    if (opts.showAll || listedInBrowse(ch, weightOf, opts.held)) s.count++
    else s.hidden++
    if (changed(ch, weightOf)) s.changed++
  }
  return MORPH_TABS.flatMap(({ id }) => {
    const all = [...(tabs.get(id)?.values() ?? [])]
    const sections = all.filter((s) => s.count > 0).sort((a, b) => compareSections(id, a.section, b.section))
    if (!sections.length) return []
    return [{ tab: id, count: sections.reduce((n, s) => n + s.count, 0), changed: sections.reduce((n, s) => n + s.changed, 0), hidden: all.reduce((n, s) => n + s.hidden, 0), sections }]
  })
}

/**
 * The channels to list, not hidden: a tab's (or one section's), or across every tab when a search,
 * Changed or Favourites asks, with the tab in each heading. Sections in their order and dials A to Z,
 * so that a slider doesn't move as it is dragged; the recent view is one group in the order they were
 * changed. Only a tab is thinned: it leaves out weak dials until Show all, and in the Expression tab's
 * All view a pack folds to its heading and its changed dials. Anything looking across tabs was asked
 * for by name or by change, and lists them all.
 */
export function morphRows(channels: readonly MorphChannel[], weightOf: (name: string) => number, opts: MorphListOptions): MorphRow[] {
  const f = opts.filter.trim().toLowerCase()
  const show = opts.show ?? 'all'
  if (show === 'recent') {
    const byName = new Map(channels.map((c) => [c.name, c]))
    const list = (opts.recent ?? [])
      .map((n) => byName.get(n))
      .filter((ch): ch is MorphChannel => !!ch && !ch.hidden && keep(ch, weightOf, opts.onlyActive, f))
    return list.length ? [{ kind: 'group', group: 'Recent', count: list.length }, ...list.map((ch) => ({ kind: 'morph' as const, ch }))] : []
  }
  const starred = show === 'favorites' ? new Set(opts.favorites ?? []) : null
  const acrossTabs = !opts.tab || !!f || opts.onlyActive || !!starred
  const folding = !acrossTabs && opts.tab === 'expression' && !opts.section
  const groups = new Map<string, { tab: MorphTab; section: string; pack: boolean; list: MorphChannel[] }>()
  for (const ch of channels) {
    if (ch.hidden) continue
    if (starred && !starred.has(ch.name)) continue
    if (!keep(ch, weightOf, opts.onlyActive, f)) continue
    const { tab, section, pack } = placeOf(ch)
    if (!acrossTabs && (tab !== opts.tab || (opts.section && section !== opts.section))) continue
    if (!acrossTabs && !opts.showAll && !listedInBrowse(ch, weightOf, opts.held)) continue
    const key = `${tab}/${section}`
    let g = groups.get(key)
    if (!g) groups.set(key, (g = { tab, section, pack: false, list: [] }))
    if (pack) g.pack = true
    g.list.push(ch)
  }
  const ordered = [...groups.values()].sort((a, b) => (TAB_ORDER.get(a.tab) ?? 0) - (TAB_ORDER.get(b.tab) ?? 0) || compareSections(a.tab, a.section, b.section))
  const rows: MorphRow[] = []
  for (const g of ordered) {
    const tabLabel = MORPH_TABS.find((t) => t.id === g.tab)?.label ?? g.tab
    const heading = acrossTabs ? `${tabLabel} · ${g.section}` : g.section
    const foldable = folding && g.pack
    const open = !foldable || (opts.expanded ?? []).includes(g.section)
    // one section picked: what's picked says it already
    if (acrossTabs || !opts.section) rows.push(foldable ? { kind: 'group', group: heading, count: g.list.length, open } : { kind: 'group', group: heading, count: g.list.length })
    g.list.sort((a, b) => a.label.localeCompare(b.label))
    for (const ch of g.list) if (open || !placeOf(ch).pack || changed(ch, weightOf) || opts.held?.has(ch.name)) rows.push({ kind: 'morph', ch })
  }
  return rows
}

function keep(ch: MorphChannel, weightOf: (name: string) => number, onlyActive: boolean, f: string): boolean {
  if (onlyActive && !changed(ch, weightOf)) return false
  return !f || ch.label.toLowerCase().includes(f) || ch.name.toLowerCase().includes(f)
}

/** A dial as the renderer's morphs topic sends it, by name. */
export interface TopicDial {
  label: string
  group: string
  value: number
  min: number
  max: number
  weight: number
  /** Its place in the list. */
  order: number
  path?: string
  region?: string
  kind?: string
  helper?: boolean
  rest?: number
  reach?: MorphReach
  inert?: boolean
  items?: string[]
}
export type TopicDials = Record<string, TopicDial>

/** The topic's dials as the panel lists them, and the topic's `channels` they were last brought up to. */
export interface Dials {
  live: TopicDials
  count: number
  channels: MorphChannel[]
  byName: Map<string, MorphChannel>
}

// what a drag frame's patch moves; a patch of anything else is another list
const MOVING = new Set(['value', 'weight'])

function onlyMoved(was: Dials, now: TopicDials): boolean {
  let count = 0
  for (const name in now) {
    count++
    const a = was.live[name] as unknown as Record<string, unknown> | undefined
    const b = now[name] as unknown as Record<string, unknown>
    // a merge patch makes new objects of the dials it names alone
    if (a === b) continue
    if (!a) return false
    for (const k in b) if (!MOVING.has(k) && b[k] !== a[k]) return false
    for (const k in a) if (!(k in b)) return false
  }
  return count === was.count
}

/**
 * The dials of the topic's `channels` now, in the list's order. When they differ from `was` in
 * values and weights alone (a drag frame), `was` itself, its dials' values brought up to them, so what
 * is built from the list alone needn't be built again: ~3500 dials made, sorted and listed take ~3 ms.
 */
export function keepDials(was: Dials | null, now: TopicDials): Dials {
  if (was && onlyMoved(was, now)) {
    for (const name in now) if (now[name] !== was.live[name]) was.byName.get(name)!.value = now[name].value
    was.live = now
    return was
  }
  const list = Object.entries(now)
    .map(([name, c]) => ({ name, ...c }))
    .sort((a, b) => a.order - b.order)
  const channels: MorphChannel[] = list.map((c) => ({ name: c.name, label: c.label, group: c.group, value: c.value, min: c.min, max: c.max, path: c.path, region: c.region, kind: c.kind, hidden: c.helper, rest: c.rest, reach: c.reach, inert: c.inert, items: c.items }))
  return { live: now, count: list.length, channels, byName: new Map(channels.map((c) => [c.name, c])) }
}

/**
 * The names of the dials that stand off their default (changed): `was` itself while they are the same
 * ones, so what follows them (the tabs' marks, Changed, a folded pack's dials) isn't worked out again on
 * every frame of a drag.
 */
export function changedSet(was: ReadonlySet<string>, channels: readonly MorphChannel[], weightOf: (name: string) => number): ReadonlySet<string> {
  const now = new Set<string>()
  for (const ch of channels) if (changed(ch, weightOf)) now.add(ch.name)
  if (now.size === was.size && [...now].every((n) => was.has(n))) return was
  return now
}
