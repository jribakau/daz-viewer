// The garments a figure wears, for the Clothes tab and the Material tab: every worn item that is not
// a hair (hairs have sections of their own) and not anatomy, so clothing and worn props (jewellery,
// a bag). A garment's surfaces are its group of the figure's surfaces (wornSurfaces.surfaceGroups):
// those on its meshes, a surface two items list going with the first.

import { isHair, type SurfaceGroup } from './wornSurfaces'
import type { MaterialItem, WornItemInfo } from './native/materials'

export interface Garment {
  /** The worn item's id ("i:3"). */
  key: string
  label: string
  /** Clothing, Prop... */
  kind: string
  rel: string
  visible: boolean
}

/** A worn item the Clothes tab is for: not a hair, not anatomy. */
export const isGarment = (w: Pick<WornItemInfo, 'kind'> | undefined | null) => !!w && !isHair(w) && w.kind?.toLowerCase() !== 'anatomy'

/** The garments of a figure's wardrobe ("wardrobe/<prop>".items), by label. */
export function garments(worn: Record<string, WornItemInfo> | undefined | null): Garment[] {
  return Object.entries(worn ?? {})
    .filter(([, w]) => isGarment(w))
    .map(([key, w]) => ({ key, label: w.label || w.rel || key, kind: w.kind || 'Clothing', rel: w.rel ?? '', visible: w.visible !== false }))
    .sort((a, b) => a.label.localeCompare(b.label) || a.key.localeCompare(b.key))
}

/** The garment a surface is on, as its group; null for the figure's own surfaces, a hair's or anatomy's. */
export function garmentOfSurface(groups: SurfaceGroup[], worn: Record<string, WornItemInfo>, surface: string | null | undefined): SurfaceGroup | null {
  if (!surface) return null
  return groups.find((g) => g.key !== 'own' && g.ids.includes(surface) && isGarment(worn[g.key])) ?? null
}

/** A garment's surfaces, by name; none when it has none of its own. */
export function garmentSurfaces(groups: SurfaceGroup[], key: string | null | undefined): string[] {
  return (key && groups.find((g) => g.key === key)?.ids) || []
}

/** Something on a garment was changed: one of its surfaces, or its colour preset. */
export function garmentEdited(items: Record<string, MaterialItem>, surfaces: string[], worn: Pick<WornItemInfo, 'color'> | undefined): boolean {
  return typeof worn?.color === 'string' || surfaces.some((id) => !!items[id]?.edited.length)
}
