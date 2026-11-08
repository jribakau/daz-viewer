// One card per product. Pieces that are the same garment for two figures, or the same file rendered
// two ways, become one item; a color preset becomes a swatch of the piece it recolors, or of the
// product when it recolors the whole set. Returns new objects and never mutates its input.

import type { AssetPackage } from './ipc'
import { classify, displayName, isMaterialFolder, PIECE, TABS, type AssetKind, type FileInfo, type Source } from './libraryKinds'
import { fileFits, stripFigureTokens, suits, type Fit } from './libraryFigures'
import { fileOverride, type LibraryOverrides } from './libraryOverrides'

export interface LibraryFile extends FileInfo {
  source: 'installed' | 'daz' | 'sample'
  thumb: string | null
  pkg: AssetPackage | null
  /** When the file came to the disk (a DAZ library's), ms since 1970. */
  added?: number
  /** Set for a sample, which has no .duf to classify. */
  sampleKind?: AssetKind
  sampleSub?: string
}

export type Renderer = 'iray' | 'filament' | '3delight' | ''

export interface FileChoice {
  file: string
  fits: Fit[]
  renderer: Renderer
}

/**
 * How a color found its piece: the user said so, the item folder both refer to, the surfaces it
 * sets being the piece's, the compatibility base, or names and folders. `set` colors recolor the
 * whole product.
 */
export type Link = 'user' | 'folder' | 'surface' | 'base' | 'name' | 'set'

export interface Variant {
  key: string
  name: string
  label: string
  group: string
  thumb: string | null
  files: FileChoice[]
  addOn?: boolean
  /** How its files were linked, the surest first. */
  link: Link
}

export interface Item {
  key: string
  productKey: string
  name: string
  kind: AssetKind
  sub: string
  /** What decided its tab (libraryKinds.ts). */
  source: Source
  isUtility: boolean
  role: 'piece' | 'preset'
  thumb: string | null
  files: FileChoice[]
  variants: Variant[]
  fits: Fit[]
  haystack: string
}

export interface Product {
  key: string
  name: string
  vendor: string
  /** A piece thumbnail URL when the package has no product image. The package image stays on `pkg`. */
  image: string | null
  pkg: AssetPackage | null
  items: Item[]
  /** Colors that recolor the whole set, not one piece. Never cards of their own. */
  colors: Variant[]
  kinds: AssetKind[]
  subs: string[]
  fits: Fit[]
  /** A texture pack whose colors belong to another product. Hidden from the category grids. */
  addOnOf?: string
  /** When it came to the library, ms since 1970: an installed package's install, else its newest file's; 0 unknown. */
  added: number
  haystack: string
}

export interface RelHit {
  rel: string
  product: Product
  item?: Item
  variant?: Variant
}

export interface LibraryIndex {
  products: Product[]
  byRel: Map<string, RelHit>
}

export interface Found {
  product: Product
  /** The piece or preset a color belongs to; absent for a color of the whole set. */
  item?: Item
  variant?: Variant
  name: string
  thumb: string | null
}

const RANK: Record<Renderer, number> = { iray: 0, filament: 1, '3delight': 2, '': 3 }
const NOISE = new Set(['mat', 'mats', 'iray', 'mdl', '3delight', 'filament', 'material', 'materials', 'color', 'colors', 'colour', 'colours', 'dforce', 'for', 'and', 'the', 'a', 'an', 'of', 'with', 'set', 'preset', 'base', 'default', 'new', 'all', 'to'])
const RENDERER_FOLDER = new Set(['iray', '3delight', 'filament', 'mdl', 'nvidia iray', 'pbr', 'octane'])

const empty = (): LibraryIndex => ({ products: [], byRel: new Map() })

export function rendererOf(rel: string): Renderer {
  const parts = rel.toLowerCase().split('/')
  if (parts.some((p) => p.includes('iray') || p === 'mdl')) return 'iray'
  if (parts.some((p) => p.includes('filament'))) return 'filament'
  if (parts.some((p) => p.includes('3delight'))) return '3delight'
  return ''
}

