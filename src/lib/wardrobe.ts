// What a figure has on, as the Wardrobe tab lists it, and what stays with the body, as the Material
// tab edits it. The Wardrobe's rows are wornShelves' entries: one worn item, or the pieces worn from
// one library file (a hair's cap, base and curls). Hair, clothing and worn props are the Wardrobe's;
// anatomy, brows and lashes (the body shelf) are part of the figure, so their surfaces are the
// Material tab's with the figure's own. A row's surfaces are its pieces' groups of the figure's
// surfaces (wornSurfaces.surfaceGroups).

import { wornShelf, type SurfaceGroup, type WornEntry, type WornShelf } from './wornSurfaces'
import type { MaterialItem, WornItemInfo } from './native/materials'

/** A worn item that is part of the body (anatomy, brows, lashes): its surfaces are the Material tab's. */
export const isBodyItem = (w: Pick<WornItemInfo, 'kind' | 'label'> | undefined | null) => !!w && wornShelf(w) === 'body'

/** The surface groups that are the figure's body: its own, then its anatomy's, brows' and lashes'. */
export function bodyGroups(groups: SurfaceGroup[], worn: Record<string, WornItemInfo>): SurfaceGroup[] {
  return groups.filter((g) => g.key === 'own' || isBodyItem(worn[g.key]))
}

/** The group of the worn item a surface is on, when that is the Wardrobe's; null for the body's. */
export function wornGroupOf(groups: SurfaceGroup[], worn: Record<string, WornItemInfo>, surface: string | null | undefined): SurfaceGroup | null {
  if (!surface) return null
  return groups.find((g) => g.key !== 'own' && g.ids.includes(surface) && !!worn[g.key] && !isBodyItem(worn[g.key])) ?? null
}

/** The row a worn piece ("i:3") is in, under any heading. */
export function entryOf(shelves: WornShelf[], piece: string | null | undefined): WornEntry | null {
  if (!piece) return null
  for (const shelf of shelves) for (const e of shelf.entries) if (e.pieces.some((p) => p.id === piece)) return e
  return null
}

/** A row's surfaces: each piece's in the order they went on, each piece's by name. */
export function entrySurfaces(groups: SurfaceGroup[], entry: Pick<WornEntry, 'pieces'> | null | undefined): string[] {
  return (entry?.pieces ?? []).flatMap((p) => groups.find((g) => g.key === p.id)?.ids ?? [])
}

/** Something on a row was changed: one of its surfaces, or a colour preset on a piece. */
export function entryEdited(items: Record<string, MaterialItem>, surfaces: string[], entry: Pick<WornEntry, 'pieces'>): boolean {
  return entry.pieces.some((p) => typeof p.item.color === 'string') || surfaces.some((id) => !!items[id]?.edited.length)
}

/** The rows the Wardrobe tab counts: what is put on (hair, clothing, props), not the body's. */
export function wardrobeCount(shelves: WornShelf[]): number {
  return shelves.reduce((n, s) => (s.key === 'body' ? n : n + s.entries.length), 0)
}
