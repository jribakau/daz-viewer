// Which tab a library file belongs on, and which piece a color preset recolors. Pure data in, pure
// data out, so it can be tested without the Library window. Product metadata (content type,
// categories, compatibility) wins, then the type the file declares, then its folder path.

import type { AssetMeta } from './ipc'

/** The Library window's type tabs, in the order the sidebar shows them. */
export const TABS = [
  { id: 'characters', label: 'Characters' },
  { id: 'outfits', label: 'Outfits' },
  { id: 'tops', label: 'Tops' },
  { id: 'bottoms', label: 'Bottoms' },
  { id: 'fullbody', label: 'Full body' },
  { id: 'shoes', label: 'Shoes' },
  { id: 'headwear', label: 'Headwear' },
  { id: 'accessories', label: 'Accessories' },
  { id: 'hair', label: 'Hair' },
  { id: 'body', label: 'Body' },
  { id: 'skin', label: 'Skin' },
  { id: 'shapes', label: 'Shapes' },
  { id: 'poses', label: 'Poses' },
  { id: 'props', label: 'Props' },
  { id: 'scene', label: 'Scene' },
  { id: 'utilities', label: 'Utilities' },
  { id: 'other', label: 'Other' },
] as const

export type AssetKind = (typeof TABS)[number]['id']

/** Sub-filters, in chip order. Subs a tab doesn't list here follow, alphabetically. */
export const SUBS: Partial<Record<AssetKind, string[]>> = {
  poses: ['Full body', 'Partial', 'Hands', 'Expressions', 'Animations'],
  body: ['Eyebrows', 'Eyelashes', 'Eyes', 'Mouth', 'Tears', 'Other'],
  skin: ['Skin', 'Eyes', 'Makeup', 'Tattoos', 'Eyebrows'],
  scene: ['Lights', 'Cameras', 'Render', 'Environments', 'Scenes', 'HDRIs'],
}

/** A wearable, hair, prop or outfit: something a color preset can belong to. Characters are not. */
const PIECE: ReadonlySet<AssetKind> = new Set(['outfits', 'tops', 'bottoms', 'fullbody', 'shoes', 'headwear', 'accessories', 'hair', 'body', 'props'])

export interface FileInfo {
  rel: string
  name: string
  meta?: AssetMeta
  /** `asset_info.type` when no product metadata describes the file. */
  dufType?: string
}

export interface Placement {
  kind: AssetKind
  /** Chip within the tab; empty when the tab isn't divided. */
  sub: string
  /** Scripts, shaders, reset poses and readmes. Hidden until the Library asks for them. */
  isUtility: boolean
  /** Index into the same array: this file is a color of that piece. */
  parent?: number
}

const lower = (s: string) => s.toLowerCase()

/** The compatibility string as both sides of a link write it. */
function compatKey(s: string): string {
  return lower(s).replace(/\\/g, '/').replace(/\/+/g, '/').replace(/\/$/, '').trim()
}

/** Folder a wearable and its `Materials` presets share: the file's own folder, or whatever holds `Materials`. */
export function productFolder(rel: string): string {
  const parts = rel.split('/')
  const mat = parts.findIndex((p) => lower(p) === 'materials')
  return parts.slice(0, mat > 0 ? mat : Math.max(parts.length - 1, 0)).join('/').toLowerCase()
}

function utilityKind(contentType: string): boolean {
  const c = lower(contentType)
  return (
    c === 'script' ||
    c.startsWith('script/') ||
    c === 'support' ||
    c.startsWith('preset/shader') ||
    c.startsWith('preset/morph/remove') ||
    c === 'preset/properties' ||
    c.startsWith('preset/deformer') ||
    c.startsWith('preset/simulation')
  )
}

/** DAZ marks readmes and info files with a "!" so they sort first. */
function utilityName(name: string): boolean {
  return /(^|[^a-z0-9])!/i.test(name)
}

function utilityCategory(categories: string[]): boolean {
  return categories.some((c) => {
    const l = lower(c)
    return l.endsWith('/settings') || l.includes('/settings/') || l.includes('/poses/other/reset')
  })
}

function isMaterial(contentType: string, dufType: string): boolean {
  const c = lower(contentType)
  if (c.startsWith('preset/materials') || c.startsWith('preset/layered-image')) return true
  const d = lower(dufType)
  return d === 'preset_material' || d === 'preset_hierarchical_material' || d === 'preset_layered_image'
}

interface Classified {
  kind: AssetKind
  sub: string
  isUtility: boolean
  /** A color or material preset that should fold under the piece it recolors. */
  foldable: boolean
  bases: string[]
  compat: string[]
  product: string
}

