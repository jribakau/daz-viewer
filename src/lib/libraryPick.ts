// What a click or a key in the Library window does, decided apart from the window so it can be
// tested: a click on a worn piece opens its colors instead of taking it off, a second click on a
// piece still loading does nothing, and Escape steps back one level at a time.

import type { Item } from './libraryProducts'

export type PickAction =
  /** Open the piece's colors (it is worn, or has colors to choose from). */
  | 'tray'
  /** Already worn and nothing to choose: say so. */
  | 'worn'
  /** Load it (and close the window, which covers the viewport). */
  | 'wear'
  /** A load of it is in flight. */
  | 'ignore'

/**
 * `shift` adds the item to the scene as a prop of its own, which never counts as wearing. A worn
 * piece is not taken off by a click: that is what the card's Take off is for.
 */
export function pickAction(item: Pick<Item, 'key' | 'files' | 'variants'>, worn: ReadonlySet<string>, busy: ReadonlySet<string>, shift = false): PickAction {
  if (busy.has(item.key)) return 'ignore'
  if (!shift && item.files.some((f) => worn.has(f.file.toLowerCase()))) return item.variants.length ? 'tray' : 'worn'
  return item.variants.length && !shift ? 'tray' : 'wear'
}

export interface EscapeState {
  /** A `<details>` menu or the right-click menu is open: it closes itself. */
  menuOpen: boolean
  /** A piece's color tray is open. */
  trayOpen: boolean
  /** The search box has the focus, and whether it holds text. */
  searchFocused: boolean
  searchText: boolean
  productOpen: boolean
}

export type EscapeTarget = 'menu' | 'tray' | 'search' | 'product' | 'close'

/** The one thing Escape undoes, innermost first. */
export function escapeTarget(s: EscapeState): EscapeTarget {
  if (s.menuOpen) return 'menu'
  if (s.trayOpen) return 'tray'
  if (s.searchFocused && s.searchText) return 'search'
  if (s.productOpen) return 'product'
  return 'close'
}

/** The key a view's scroll position is kept under: every list the window can show is its own. */
export function viewKey(parts: { area: string; scope: string; kind: string; sub: string; product: string; filter: string }): string {
  return [parts.area, parts.scope, parts.kind, parts.sub, parts.product, parts.filter.trim().toLowerCase()].join('|')
}
