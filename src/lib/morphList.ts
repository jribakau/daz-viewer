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
      if (/^expressions/i.test(what)) return { tab: 'expression', section: productName(parts[3] ?? 'Expressions') }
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

export type MorphRow = { kind: 'group'; group: string; count: number } | { kind: 'morph'; ch: MorphChannel }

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

/** Whether a dial is changed: dialled, or applied through what drives it. */
function changed(ch: MorphChannel, weightOf: (name: string) => number): boolean {
  return ch.value !== 0 || weightOf(ch.name) !== 0
}

export interface MorphSectionCount {
  section: string
  count: number
  changed: number
}

export interface MorphTabCount {
  tab: MorphTab
  count: number
  changed: number
  sections: MorphSectionCount[]
}

/** The tabs that have dials, with their sections in order and how many of each are changed. */
export function morphTabs(channels: readonly MorphChannel[], weightOf: (name: string) => number): MorphTabCount[] {
  const tabs = new Map<MorphTab, Map<string, MorphSectionCount>>()
  for (const ch of channels) {
    if (ch.hidden) continue
    const { tab, section } = placeOf(ch)
    let sections = tabs.get(tab)
    if (!sections) tabs.set(tab, (sections = new Map()))
    let s = sections.get(section)
    if (!s) sections.set(section, (s = { section, count: 0, changed: 0 }))
    s.count++
    if (changed(ch, weightOf)) s.changed++
  }
  return MORPH_TABS.filter((t) => tabs.has(t.id)).map(({ id }) => {
    const sections = [...tabs.get(id)!.values()].sort((a, b) => compareSections(id, a.section, b.section))
    return { tab: id, count: sections.reduce((n, s) => n + s.count, 0), changed: sections.reduce((n, s) => n + s.changed, 0), sections }
  })
}

/**
 * The channels to list, not hidden: a tab's (or one section's), or across every tab when a search,
 * Changed or Favourites asks, with the tab in each heading. Sections in their order and dials A to Z,
 * so that a slider doesn't move as it is dragged; the recent view is one group in the order they were
 * changed.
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
  const groups = new Map<string, { tab: MorphTab; section: string; list: MorphChannel[] }>()
  for (const ch of channels) {
    if (ch.hidden) continue
    if (starred && !starred.has(ch.name)) continue
    if (!keep(ch, weightOf, opts.onlyActive, f)) continue
    const { tab, section } = placeOf(ch)
    if (!acrossTabs && (tab !== opts.tab || (opts.section && section !== opts.section))) continue
    const key = `${tab}/${section}`
    let g = groups.get(key)
    if (!g) groups.set(key, (g = { tab, section, list: [] }))
    g.list.push(ch)
  }
  const ordered = [...groups.values()].sort((a, b) => (TAB_ORDER.get(a.tab) ?? 0) - (TAB_ORDER.get(b.tab) ?? 0) || compareSections(a.tab, a.section, b.section))
  const rows: MorphRow[] = []
  for (const g of ordered) {
    const tabLabel = MORPH_TABS.find((t) => t.id === g.tab)?.label ?? g.tab
    rows.push({ kind: 'group', group: acrossTabs ? `${tabLabel} · ${g.section}` : g.section, count: g.list.length })
    g.list.sort((a, b) => a.label.localeCompare(b.label))
    for (const ch of g.list) rows.push({ kind: 'morph', ch })
  }
  return rows
}

function keep(ch: MorphChannel, weightOf: (name: string) => number, onlyActive: boolean, f: string): boolean {
  if (onlyActive && !changed(ch, weightOf)) return false
  return !f || ch.label.toLowerCase().includes(f) || ch.name.toLowerCase().includes(f)
}