function poseSub(contentType: string, categories: string[]): string {
  const c = lower(contentType)
  const cats = categories.map(lower)
  if (c.includes('aniblock') || cats.some((x) => x.includes('/animations'))) return 'Animations'
  if (c.includes('/hand') || cats.some((x) => x.includes('/hands'))) return 'Hands'
  if (cats.some((x) => x.includes('/expressions'))) return 'Expressions'
  if (cats.some((x) => x.includes('partial body'))) return 'Partial'
  if (cats.some((x) => x.includes('full body'))) return 'Full body'
  return ''
}

function bodySub(contentType: string): string {
  const c = lower(contentType)
  if (c.includes('eyebrow')) return 'Eyebrows'
  if (c.includes('eyelash')) return 'Eyelashes'
  if (c.includes('/eyes')) return 'Eyes'
  if (c.includes('mouth')) return 'Mouth'
  if (c.includes('tear')) return 'Tears'
  return 'Other'
}

function sceneSub(contentType: string, rel: string): string {
  const c = lower(contentType)
  const r = lower(rel)
  if (c.includes('light') || r.includes('light preset')) return 'Lights'
  if (c.includes('camera') || r.includes('camera preset')) return 'Cameras'
  if (c.includes('render') || r.includes('render preset') || r.includes('render setting')) return 'Render'
  if (r.includes('environment')) return 'Environments'
  return 'Scenes'
}

/** Skin, eyes, makeup or tattoos, from a material preset's categories and path. Empty when it isn't one. */
function skinSub(categories: string[], rel: string, name: string): string {
  const blob = [...categories, rel, name].join(' ').toLowerCase()
  if (/tattoo/.test(blob)) return 'Tattoos'
  if (/make-?up|lipstick|blush/.test(blob)) return 'Makeup'
  if (/eyebrow/.test(blob)) return 'Eyebrows'
  if (/\/eyes|eye colors|eye colour|iris/.test(blob)) return 'Eyes'
  if (/skin/.test(blob)) return 'Skin'
  return ''
}

/** A tab guessed from the folders, for files no metadata describes. */
function pathKind(rel: string, name: string): { kind: AssetKind; sub: string } {
  const parts = rel.split('/').map(lower)
  const blob = `${parts.join(' ')} ${lower(name)}`
  if (parts.includes('characters') || parts.includes('character')) return { kind: 'characters', sub: '' }
  if (parts.includes('expressions')) return { kind: 'poses', sub: 'Expressions' }
  if (parts.includes('poses') || parts.includes('pose') || parts.includes('aniblocks')) return { kind: 'poses', sub: parts.includes('aniblocks') ? 'Animations' : '' }
  if (parts.includes('hair')) return { kind: 'hair', sub: '' }
  if (parts.includes('anatomy') || parts.includes('attachments')) return { kind: 'body', sub: '' }
  if (parts.includes('accessories')) return { kind: 'accessories', sub: '' }
  if (parts.includes('props') || parts.includes('vehicles')) return { kind: 'props', sub: '' }
  if (parts.includes('environments')) return { kind: 'scene', sub: 'Environments' }
  if (parts.includes('scenes')) return { kind: 'scene', sub: 'Scenes' }
  if (parts.includes('light presets') || parts.includes('lights')) return { kind: 'scene', sub: 'Lights' }
  if (parts.includes('camera presets') || parts.includes('cameras')) return { kind: 'scene', sub: 'Cameras' }
  if (parts.includes('render presets') || parts.includes('render settings')) return { kind: 'scene', sub: 'Render' }
  if (parts.includes('materials') || parts.includes('shader presets')) return materialFromPath(rel, name)
  if (parts.includes('clothing') || parts.includes('wardrobe')) return clothingFromName(blob)
  return { kind: 'other', sub: '' }
}

function clothingFromName(blob: string): { kind: AssetKind; sub: string } {
  if (/shoe|boot|heel|sandal|footwear|\bsock/.test(blob)) return { kind: 'shoes', sub: '' }
  if (/headwear|hat\b|helmet|tiara/.test(blob)) return { kind: 'headwear', sub: '' }
  if (/glove|jewelry|jewellery|necklace|earring|bracelet|accessory|choker/.test(blob)) return { kind: 'accessories', sub: '' }
  if (/dress|jumpsuit|bodysuit|full-body|full body/.test(blob)) return { kind: 'fullbody', sub: '' }
  if (/pant|skirt|short|brief|thong|\bbottom/.test(blob)) return { kind: 'bottoms', sub: '' }
  if (/shirt|\btop\b|jacket|coat|bra\b|blouse|sweater|hoodie|sleeve/.test(blob)) return { kind: 'tops', sub: '' }
  return { kind: 'outfits', sub: '' }
}

