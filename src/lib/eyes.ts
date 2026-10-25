// The Material tab's Eyes section: which eye presets in the library suit the figure, which of its
// surfaces an iris or sclera colour goes to, and what the eyes on it now are called. Pure, so the
// tests can run it without the renderer or the library store.

import { suits, type Fit } from './libraryFigures'
import { pickFile, type Item, type Product, type RelHit } from './libraryProducts'
import { matchesTerms } from './libraryText'
import type { EyesState, MaterialItem } from './native/materials'

export interface EyeTile {
  key: string
  name: string
  /** The file `material.eyes` gets: the one of the item's files that suits the figure. */
  rel: string
  thumb: string | null
  product: string
  /** Lowercase text a search looks in: the preset's and its product's names. */
  haystack: string
  /** It names the figures it is for (and suits this one); unmarked presets name none. */
  marked: boolean
}

export interface EyeGroup {
  /** The product's key: two products can share a name. */
  key: string
  product: string
  tiles: EyeTile[]
}

/** A library item that is a set of eyes: what goes through `chooseEyes` rather than a plain load. */
export const isEyesItem = (item: Pick<Item, 'kind' | 'sub'> | undefined | null) => item?.kind === 'skin' && item.sub === 'Eyes'
const byName = (a: { name: string }, b: { name: string }) => a.name.localeCompare(b.name)

export interface PresetGroups {
  fitting: EyeGroup[]
  unmarked: EyeGroup[]
}

/**
 * The library's eye presets by product. `fitting` are the ones made for this figure; `unmarked`
 * name no figure (a DAZ library file without metadata), so they may be for another generation.
 * Presets made for other figures are left out.
 */
export const eyePresets = (products: Product[], fit: Fit | null, hidden?: (p: Product) => boolean) => presetGroups(products, fit, hidden, isEyesItem)

/** The same for any kind of material preset a figure takes: the library items `match` picks. */
export function presetGroups(
  products: Product[],
  fit: Fit | null,
  hidden: ((p: Product) => boolean) | undefined,
  match: (item: Item) => boolean,
): PresetGroups {
  const fitting: EyeGroup[] = []
  const unmarked: EyeGroup[] = []
  for (const product of products) {
    if (hidden?.(product)) continue
    const marked: EyeTile[] = []
    const neutral: EyeTile[] = []
    for (const item of product.items) {
      if (!match(item)) continue
      const named = item.fits.length > 0
      if (named && !suits(item.fits, fit)) continue
      const file = pickFile(item.files, fit)
      if (!file) continue
      const tile: EyeTile = {
        key: item.key,
        name: item.name,
        rel: file.file,
        thumb: item.thumb,
        product: product.name,
        haystack: `${item.name} ${product.name}`.toLowerCase(),
        marked: named,
      }
      ;(named ? marked : neutral).push(tile)
    }
    if (marked.length) fitting.push({ key: product.key, product: product.name, tiles: marked.sort(byName) })
    if (neutral.length) unmarked.push({ key: product.key, product: product.name, tiles: neutral.sort(byName) })
  }
  const byProduct = (a: EyeGroup, b: EyeGroup) => a.product.localeCompare(b.product)
  return { fitting: fitting.sort(byProduct), unmarked: unmarked.sort(byProduct) }
}

/** The tiles every search term is in; groups left empty go. */
export function filterEyes(groups: EyeGroup[], terms: string[]): EyeGroup[] {
  if (!terms.length) return groups
  return groups.map((g) => ({ ...g, tiles: g.tiles.filter((t) => matchesTerms(t.haystack, terms)) })).filter((g) => g.tiles.length)
}

export const countTiles = (groups: EyeGroup[]) => groups.reduce((n, g) => n + g.tiles.length, 0)

export interface EyeTargets {
  /** The surfaces an iris colour goes to: both eyes, whichever surface is picked in the list. */
  iris: string[]
  sclera: string[]
  /** Some iris surface cooks a texture: its colour applies on release. */
  irisBaked: boolean
  /** The same for the sclera (Genesis 9, where iris and white are one texture). */
  scleraBaked: boolean
  /** The iris and the white are one surface (Genesis 9's Eye Left and Eye Right). */
  shared: boolean
}

/** Where the Eyes section's colours go, from the flags the renderer puts on each eye surface. */
export function eyeTargets(items: Record<string, MaterialItem>): EyeTargets {
  const entries = Object.entries(items)
    .filter(([, m]) => m.eye)
    .sort(([, a], [, b]) => a.name.localeCompare(b.name))
  const iris = entries.filter(([, m]) => m.eye!.iris)
  const sclera = entries.filter(([, m]) => m.eye!.sclera)
  return {
    iris: iris.map(([id]) => id),
    sclera: sclera.map(([id]) => id),
    irisBaked: iris.some(([, m]) => m.eye!.baked),
    scleraBaked: sclera.some(([, m]) => m.eye!.baked),
    shared: iris.some(([, m]) => m.eye!.sclera),
  }
}

/** A library path as a key: forward slashes, lowercase. */
export const relKey = (rel: string) => rel.replace(/\\/g, '/').toLowerCase()

/** "Addy Florence Eyes Blue" from its library path. */
export const fileTitle = (rel: string) => rel.replace(/\\/g, '/').split('/').pop()!.replace(/\.duf$/i, '')

export interface CurrentEyes {
  /** The character's own (eyes, skin, makeup): no preset chosen since it loaded. */
  own: boolean
  name: string
  thumb: string | null
  /** The library product they came from, when the library has it. */
  product: string | null
  /** The preset they came from, or null for the character's own. */
  rel: string | null
}

/**
 * The eyes on the figure, as the Eyes section names them. A chosen preset, else a preset that set
 * the eyes along with other surfaces, else the character's own, pictured by the first of its
 * add-on presets the library knows as eyes.
 */
export function currentEyes(eyes: EyesState | undefined | null, byRel: (key: string) => RelHit | undefined): CurrentEyes {
  const thumbOf = (hit: RelHit | undefined) => hit?.variant?.thumb ?? hit?.item?.thumb ?? null
  const rel = eyes?.rel ?? eyes?.preset ?? null
  if (rel) {
    const hit = byRel(relKey(rel))
    return { own: false, name: hit?.variant?.name ?? hit?.item?.name ?? fileTitle(rel), thumb: thumbOf(hit), product: hit?.product.name ?? null, rel }
  }
  const own = (eyes?.own ?? []).map((r) => byRel(relKey(r))).find((hit) => hit?.item && isEyesItem(hit.item))
  return { own: true, name: "Character's own", thumb: thumbOf(own), product: own?.product.name ?? null, rel: null }
}