/** The copy to wear: the loaded figure's generation when one is, and Iray ahead of Filament ahead of 3Delight. */
export function pickFile(files: FileChoice[], figure: Fit | null): FileChoice | undefined {
  const suited = files.filter((f) => suits(f.fits, figure))
  const pool = suited.length ? suited : files
  return [...pool].sort((a, b) => RANK[a.renderer] - RANK[b.renderer] || a.file.localeCompare(b.file))[0]
}

/** The swatch file whose figure matches the piece that is on, Iray first. */
export function variantFile(variant: Variant, wornFits: Fit[]): FileChoice | undefined {
  const ranked = [...variant.files].sort((a, b) => RANK[a.renderer] - RANK[b.renderer] || a.file.localeCompare(b.file))
  const exact = ranked.find((f) => f.fits.length && wornFits.some((w) => suits(f.fits, w)))
  return exact ?? ranked.find((f) => wornFits.some((w) => suits(f.fits, w))) ?? ranked[0]
}

interface Draft {
  file: LibraryFile
  kind: AssetKind
  sub: string
  source: Source
  utility: boolean
  foldable: boolean
  bases: string[]
  compat: string[]
  folders: string[]
  productName: string
  productKey: string
  choice: FileChoice
}

interface Piece {
  key: string
  productKey: string
  name: string
  kind: AssetKind
  sub: string
  source: Source
  utility: boolean
  role: 'piece' | 'preset'
  files: { draft: Draft; choice: FileChoice }[]
  bases: string[]
  /** Item folders its files load (libraryTargets.ts). */
  folders: Set<string>
  /** The material surfaces of the geometry its files load, lowercase. */
  surfaces: Set<string>
  tokens: string[]
}

