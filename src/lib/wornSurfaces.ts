// A figure's surfaces by the worn item they belong to, for the Material tab: the surface list grouped
// as Character, Hair, each garment; which worn item is a hair, and what its tint goes to; and a worn
// piece's colour presets from the library. An item's surfaces are those on its meshes (the wardrobe
// and the materials topics list the same scene meshes).

import { fileTitle, relKey, type EyeTile } from './eyes'
import { variantFile, type RelHit, type Variant } from './libraryProducts'
import type { MaterialItem, WornItemInfo } from './native/materials'

// Where the file's own weights sit on the Keep shape slider, when it can go looser than them, and the
// strength at its right end. The tether goes as (s / (1 - s))^4, so a dress's hem answers between about
// 1 and 0.4 (16 to 0.5 cm on the Kai Dress), and below 0.3 nothing moves any more.
const KEEP_FILE = 0.25
const KEEP_TIGHTEST = 0.3

/** A strand hair's Volume until it is moved: the renderer's dson::kStrandVolume. */
export const STRAND_VOLUME = 0.5

/** What an item's dForce switch is called and says it does: hair falls, it isn't cloth. */
export function clothSwitch(item: { kind?: string; cloth?: { native: boolean; strands?: boolean } }): { label: string; title: string } {
  const native = item.cloth?.native ?? false
  if (item.cloth?.strands || isHair(item))
    return {
      label: 'Gravity',
      title: native ? 'Let this hair fall under gravity; off keeps it as its file styles it' : "Let this hair fall under gravity, at DAZ Studio's default dForce settings; off keeps it as it conforms",
    }
  return {
    label: 'Cloth',
    title: native ? 'Simulate this item as cloth (its file brings the dForce settings); off holds it as it conforms' : "Simulate this item as cloth at DAZ Studio's default dForce settings, as Add dForce Modifier would",
  }
}

/** The Keep shape slider, 0 moves as cloth to 1 follows the body, for a dynamics strength. */
export function keepShape(cloth: { strength: number; loosest?: number }): number {
  const loosest = cloth.loosest ?? 1
  const file = loosest > 1 ? KEEP_FILE : 0
  const keep = cloth.strength > 1 ? (loosest > 1 ? file * (1 - (cloth.strength - 1) / (loosest - 1)) : 0) : file + ((1 - file) * (1 - cloth.strength)) / (1 - KEEP_TIGHTEST)
  return Math.min(1, Math.max(0, keep))
}

/** The dynamics strength that slider position asks for; exactly 1 at the file's place. */
export function clothStrength(keep: number, loosest = 1): number {
  const file = loosest > 1 ? KEEP_FILE : 0
  return keep < file ? 1 + (1 - keep / file) * (loosest - 1) : 1 - ((keep - file) / (1 - file)) * (1 - KEEP_TIGHTEST)
}

/** The ids of the surfaces on a worn item's meshes. */
export function itemSurfaces(items: Record<string, MaterialItem>, worn: Pick<WornItemInfo, 'meshes'>): string[] {
  const meshes = new Set(worn.meshes ?? [])
  return Object.entries(items)
    .filter(([, m]) => m.meshes.some((x) => meshes.has(x)))
    .map(([id]) => id)
}

export interface SurfaceGroup {
  /** 'own' for the figure's own surfaces, else the worn item's id ("i:3"). */
  key: string
  label: string
  /** The worn item's kind (Hair, Clothing...); null for the figure's own. */
  kind: string | null
  /** Its surfaces, by name. */
  ids: string[]
}

/**
 * The surfaces grouped by what they belong to: the figure's own first (`ownLabel`), then each worn
 * item by label. A surface two items list goes with the first; an item without surfaces is left out.
 */
