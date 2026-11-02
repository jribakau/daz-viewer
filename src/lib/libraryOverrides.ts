// What the user changed about where library items go: a file moved to another tab, a color
// attached to another piece or to the whole set, a file or product hidden, a product kept as a
// favourite. Kept in assets/.installer/library-overrides.json (lib.rs `library_overrides`), user
// data that survives a rescan and a cache wipe. Files are keyed by their library path, products
// by their key (`pkg:<id>`, `meta:<product>`, `path:<folders>`), both lowercase.

import type { AssetKind } from './libraryKinds'

export interface FileOverride {
  /** The tab it goes on instead; it becomes a card of its own, even when it was a color. */
  tab?: AssetKind
  /** The chip within `tab`. */
  sub?: string
  /** A color that goes on the piece holding this file (a library path), or '' for the whole set. */
  attachTo?: string
  hidden?: boolean
  /** The product a hidden file was hidden from, so its page can offer it back. */
  product?: string
  /** When it was set, ms since 1970. */
  at: number
}

export interface ProductOverride {
  hidden?: boolean
  favorite?: boolean
  at: number
}

export interface LibraryOverrides {
  version: 1
  files: Record<string, FileOverride>
  products: Record<string, ProductOverride>
}

export const emptyOverrides = (): LibraryOverrides => ({ version: 1, files: {}, products: {} })

const fileKey = (rel: string) => rel.replace(/\\/g, '/').replace(/^\/+/, '').toLowerCase()

/** The override of a file, if any. */
export function fileOverride(o: LibraryOverrides | null | undefined, rel: string): FileOverride | undefined {
  return o?.files[fileKey(rel)]
}

/** Library paths of the files hidden from product `key`. */
export function hiddenFiles(o: LibraryOverrides | null | undefined, key: string): string[] {
  const k = key.toLowerCase()
  return Object.entries(o?.files ?? {}).filter(([, f]) => f.hidden && f.product === k).map(([rel]) => rel)
}

export function productOverride(o: LibraryOverrides | null | undefined, key: string): ProductOverride | undefined {
  return o?.products[key.toLowerCase()]
}

/** Drops what an override no longer says; an override that says nothing is removed. */
function prune<T extends { at: number }>(entry: T): T | undefined {
  const kept = Object.fromEntries(Object.entries(entry as Record<string, unknown>).filter(([k, v]) => k === 'at' || (v !== undefined && v !== false))) as T
  // `at`, and the product a file was hidden from, say nothing on their own
  const says = Object.keys(kept).filter((k) => k !== 'at' && k !== 'product')
  return says.length ? kept : undefined
}

/**
 * `o` with `patch` applied to every file in `rels`. A field set to `undefined` clears it, so
 * `{ tab: undefined, sub: undefined }` undoes a move. Returns a new object.
 */
export function withFiles(o: LibraryOverrides, rels: string[], patch: Partial<Omit<FileOverride, 'at'>>, at = Date.now()): LibraryOverrides {
  const files = { ...o.files }
  for (const rel of rels) {
    const key = fileKey(rel)
    const next = prune({ ...files[key], ...patch, product: patch.product?.toLowerCase() ?? files[key]?.product, at })
    if (next) files[key] = next
    else delete files[key]
  }
  return { ...o, files }
}

export function withProduct(o: LibraryOverrides, key: string, patch: Partial<Omit<ProductOverride, 'at'>>, at = Date.now()): LibraryOverrides {
  const products = { ...o.products }
  const k = key.toLowerCase()
  const next = prune({ ...products[k], ...patch, at })
  if (next) products[k] = next
  else delete products[k]
  return { ...o, products }
}

/** Whether `value` was saved by a newer app (a later version): this one must not save over it. */
export function newerOverrides(value: unknown): boolean {
  const version = (value as { version?: unknown } | null)?.version
  return typeof version === 'number' && version > 1
}

/** A saved file read back: anything that isn't this shape is treated as no overrides. */
export function parseOverrides(value: unknown): LibraryOverrides {
  const v = value as Partial<LibraryOverrides> | null
  if (!v || v.version !== 1 || typeof v.files !== 'object' || typeof v.products !== 'object') return emptyOverrides()
  return { version: 1, files: v.files ?? {}, products: v.products ?? {} }
}