/** The index of `files`, with what the user changed (`overrides`) applied: moves, attachments, hidden files. */
export function buildLibrary(files: LibraryFile[], overrides?: LibraryOverrides | null): LibraryIndex {
  if (!files.length) return empty()
  const seen = new Set<string>()
  const kept: LibraryFile[] = []
  for (const file of files) {
    const key = file.rel.toLowerCase()
    if (seen.has(key) || fileOverride(overrides, file.rel)?.hidden) continue
    seen.add(key)
    kept.push(file)
  }

  const drafts: Draft[] = kept.map((file) => {
    const choice = choiceOf(file)
    if (file.sampleKind) {
      return { file, choice, kind: file.sampleKind, sub: file.sampleSub ?? '', source: 'path', utility: false, foldable: false, bases: [], compat: [], folders: [], productName: '', productKey: `sample:${file.rel}` }
    }
    const c = classify(file)
    const moved = fileOverride(overrides, file.rel)?.tab
    if (moved) {
      // a file the user put on another tab is a card of its own there, even when it was a color
      Object.assign(c, { kind: moved, sub: fileOverride(overrides, file.rel)?.sub ?? '', isUtility: moved === 'utilities', foldable: false, source: 'user' })
    }
    return {
      file,
      choice,
      kind: c.kind,
      sub: c.sub,
      source: c.source,
      utility: c.isUtility,
      foldable: c.foldable,
      bases: c.bases,
      compat: c.compat,
      folders: c.folders,
      productName: c.product,
      productKey: keyFor(file, c.product),
    }
  })

  const pieces = new Map<string, Piece>()
  const colors: Draft[] = []
  for (const draft of drafts) {
    if (draft.foldable && !draft.utility) {
      colors.push(draft)
      continue
    }
    const name = displayName(draft.file.name)
    const merge = `${draft.kind}|${stripFigureTokens(name) || name.toLowerCase()}`
    const id = `${draft.productKey}|${merge}|${draft.utility ? 'u' : ''}`
    let piece = pieces.get(id)
    if (!piece) {
      piece = {
        key: id,
        productKey: draft.productKey,
        name,
        kind: draft.kind,
        sub: draft.sub,
        source: draft.source,
        utility: draft.utility,
        role: !draft.utility && (PIECE.has(draft.kind) || draft.kind === 'characters') ? 'piece' : 'preset',
        files: [],
        bases: [],
        folders: new Set(),
        surfaces: new Set(),
        tokens: sigTokens(name, new Set()),
      }
      pieces.set(id, piece)
    } else if (name.length < piece.name.length) piece.name = name
    if (!piece.sub && draft.sub) piece.sub = draft.sub
    piece.files.push({ draft, choice: draft.choice })
    for (const base of draft.bases) if (!piece.bases.includes(base)) piece.bases.push(base)
    for (const folder of draft.folders) piece.folders.add(folder)
    for (const surface of draft.file.dsf?.surfaces ?? []) piece.surfaces.add(surface)
  }
  for (const piece of pieces.values()) piece.files.sort((a, b) => RANK[a.choice.renderer] - RANK[b.choice.renderer] || a.choice.file.localeCompare(b.choice.file))

  const byName = new Map<string, Piece[]>()
  for (const piece of pieces.values()) {
    if (piece.utility || piece.role !== 'piece' || !PIECE.has(piece.kind)) continue
    const name = stripFigureTokens(piece.name)
    if (name.length < 3) continue
    const list = byName.get(name) ?? []
    list.push(piece)
    byName.set(name, list)
  }

  const byBase = new Map<string, Piece[]>()
  for (const piece of pieces.values()) {
    if (piece.utility || piece.role !== 'piece' || !PIECE.has(piece.kind)) continue
    for (const base of piece.bases) {
      const list = byBase.get(base) ?? []
      list.push(piece)
      byBase.set(base, list)
    }
  }

  const byFolder = new Map<string, Piece[]>()
  for (const piece of pieces.values()) {
    if (piece.utility || piece.role !== 'piece' || !PIECE.has(piece.kind)) continue
    for (const folder of piece.folders) {
      const list = byFolder.get(folder) ?? []
      list.push(piece)
      byFolder.set(folder, list)
    }
  }

  const byProduct = new Map<string, Piece[]>()
  for (const piece of pieces.values()) {
    const list = byProduct.get(piece.productKey) ?? []
    list.push(piece)
    byProduct.set(piece.productKey, list)
  }
  const sharedOf = new Map<string, Set<string>>()
  for (const [key, list] of byProduct) {
    const wear = list.filter((p) => p.role === 'piece' && !p.utility)
    sharedOf.set(key, sharedTokens(wear))
  }

  const pieceTokens = new Map<Piece, string[]>()
  for (const [key, list] of byProduct) {
    const drop = sharedOf.get(key) ?? new Set<string>()
    for (const piece of list) pieceTokens.set(piece, sigTokens(piece.name, drop))
  }

  const productTitle = new Map<string, string>()
  for (const draft of drafts) {
    const title = draft.productName || draft.file.meta?.product?.toLowerCase() || ''
    if (title && !productTitle.has(title)) productTitle.set(title, draft.productKey)
  }

  interface Linked {
    draft: Draft
    piece: Piece | null
    link: Link
  }
  const pieceOfRel = new Map<string, Piece>()
  for (const piece of pieces.values()) for (const f of piece.files) pieceOfRel.set(f.choice.file.toLowerCase(), piece)
  const linked: Linked[] = colors.map((draft) => {
    const attach = fileOverride(overrides, draft.file.rel)?.attachTo
    if (attach === '') return { draft, piece: null, link: 'user' }
    const chosen = attach ? pieceOfRel.get(attach.toLowerCase()) : undefined
    if (chosen) return { draft, piece: chosen, link: 'user' }
    const byItem = folderLink(draft, byFolder)
    if (byItem !== undefined) return { draft, piece: byItem, link: byItem ? 'folder' : 'set' }
    const bySurface = surfaceLink(draft, byProduct.get(draft.productKey) ?? [])
    if (bySurface !== undefined) return { draft, piece: bySurface, link: bySurface ? 'surface' : 'set' }
    const piece = linkColor(draft, byBase, byName, byProduct, sharedOf, pieceTokens, productTitle)
    const base = piece !== null && draft.compat.some((c) => piece.bases.includes(c))
    return { draft, piece, link: piece ? (base ? 'base' : 'name') : 'set' }
  })
  const linkOf = new Map<Draft, Link>(linked.map((l) => [l.draft, l.link]))

  const received = new Map<string, string[]>()
  for (const { draft, piece } of linked) {
    if (!piece || piece.productKey === draft.productKey) continue
    const list = received.get(draft.productKey) ?? []
    list.push(piece.productKey)
    received.set(draft.productKey, list)
  }

  const draftsOf = new Map<string, Draft[]>()
  const colorsOf = new Map<Piece, Draft[]>()
  const looseOf = new Map<string, Draft[]>()
  for (const draft of drafts) {
    const list = draftsOf.get(draft.productKey) ?? []
    list.push(draft)
    draftsOf.set(draft.productKey, list)
  }
  for (const { draft, piece } of linked) {
    if (piece) {
      const list = colorsOf.get(piece) ?? []
      list.push(draft)
      colorsOf.set(piece, list)
    } else {
      const list = looseOf.get(draft.productKey) ?? []
      list.push(draft)
      looseOf.set(draft.productKey, list)
    }
  }

  const products: Product[] = []
  const byRel = new Map<string, RelHit>()
  const keys = new Set<string>([...byProduct.keys(), ...draftsOf.keys()])
  for (const key of keys) {
    const own = draftsOf.get(key) ?? []
    const pieceList = byProduct.get(key) ?? []
    const items = pieceList.map((piece) => toItem(piece, (colorsOf.get(piece) ?? []).map((draft) => ({ draft })), linkOf))
    const loose = looseOf.get(key) ?? []
    const colorsForSet = groupVariants(`${key}|set`, loose, null, linkOf)
    const pkg = own.find((d) => d.file.pkg)?.file.pkg ?? null
    const name = productName(own, pkg)
    // the store's artist, else the author the files name, else the vendor folder
    const vendor = own.map((d) => d.file.meta?.artist).find(Boolean) || mode(own.map((d) => d.file.duf?.author ?? '').filter(Boolean), '') || vendorOf(own[0]?.file.rel ?? '')
    const fits = dedupeFits(items.flatMap((i) => i.fits))
    const kinds = [...new Set(items.filter((i) => !i.isUtility).map((i) => i.kind))]
    if (items.some((i) => i.isUtility) && !kinds.length) kinds.push('utilities')
    else if (items.some((i) => i.isUtility)) kinds.push('utilities')
    const subs = [...new Set(items.map((i) => i.sub).filter(Boolean))]
    const moved = received.get(key) ?? []
    const textureOnly = !items.some((i) => !i.isUtility)
    const addOnOf = textureOnly && !colorsForSet.length && moved.length ? mode(moved) : undefined
    const image = items.find((i) => i.role === 'piece' && i.thumb)?.thumb ?? items.find((i) => i.thumb)?.thumb ?? null
    const hay = [name, vendor, pkg?.name, ...items.map((i) => i.name), ...colorsForSet.map((c) => c.name)].join('\n').toLowerCase()
    const added = (pkg && Date.parse(pkg.installedAt)) || own.reduce((t, d) => Math.max(t, d.file.added ?? 0), 0)
    const product: Product = { key, name, vendor, image, pkg, items, colors: colorsForSet, kinds, subs, fits, addOnOf, added, haystack: hay }
    for (const item of items) item.haystack = `${item.name}\n${name}\n${item.kind}`.toLowerCase()
    products.push(product)
    for (const item of items) {
      for (const choice of item.files) byRel.set(choice.file.toLowerCase(), { rel: choice.file, product, item })
      for (const variant of item.variants) for (const choice of variant.files) byRel.set(choice.file.toLowerCase(), { rel: choice.file, product, item, variant })
    }
    for (const variant of colorsForSet) for (const choice of variant.files) byRel.set(choice.file.toLowerCase(), { rel: choice.file, product, variant })
  }

  products.sort((a, b) => a.name.localeCompare(b.name, undefined, { sensitivity: 'base', numeric: true }) || a.key.localeCompare(b.key))
  return { products, byRel }
}