function materialFromPath(rel: string, name: string): { kind: AssetKind; sub: string } {
  const skin = skinSub([], rel, name)
  if (skin) return { kind: 'skin', sub: skin }
  const blob = `${lower(rel)} ${lower(name)}`
  if (blob.includes('hair')) return { kind: 'hair', sub: 'Colors' }
  const clothing = clothingFromName(blob)
  if (clothing.kind !== 'outfits' || /outfit|wardrobe|clothing/.test(blob)) return { kind: clothing.kind, sub: 'Colors' }
  return { kind: 'other', sub: 'Colors' }
}

/** A concrete tab for a content type that isn't a material preset. Undefined for those, and for types it doesn't know. */
function kindFromType(contentType: string, categories: string[], rel: string): { kind: AssetKind; sub: string } | undefined {
  const c = lower(contentType)
  if (!c) return undefined
  if (c === 'actor' || c === 'actor/character') return { kind: 'characters', sub: '' }
  if (c === 'preset/wearables') return { kind: 'outfits', sub: '' }
  if (c.includes('wardrobe/shirt') || c.includes('outerwear/top') || c.includes('underwear/top')) return { kind: 'tops', sub: '' }
  if (c.includes('wardrobe/pant') || c.includes('wardrobe/skirt') || c.includes('underwear/bottom') || c.includes('outerwear/bottom')) return { kind: 'bottoms', sub: '' }
  if (c.includes('wardrobe/dress') || c.includes('full-body')) return { kind: 'fullbody', sub: '' }
  if (c.includes('footwear') || c.includes('wardrobe/sock')) return { kind: 'shoes', sub: '' }
  if (c.includes('headwear')) return { kind: 'headwear', sub: '' }
  if (c.includes('wardrobe/glove') || c.startsWith('follower/accessory') || c.startsWith('prop/arm') || c === 'prop/arms/hands') return { kind: 'accessories', sub: '' }
  if (c === 'follower/hair' || c.startsWith('follower/hair/')) return { kind: 'hair', sub: '' }
  if (c.startsWith('follower/attachment')) return { kind: 'body', sub: bodySub(contentType) }
  if (c.startsWith('preset/morph')) return { kind: 'shapes', sub: '' }
  if (c.startsWith('preset/pose') || c.startsWith('preset/animation')) return { kind: 'poses', sub: poseSub(contentType, categories) }
  if (c === 'set') return { kind: 'props', sub: 'Sets' }
  if (c === 'prop' || c.startsWith('prop/')) return { kind: 'props', sub: '' }
  if (c.startsWith('preset/light') || c.startsWith('preset/camera') || c.startsWith('preset/render') || c === 'scene') return { kind: 'scene', sub: sceneSub(contentType, rel) }
  if (c === 'follower' || c === 'follower/wardrobe') return clothingFromName(lower(rel))
  return undefined
}

function fromDufType(dufType: string, rel: string, name: string): { kind: AssetKind; sub: string; foldable: boolean } | undefined {
  switch (lower(dufType)) {
    case 'wearable':
      return { ...pathKind(rel, name), foldable: false }
    case 'character':
      return { kind: 'characters', sub: '', foldable: false }
    case 'prop':
      return { kind: 'props', sub: '', foldable: false }
    case 'preset_pose':
    case 'preset_hierarchical_pose':
      return { kind: 'poses', sub: '', foldable: false }
    case 'preset_shape':
      return { kind: 'shapes', sub: '', foldable: false }
    case 'scene':
    case 'scene_subset':
      return { kind: 'scene', sub: sceneSub('', rel), foldable: false }
    case 'preset_light':
      return { kind: 'scene', sub: 'Lights', foldable: false }
    case 'preset_render_settings':
      return { kind: 'scene', sub: 'Render', foldable: false }
    case 'preset_shader':
    case 'preset_properties':
    case 'preset_simulation_settings':
      return { kind: 'utilities', sub: '', foldable: false }
    default:
      return undefined
  }
}