export function surfaceGroups(items: Record<string, MaterialItem>, worn: Record<string, WornItemInfo>, ownLabel: string): SurfaceGroup[] {
  const byName = (a: string, b: string) => (items[a]?.name ?? '').localeCompare(items[b]?.name ?? '')
  const claimed = new Set<string>()
  const groups: SurfaceGroup[] = []
  for (const [key, w] of Object.entries(worn).sort(([, a], [, b]) => (a.label ?? '').localeCompare(b.label ?? ''))) {
    const ids = itemSurfaces(items, w).filter((id) => !claimed.has(id))
    if (!ids.length) continue
    ids.forEach((id) => claimed.add(id))
    groups.push({ key, label: w.label || w.rel || key, kind: w.kind ?? null, ids: ids.sort(byName) })
  }
  const own = Object.keys(items).filter((id) => !claimed.has(id))
  return own.length ? [{ key: 'own', label: ownLabel, kind: null, ids: own.sort(byName) }, ...groups] : groups
}

export const isHair = (w: Pick<WornItemInfo, 'kind'> | undefined | null) => w?.kind?.toLowerCase() === 'hair'

/** Worn pieces coloured as one: a hair worn from one file as several (a cap, a base, its curls). */
export interface WornSet {
  /** The first piece's id: a key for the section. */
  key: string
  items: string[]
  /** The piece's label, or for several the file's title. */
  label: string
  /** Their surfaces. */
  ids: string[]
}

/**
 * The worn hairs, the pieces worn from one library file together, in the order of `groups`
 * (surfaceGroups). Pieces that came with the figure's own file (no `rel`) stay apart.
 */
export function hairSets(groups: SurfaceGroup[], worn: Record<string, WornItemInfo>): WornSet[] {
  const sets: (WornSet & { rel: string })[] = []
  for (const g of groups) {
    const w = worn[g.key]
    if (!isHair(w)) continue
    const rel = w.rel ? relKey(w.rel) : ''
    const set = rel ? sets.find((s) => s.rel === rel) : undefined
    if (set) {
      set.items.push(g.key)
      set.ids.push(...g.ids)
      set.label = fileTitle(w.rel!)
    } else sets.push({ key: g.key, items: [g.key], label: g.label, ids: [...g.ids], rel })
  }
  return sets.map(({ rel: _, ...s }) => s)
}

export interface WornPiece {
  /** "i:3" */
  id: string
  item: WornItemInfo
}

/** A row of the Wardrobe list: one worn item, or the pieces worn from one library file. */
export interface WornEntry {
  /** The first piece's id. */
  key: string
  /** The piece's label, or for several the file's title, as hairSets names them. */
  label: string
  /** In the order they went on. */
  pieces: WornPiece[]
}

/** A heading of the Wardrobe list. */
export interface WornShelf {
  key: 'hair' | 'clothing' | 'props' | 'body'
  title: string
  entries: WornEntry[]
}

const SHELVES: Pick<WornShelf, 'key' | 'title'>[] = [
  { key: 'hair', title: 'Hair' },
  { key: 'clothing', title: 'Clothing' },
  { key: 'props', title: 'Props' },
  { key: 'body', title: 'Body' },
]

// the renderer calls brows and lashes hair, which is what shades them right; in a list they are part
// of the face, not what the figure's hair is. "Brown" is neither.
const BROW_OR_LASH = /(^|[^a-z])(eye)?(brow|lash)(s|es)?($|[^a-z])/i

/** The heading a worn item goes under: brows, lashes and anatomy are the body's. */
export function wornShelf(w: Pick<WornItemInfo, 'kind' | 'label'>): WornShelf['key'] {
  const kind = w.kind?.toLowerCase()
  if (kind === 'anatomy' || BROW_OR_LASH.test(w.label ?? '')) return 'body'
  if (kind === 'hair') return 'hair'
  return kind === 'prop' ? 'props' : 'clothing'
}

const idNumber = (id: string) => Number(id.slice(id.indexOf(':') + 1))

/**
 * The Wardrobe list: under each heading, in the order they went on, the items worn, the pieces of one
 * library file together however far apart their ids sort (the topic's keys come as text, "i:10" before
 * "i:2"). A set goes under its first piece's heading. Items from the figure's own file (no `rel`) stay apart.
 */