/**
 * `products` (in name order, as `buildLibrary` gives them) in the order chosen: newest or oldest
 * first by when each came to the library, name order among equals, and the ones of no known date last.
 */
export function sortProducts(products: Product[], sort: 'name' | 'newest' | 'oldest'): Product[] {
  if (sort === 'name') return products
  const sign = sort === 'newest' ? -1 : 1
  return [...products].sort((a, b) => (a.added ? 0 : 1) - (b.added ? 0 : 1) || sign * (a.added - b.added))
}

export function productsIn(products: Product[], kind: AssetKind | '', sub: string): Product[] {
  return products.filter((p) => {
    if (p.addOnOf) return false
    if (!kind) return p.items.some((i) => !i.isUtility) || p.colors.length > 0
    if (kind === 'utilities') return p.items.some((i) => i.isUtility)
    return p.items.some((i) => i.kind === kind && !i.isUtility && (!sub || i.sub === sub))
  })
}

/** Pieces and colors whose names match, plus the products that match. */
export function searchLibrary(products: Product[], terms: string[]): { products: Product[]; items: Found[] } {
  if (!terms.length) return { products: [], items: [] }
  const has = (hay: string) => terms.every((t) => hay.includes(t))
  const foundProducts = products.filter((p) => has(p.haystack))
  const items: Found[] = []
  for (const product of products) {
    for (const item of product.items) {
      if (item.isUtility) continue
      if (has(item.haystack)) items.push({ product, item, name: item.name, thumb: item.thumb })
      for (const variant of item.variants) {
        const hay = `${variant.name}\n${item.name}\n${product.name}`.toLowerCase()
        if (has(hay)) items.push({ product, item, variant, name: variant.name, thumb: variant.thumb })
      }
    }
    for (const variant of product.colors) {
      const hay = `${variant.name}\n${product.name}`.toLowerCase()
      if (has(hay)) items.push({ product, variant, name: variant.name, thumb: variant.thumb })
    }
  }
  return { products: foundProducts, items }
}

