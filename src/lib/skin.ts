// The Material tab's Skin section: which skin and makeup presets in the library suit the figure,
// which of its surfaces a skin tone and a makeup colour go to, and what the skin and makeup on it
// now are called. Pure, so the tests can run it without the renderer or the library store.

import { fileTitle, presetGroups, relKey, type CurrentEyes } from './eyes'
import type { Fit } from './libraryFigures'
import type { Item, Product, RelHit } from './libraryProducts'
import type { MaterialItem, SkinState } from './native/materials'

/** A library item that is a character's skin: what goes through `chooseSkin` rather than a plain load. */
export const isSkinItem = (item: Pick<Item, 'kind' | 'sub'> | undefined | null) => item?.kind === 'skin' && item.sub === 'Skin'
/** One that is makeup or a lipstick: `chooseMakeup`. */
export const isMakeupItem = (item: Pick<Item, 'kind' | 'sub'> | undefined | null) => item?.kind === 'skin' && (item.sub === 'Makeup' || item.sub === 'Lips')

/** One that is a tattoo: `addTattoo`, to lie on the list of those on the skin. */
export const isTattooItem = (item: Pick<Item, 'kind' | 'sub'> | undefined | null) => item?.kind === 'skin' && item.sub === 'Tattoos'

export const skinPresets = (products: Product[], fit: Fit | null, hidden?: (p: Product) => boolean) => presetGroups(products, fit, hidden, isSkinItem)
export const makeupPresets = (products: Product[], fit: Fit | null, hidden?: (p: Product) => boolean) => presetGroups(products, fit, hidden, isMakeupItem)

const byName = (items: Record<string, MaterialItem>) => (a: string, b: string) => (items[a]?.name ?? '').localeCompare(items[b]?.name ?? '')

/** The surfaces a skin tone goes to: the character's skin (face, body, limbs, ears, lips), not its nails, mouth or lashes. */
export function toneTargets(items: Record<string, MaterialItem>, skin: Pick<SkinState, 'surfaces'> | undefined | null): string[] {
  return (skin?.surfaces ?? []).filter((id) => items[id]?.kind === 'skin').sort(byName(items))
}

/** The character's surfaces with a makeup layer, by name. */
export function makeupTargets(items: Record<string, MaterialItem>, skin: Pick<SkinState, 'surfaces'> | undefined | null): string[] {
  return (skin?.surfaces ?? []).filter((id) => items[id]?.makeup).sort(byName(items))
}

/** "Lips", "Head" → "Face": what a makeup surface's colour is called in the Skin section. */
export function makeupLabel(name: string): string {
  if (/lip/i.test(name)) return 'Lips'
  if (/head|face/i.test(name)) return 'Face'
  return name
}

/**
 * A choice (a skin preset, makeup) as the Skin section names it: the one chosen, else a preset that
 * set it along with other surfaces, else the character's own.
 */
export function currentChoice(rel: string | null | undefined, preset: string | null | undefined, byRel: (key: string) => RelHit | undefined, ownName: string): CurrentEyes {
  const on = rel ?? preset ?? null
  if (!on) return { own: true, name: ownName, thumb: null, product: null, rel: null }
  const hit = byRel(relKey(on))
  return {
    own: false,
    name: hit?.variant?.name ?? hit?.item?.name ?? fileTitle(on),
    thumb: hit?.variant?.thumb ?? hit?.item?.thumb ?? null,
    product: hit?.product.name ?? null,
    rel: on,
  }
}