function classify(file: FileInfo): Classified {
  const meta = file.meta
  const contentType = meta?.contentType ?? ''
  const categories = meta?.categories ?? []
  const bases = (meta?.compatibilityBase ? [meta.compatibilityBase] : []).map(compatKey).filter(Boolean)
  const compat = (meta?.compatibilities ?? []).map(compatKey).filter(Boolean)
  const product = lower(meta?.product ?? '').trim()
  const blank = { bases, compat, product }

  if (utilityName(file.name) || utilityKind(contentType) || utilityCategory(categories)) {
    return { ...blank, kind: 'utilities', sub: lower(contentType).includes('shader') ? 'Shaders' : '', isUtility: true, foldable: false }
  }

  const typed = kindFromType(contentType, categories, file.rel)
  if (typed) return { ...blank, ...typed, isUtility: false, foldable: false }

  if (isMaterial(contentType, file.dufType ?? '')) {
    const cats = categories.map(lower)
    if (cats.some((c) => c.includes('/hair')) || lower(file.rel).includes('/hair/')) return { ...blank, kind: 'hair', sub: 'Colors', isUtility: false, foldable: true }
    const skin = skinSub(categories, file.rel, file.name)
    // a wardrobe or accessory material stays with that piece even when its name mentions skin
    const wardrobe = cats.some((c) => c.includes('/wardrobe') || c.includes('/accessories'))
    if (skin && !wardrobe) return { ...blank, kind: 'skin', sub: skin, isUtility: false, foldable: false }
    const slot = materialFromPath(file.rel, file.name)
    return { ...blank, kind: slot.kind === 'skin' ? 'other' : slot.kind, sub: 'Colors', isUtility: false, foldable: true }
  }

  const declared = file.dufType ? fromDufType(file.dufType, file.rel, file.name) : undefined
  if (declared) return { ...blank, ...declared, isUtility: declared.kind === 'utilities' }

  const path = pathKind(file.rel, file.name)
  return { ...blank, ...path, isUtility: false, foldable: false }
}

/** "CBSO Coat" is a prefix of "CBSO Coat Black"; "Coat" is not a prefix of "Coating". */
function namePrefix(wearable: string, preset: string): boolean {
  const fold = (s: string) => lower(s).replace(/[_-]+/g, ' ').replace(/\s+/g, ' ').trim()
  const w = fold(wearable)
  const p = fold(preset)
  if (!w || !p.startsWith(w)) return false
  const next = p[w.length]
  return next === undefined || next === ' '
}

function firstSegment(compat: string): string {
  return compat.replace(/^\/+/, '').split('/')[0] ?? ''
}

/**
 * Tabs and swatch links for a whole list. A material preset becomes a swatch of the piece whose
 * compatibility base it names; one that names a whole product becomes a swatch of that product's
 * outfit. With no metadata, a preset in a product's `Materials` folder goes on that folder's only
 * piece, or on the piece whose name is the longest prefix of the preset's name.
 */
export function place(files: FileInfo[]): Placement[] {
  const cls = files.map(classify)
  const byBase = new Map<string, number[]>()
  const outfitsOf = new Map<string, number[]>()
  const piecesIn = new Map<string, number[]>()

  for (let i = 0; i < files.length; i++) {
    const c = cls[i]
    if (c.isUtility || c.foldable || !PIECE.has(c.kind)) continue
    for (const b of c.bases) {
      const list = byBase.get(b) ?? []
      list.push(i)
      byBase.set(b, list)
    }
    const folder = productFolder(files[i].rel)
    const inFolder = piecesIn.get(folder) ?? []
    inFolder.push(i)
    piecesIn.set(folder, inFolder)
    if (c.kind === 'outfits' && c.product) {
      const outfits = outfitsOf.get(c.product) ?? []
      outfits.push(i)
      outfitsOf.set(c.product, outfits)
    }
  }

  return cls.map((c, i) => {
    const placement: Placement = { kind: c.kind, sub: c.sub, isUtility: c.isUtility }
    if (c.foldable) {
      const parent = parentOf(i, files, cls, byBase, outfitsOf, piecesIn)
      if (parent !== undefined) placement.parent = parent
    }
    return placement
  })
}

function parentOf(
  i: number,
  files: FileInfo[],
  cls: Classified[],
  byBase: Map<string, number[]>,
  outfitsOf: Map<string, number[]>,
  piecesIn: Map<string, number[]>,
): number | undefined {
  const hits = new Set<number>()
  for (const compat of cls[i].compat) {
    for (const idx of byBase.get(compat) ?? []) hits.add(idx)
  }
  const found = [...hits]
  if (found.length === 1) return found[0]
  if (found.length > 1) {
    const products = new Set(found.map((idx) => cls[idx].product).filter(Boolean))
    if (products.size === 1) {
      const outfits = outfitsOf.get([...products][0]) ?? []
      if (outfits.length === 1) return outfits[0]
    }
    return found[0]
  }

  // the compatibility names a product rather than one of its pieces
  for (const compat of cls[i].compat) {
    const segment = firstSegment(compat)
    const outfits = outfitsOf.get(segment) ?? []
    const wholeProduct = compat === `/${segment}` || compat === segment
    if (wholeProduct && outfits.length === 1) return outfits[0]
  }

  const folder = productFolder(files[i].rel)
  const pieces = piecesIn.get(folder) ?? []
  if (pieces.length === 1) return pieces[0]
  let best: number | undefined
  let bestLen = 0
  for (const idx of pieces) {
    const name = files[idx].name
    if (namePrefix(name, files[i].name) && name.length > bestLen) {
      best = idx
      bestLen = name.length
    }
  }
  return best
}