export function wornShelves(worn: Record<string, WornItemInfo> | undefined | null): WornShelf[] {
  const entries: (WornEntry & { rel: string })[] = []
  for (const [id, item] of Object.entries(worn ?? {}).sort(([a], [b]) => idNumber(a) - idNumber(b))) {
    const rel = item.rel ? relKey(item.rel) : ''
    const entry = rel ? entries.find((e) => e.rel === rel) : undefined
    if (entry) {
      entry.pieces.push({ id, item })
      entry.label = fileTitle(item.rel!)
    } else entries.push({ key: id, label: item.label || item.rel || id, pieces: [{ id, item }], rel })
  }
  return SHELVES.map((shelf) => ({
    ...shelf,
    entries: entries.filter((e) => wornShelf(e.pieces[0].item) === shelf.key).map(({ rel: _, ...e }) => e),
  })).filter((shelf) => shelf.entries.length)
}

/** What a row's switches show for all its pieces: the pieces shown, kept full, able to simulate, simulating, and of those the strand hairs. */
export function wornEntryState(entry: Pick<WornEntry, 'pieces'>) {
  const able = entry.pieces.filter((p) => p.item.cloth?.able)
  const draped = able.filter((p) => p.item.cloth?.on)
  return {
    shown: entry.pieces.filter((p) => p.item.visible),
    kept: entry.pieces.filter((p) => p.item.keepFull),
    able,
    draped,
    strands: draped.filter((p) => p.item.visible && p.item.cloth?.strands),
    reduced: entry.pieces.find((p) => p.item.reduced)?.item.reduced ?? '',
  }
}

/** What a hair's tint goes to: its hair surfaces (not a scalp cap), or all of them when none reads as hair. */
export function tintTargets(items: Record<string, MaterialItem>, ids: string[]): string[] {
  const hair = ids.filter((id) => items[id]?.kind === 'hair')
  return hair.length ? hair : ids
}

/** How many material presets a wear offers the renderer to choose an Iray one from: a product's colours rarely number more. */
export const IRAY_CANDIDATES = 40

/**
 * The material presets a library item could take as it goes on, for the renderer to choose the
 * installed Iray one that keeps a 3Delight-era item's look (fv::dson::chooseIrayPreset): every file of
 * its colours and its product's, whatever renderer the path names (most Iray presets' paths name
 * none), its own first, at most `max`. The renderer reads each and takes none unless one fits.
 */
export function irayCandidates(item: { variants: Variant[] } | undefined, product: { colors: Variant[] } | undefined, max = IRAY_CANDIDATES): string[] {
  const seen = new Set<string>()
  const out: string[] = []
  for (const v of [...(item?.variants ?? []), ...(product?.colors ?? [])])
    for (const f of v.files) {
      if (out.length >= max) return out
      if (seen.has(relKey(f.file))) continue
      seen.add(relKey(f.file))
      out.push(f.file)
    }
  return out
}

/**
 * A worn piece's colour presets: its own colours, then its product's colours for the whole set, each
 * as the file that suits the piece as it is worn. `hit` is the library's entry for the worn file.
 */
export function colorChoices(hit: RelHit | undefined, wornRel: string): EyeTile[] {
  if (!hit?.item) return []
  const fits = hit.item.files.find((f) => relKey(f.file) === relKey(wornRel))?.fits ?? []
  const seen = new Set<string>()
  const out: EyeTile[] = []
  const add = (v: Variant) => {
    const file = variantFile(v, fits)
    if (!file || seen.has(relKey(file.file))) return
    seen.add(relKey(file.file))
    out.push({ key: v.key, name: v.name, rel: file.file, thumb: v.thumb, product: hit.product.name, haystack: `${v.name} ${hit.product.name}`.toLowerCase(), marked: true })
  }
  hit.item.variants.forEach(add)
  hit.product.colors.forEach(add)
  return out
}