export function categoryCounts(products: Product[]): Map<AssetKind, number> {
  const counts = new Map<AssetKind, number>()
  for (const product of products) {
    if (product.addOnOf) continue
    for (const kind of product.kinds) counts.set(kind, (counts.get(kind) ?? 0) + 1)
  }
  return counts
}

function keyFor(file: LibraryFile, product: string): string {
  if (file.pkg) return `pkg:${file.pkg.id}`
  if (product) return `meta:${product}`
  return `path:${pathProduct(file.rel)}`
}

/** Vendor and product folders, with the figure, the category and the material folders dropped, so G8 and G9 copies meet. */
function pathProduct(rel: string): string {
  const parts = rel.split('/')
  const people = parts[0]?.toLowerCase() === 'people' && parts.length >= 3
  let rest = (people ? parts.slice(3) : parts.slice(1)).slice(0, -1)
  rest = rest.filter((p) => !isMaterialFolder(p) && !RENDERER_FOLDER.has(p.toLowerCase()))
  return rest.join('/').toLowerCase() || parts.slice(0, -1).join('/').toLowerCase()
}

function vendorOf(rel: string): string {
  // an installed Skyrim mod's folder is the mod, not its author
  if (/^skyrim\//i.test(rel)) return 'Skyrim'
  const parts = pathProduct(rel).split('/').filter(Boolean)
  return parts[0] ?? ''
}

function choiceOf(file: LibraryFile): FileChoice {
  return { file: file.rel, fits: fileFits(file), renderer: rendererOf(file.rel) }
}

/**
 * The piece whose item folder a color refers to (libraryTargets.ts): its own product's pieces
 * first, then any (a texture add-on). Of several, the one covering most of the color's folders,
 * then the one with the fewest folders of its own (the boots, not the outfit preset that loads
 * them). `null` for a color of several items that no one piece loads: a color for the whole set.
 * `undefined` when no piece shares a folder, or a tie is left, and the other links decide.
 */
function folderLink(draft: Draft, byFolder: Map<string, Piece[]>): Piece | null | undefined {
  // a folder no piece loads is a shader's (AoA Subsurface, a vendor's Iray base), not an item's
  const folders = draft.folders.filter((folder) => byFolder.has(folder))
  if (!folders.length) return undefined
  const cover = new Map<Piece, number>()
  for (const folder of folders) for (const piece of byFolder.get(folder) ?? []) cover.set(piece, (cover.get(piece) ?? 0) + 1)
  let found = [...cover.keys()]
  const own = found.filter((p) => p.productKey === draft.productKey)
  if (own.length) found = own
  if (!found.length) return undefined
  const best = Math.max(...found.map((p) => cover.get(p) ?? 0))
  let top = found.filter((p) => cover.get(p) === best)
  const fewest = Math.min(...top.map((p) => p.folders.size))
  top = nearest(top.filter((p) => p.folders.size === fewest), draft)
  if (top.length !== 1) return undefined
  // it names several items and no one piece loads them all: the whole set's color. When one does
  // (the outfit's "!All" preset) the color goes on it, so a click wears the set and colors it.
  if (best < folders.length) return null
  return top[0]
}

/**
 * The piece whose geometry has every surface a color sets, for a color that names no file (a
 * texture pack's presets name surfaces alone): of its own product's pieces, the one with the
 * fewest surfaces (the garment, not the outfit preset that loads it too). `null` when the color's
 * surfaces are spread over pieces no one of which has them all: the whole set's color. `undefined`
 * when the color names no surfaces, no piece has surfaces, or none has them all.
 */
function surfaceLink(draft: Draft, own: Piece[]): Piece | null | undefined {
  const wanted = draft.file.duf?.surfaces ?? []
  if (!wanted.length) return undefined
  const wear = own.filter((p) => p.role === 'piece' && !p.utility && PIECE.has(p.kind) && p.surfaces.size)
  if (!wear.length) return undefined
  const all = wear.filter((p) => wanted.every((s) => p.surfaces.has(s)))
  if (all.length) {
    const fewest = Math.min(...all.map((p) => p.surfaces.size))
    const top = nearest(all.filter((p) => p.surfaces.size === fewest), draft)
    return top.length === 1 ? top[0] : undefined
  }
  // every surface is some piece's, just not one piece's: the color is for the set
  const covered = wanted.every((s) => wear.some((p) => p.surfaces.has(s)))
  return covered ? null : undefined
}

/**
 * Of pieces that tie, the ones whose file sits closest to the color's in the library: the hair in
 * the color's own folder, not the tutorial scene or the outfit that load the same hair.
 */
function nearest(pieces: Piece[], draft: Draft): Piece[] {
  if (pieces.length < 2) return pieces
  const color = draft.file.rel.toLowerCase().split('/')
  const shared = (rel: string) => {
    const parts = rel.toLowerCase().split('/')
    let n = 0
    while (n < parts.length - 1 && n < color.length - 1 && parts[n] === color[n]) n++
    return n
  }
  const scores = pieces.map((p) => Math.max(...p.files.map((f) => shared(f.choice.file))))
  const best = Math.max(...scores)
  return pieces.filter((_, i) => scores[i] === best)
}

function linkColor(
  draft: Draft,
  byBase: Map<string, Piece[]>,
  byName: Map<string, Piece[]>,
  byProduct: Map<string, Piece[]>,
  sharedOf: Map<string, Set<string>>,
  pieceTokens: Map<Piece, string[]>,
  titles: Map<string, string>,
): Piece | null {
  const hits = new Set<Piece>()
  for (const compat of draft.compat) for (const piece of byBase.get(compat) ?? []) hits.add(piece)
  const found = [...hits]
  if (found.length === 1) return found[0]
  if (found.length > 1) {
    const keys = new Set(found.map((p) => p.productKey))
    if (keys.size === 1) {
      const only = oneWearable([...byProduct.get(found[0].productKey) ?? []], draft.kind)
      if (only) return only
    }
  }
  for (const compat of draft.compat) {
    const leaf = stripFigureTokens(compat.split('/').pop() ?? '')
    const named = leaf.length > 2 ? (byName.get(leaf) ?? []) : []
    if (named.length === 1) return named[0]
    const here = named.filter((p) => p.productKey === draft.productKey)
    if (here.length === 1) return here[0]
  }
  for (const compat of draft.compat) {
    const title = singleSegment(compat)
    const key = title && !title.startsWith('genesis') ? titles.get(title) : undefined
    if (!key) continue
    const only = oneWearable(byProduct.get(key) ?? [], draft.kind)
    if (only) return only
  }
  const own = (byProduct.get(draft.productKey) ?? []).filter((p) => p.role === 'piece' && !p.utility && PIECE.has(p.kind))
  const dropEarly = sharedOf.get(draft.productKey) ?? new Set<string>()
  const group = materialGroup(draft.file.rel)
  if (group) {
    const folder = stripFigureTokens(group)
    const folderTokens = sigTokens(group, dropEarly)
    const named = own.filter((p) => {
      const piece = stripFigureTokens(p.name)
      if (folder.length > 2 && (piece.includes(folder) || folder.includes(piece))) return true
      const tokens = pieceTokens.get(p) ?? []
      return folderTokens.length > 0 && folderTokens.every((t) => tokens.includes(t))
    })
    if (named.length === 1) return named[0]
  }
  const drop = sharedOf.get(draft.productKey) ?? new Set<string>()
  const colorTokens = sigTokens(displayName(draft.file.name), drop)
  let best: Piece | null = null
  let bestScore = 0
  let ties = 0
  for (const piece of own) {
    const score = overlap(colorTokens, pieceTokens.get(piece) ?? [])
    if (score > bestScore) {
      best = piece
      bestScore = score
      ties = 1
    } else if (score === bestScore && score > 0) ties++
  }
  if (best && bestScore >= 0.5 && ties === 1) return best
  const hinted = kindHint(colorTokens)
  if (hinted) {
    const ofHint = own.filter((p) => p.kind === hinted)
    if (ofHint.length === 1) return ofHint[0]
  }
  const ofKind = own.filter((p) => p.kind === draft.kind)
  if (ofKind.length === 1) return ofKind[0]
  // one garment in the product: the colors are for it, whatever folder they were sorted into
  if (own.length === 1) return own[0]
  return null
}

function oneWearable(pieces: Piece[], kind: AssetKind): Piece | null {
  const wear = pieces.filter((p) => p.role === 'piece' && !p.utility)
  const outfits = wear.filter((p) => p.kind === 'outfits')
  if (outfits.length === 1) return outfits[0]
  if (wear.length === 1) return wear[0]
  const ofKind = wear.filter((p) => p.kind === kind)
  return ofKind.length === 1 ? ofKind[0] : null
}

function singleSegment(compat: string): string {
  const text = compat.replace(/\\/g, '/').replace(/^\/+|\/+$/g, '').toLowerCase()
  return text.includes('/') ? '' : text
}

function materialGroup(rel: string): string {
  const parts = rel.split('/')
  const mat = parts.findIndex((p) => isMaterialFolder(p))
  if (mat < 0) return ''
  return parts.slice(mat + 1, -1).find((p) => !RENDERER_FOLDER.has(p.toLowerCase()) && !isMaterialFolder(p)) ?? ''
}

function sigTokens(name: string, drop: Set<string>): string[] {
  const out: string[] = []
  const stripped = stripFigureTokens(name) || name
  const split = stripped.replace(/([a-z\d])([A-Z])/g, '$1 $2').replace(/([A-Z]+)([A-Z][a-z])/g, '$1 $2')
  for (const token of split.toLowerCase().match(/[a-z0-9]+/g) ?? []) {
    if (drop.has(token) || NOISE.has(token) || /^\d+$/.test(token) || out.includes(token)) continue
    out.push(token)
  }
  return out
}

function sharedTokens(pieces: Piece[]): Set<string> {
  if (pieces.length < 2) return new Set()
  const sets = pieces.map((p) => new Set(p.tokens))
  const first = sets[0]
  return new Set([...first].filter((t) => sets.every((set) => set.has(t))))
}

const KIND_HINT: Record<string, AssetKind> = {
  shoe: 'shoes', shoes: 'shoes', boot: 'shoes', boots: 'shoes', heel: 'shoes', heels: 'shoes',
  top: 'tops', shirt: 'tops', jacket: 'tops', bra: 'tops', coat: 'tops',
  pant: 'bottoms', pants: 'bottoms', panty: 'bottoms', panties: 'bottoms', skirt: 'bottoms', short: 'bottoms', shorts: 'bottoms',
  dress: 'fullbody',
  hat: 'headwear',
  hair: 'hair',
  earring: 'accessories', earrings: 'accessories', glove: 'accessories', gloves: 'accessories', necklace: 'accessories',
}

/** A color named "Shoes" in a product that has one pair of shoes. */
function kindHint(tokens: string[]): AssetKind | null {
  const kinds = new Set(tokens.map((t) => KIND_HINT[t]).filter((k): k is AssetKind => !!k))
  return kinds.size === 1 ? [...kinds][0] : null
}

function overlap(color: string[], piece: string[]): number {
  if (!color.length || !piece.length) return 0
  const have = new Set(piece)
  return color.filter((t) => have.has(t)).length / color.length
}

function toItem(piece: Piece, colors: { draft: Draft }[], linkOf: Map<Draft, Link>): Item {
  const files = piece.files.map((f) => f.choice)
  const variants = groupVariants(piece.key, colors.map((c) => c.draft), piece.productKey, linkOf)
  return {
    key: piece.key,
    productKey: piece.productKey,
    name: piece.name,
    kind: piece.kind,
    sub: piece.sub,
    source: piece.source,
    isUtility: piece.utility,
    role: piece.role,
    thumb: piece.files.find((f) => f.draft.file.thumb)?.draft.file.thumb ?? null,
    files,
    variants,
    fits: dedupeFits(files.flatMap((f) => f.fits)),
    haystack: '',
  }
}

const LINK_RANK: Record<Link, number> = { user: 0, folder: 1, surface: 2, base: 3, name: 4, set: 5 }

function groupVariants(prefix: string, drafts: Draft[], home: string | null, linkOf: Map<Draft, Link>): Variant[] {
  const groups = new Map<string, Draft[]>()
  for (const draft of drafts) {
    const name = stripFigureTokens(displayName(draft.file.name)) || displayName(draft.file.name).toLowerCase()
    const list = groups.get(name) ?? []
    list.push(draft)
    groups.set(name, list)
  }
  const variants: Variant[] = []
  for (const [name, list] of groups) {
    const files = list.map((d) => d.choice).sort((a, b) => RANK[a.renderer] - RANK[b.renderer] || a.file.localeCompare(b.file))
    const shown = displayName(list[0].file.name)
    variants.push({
      key: `${prefix}|${name}`,
      name: shown,
      label: shown,
      group: materialGroup(list[0].file.rel),
      thumb: list.find((d) => d.file.thumb)?.file.thumb ?? null,
      files,
      addOn: home !== null && list.some((d) => d.productKey !== home) ? true : undefined,
      link: list.map((d) => linkOf.get(d) ?? 'name').sort((a, b) => LINK_RANK[a] - LINK_RANK[b])[0],
    })
  }
  variants.sort((a, b) => a.name.localeCompare(b.name, undefined, { sensitivity: 'base', numeric: true }))
  return variants
}

function productName(own: Draft[], pkg: AssetPackage | null): string {
  const counts = new Map<string, number>()
  for (const draft of own) {
    const name = draft.file.meta?.product?.trim()
    if (name) counts.set(name, (counts.get(name) ?? 0) + 1)
  }
  const meta = [...counts].sort((a, b) => b[1] - a[1])[0]?.[0]
  if (meta) return meta
  const folder = folderName(own[0]?.file.rel ?? '')
  if (pkg && !autoName(pkg.name)) return pkg.name
  return folder || pkg?.name || 'Untitled'
}

function autoName(name: string): boolean {
  return /^dtt_/i.test(name) || /_p\d+_\d+\b/i.test(name)
}

function folderName(rel: string): string {
  const parts = rel.split('/')
  const people = parts[0]?.toLowerCase() === 'people' && parts.length >= 3
  const rest = (people ? parts.slice(3) : parts.slice(1)).slice(0, -1).filter((p) => !isMaterialFolder(p) && !RENDERER_FOLDER.has(p.toLowerCase()))
  return rest.at(-1) ?? ''
}

function dedupeFits(fits: Fit[]): Fit[] {
  const seen = new Set<string>()
  const out: Fit[] = []
  for (const fit of fits) {
    const key = `${fit.gen}:${fit.gender ?? ''}`
    if (seen.has(key)) continue
    seen.add(key)
    out.push(fit)
  }
  return out
}

function mode(values: string[], none?: string): string {
  if (!values.length && none !== undefined) return none
  const counts = new Map<string, number>()
  for (const value of values) counts.set(value, (counts.get(value) ?? 0) + 1)
  return [...counts].sort((a, b) => b[1] - a[1])[0][0]
}

/** Tab order, for a product page's sections. */
export function tabOrder(kind: AssetKind): number {
  const at = TABS.findIndex((t) => t.id === kind)
  return at < 0 ? TABS.length : at
}
