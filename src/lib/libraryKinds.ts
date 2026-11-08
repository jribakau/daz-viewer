// Which tab a library file belongs on, and which piece a color preset recolors. Pure data in, pure
// data out, so it can be tested without the Library window. Product metadata (content type,
// categories, compatibility) wins, then what the asset a loadable loads says it is, then the
// surfaces a material preset sets, then the type the file declares, then its folder path. Each
// result says which of those decided it.

import type { AssetMeta, DsfFacts, DufFacts } from './ipc'
import { figureMaterialSub, targetOf } from './libraryTargets'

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

/** The sidebar's groups, by what a user is doing: making a person, dressing them, posing, setting the scene. */
export const GROUPS: { label: string; tabs: AssetKind[] }[] = [
  { label: 'People', tabs: ['characters', 'hair', 'body', 'skin', 'shapes'] },
  { label: 'Clothing', tabs: ['outfits', 'tops', 'bottoms', 'fullbody', 'shoes', 'headwear', 'accessories'] },
  { label: 'Poses', tabs: ['poses'] },
  { label: 'Scene', tabs: ['props', 'scene'] },
  { label: 'More', tabs: ['utilities', 'other'] },
]

/** Sub-filters, in chip order. Subs a tab doesn't list here follow, alphabetically. */
export const SUBS: Partial<Record<AssetKind, string[]>> = {
  poses: ['Full body', 'Partial', 'Hands', 'Expressions', 'Animations'],
  body: ['Eyebrows', 'Eyelashes', 'Eyes', 'Mouth', 'Tears', 'Other'],
  skin: ['Skin', 'Eyes', 'Makeup', 'Lips', 'Nails', 'Tattoos', 'Eyebrows', 'Eyelashes', 'Mouth'],
  scene: ['Lights', 'Cameras', 'Render', 'Environments', 'Scenes', 'HDRIs'],
  props: ['Hand-held', 'Sets'],
}

/** A wearable, hair, prop or outfit: something a color preset can belong to. Characters are not. */
/** The tabs of things a figure wears or holds, and props, as opposed to presets laid over them. */
export const PIECE: ReadonlySet<AssetKind> = new Set(['outfits', 'tops', 'bottoms', 'fullbody', 'shoes', 'headwear', 'accessories', 'hair', 'body', 'props'])

export interface FileInfo {
  rel: string
  name: string
  meta?: AssetMeta
  /** `asset_info.type` when no product metadata describes the file. */
  dufType?: string
  /** What the whole file says, when it was read whole. */
  duf?: DufFacts
  /** What its vendor says the asset it loads is. */
  dsf?: DsfFacts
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

/**
 * What decided a file's tab: a utility rule, the product's content type (`dsx`), the
 * presentation of the asset it loads (`dsf`), the surfaces a material sets, the type the file
 * declares (`duf`), its folders and name (`path`), or the user (`user`, libraryOverrides.ts).
 */
export type Source = 'utility' | 'dsx' | 'dsf' | 'surfaces' | 'duf' | 'path' | 'user'

export interface Classified {
  kind: AssetKind
  sub: string
  isUtility: boolean
  /** A color or material preset that should fold under the piece it recolors. */
  foldable: boolean
  bases: string[]
  compat: string[]
  product: string
  /** Item folders of the assets it refers to (libraryTargets.ts): a color and its piece share one. */
  folders: string[]
  source: Source
}

const lower = (s: string) => s.toLowerCase()

/** The compatibility string as both sides of a link write it. */
function compatKey(s: string): string {
  return lower(s).replace(/\\/g, '/').replace(/\/+/g, '/').replace(/\/$/, '').trim()
}

/** A folder of material presets: `Materials`, and the names products actually use. */
export function isMaterialFolder(name: string): boolean {
  const n = lower(name).trim()
  if (n === 'materials' || n === 'material' || n === 'colors' || n === 'iray materials' || n === 'mats xp') return true
  if (n.endsWith(' colors') || n.endsWith(' material presets')) return true
  return false
}

/**
 * Folder a wearable and its material presets share. A material folder (`Materials`, `Iray Materials`,
 * `Colors`, …) is dropped; a top-level `Materials/<Vendor>/<Product>` keeps those three.
 */
export function productFolder(rel: string): string {
  const parts = rel.split('/')
  const mat = parts.findIndex((p) => isMaterialFolder(p))
  if (mat > 0) return parts.slice(0, mat).join('/').toLowerCase()
  if (mat === 0) return parts.slice(0, Math.min(3, Math.max(parts.length - 1, 0))).join('/').toLowerCase()
  return parts.slice(0, Math.max(parts.length - 1, 0)).join('/').toLowerCase()
}

/** DAZ sorts a product first with a leading "!". The Library shows the name without it. */
export function displayName(name: string): string {
  return name.replace(/^!+\s*/, '').trim()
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
    c.startsWith('preset/simulation') ||
    (c.startsWith('modifier/') && c !== 'modifier/shape' && !c.startsWith('modifier/shape/'))
  )
}

/**
 * Readmes and info files. A "!" alone is not enough: products name real pieces `!!FE …` and `EXJ ! Full Set`.
 * A "!" plus readme, info or documentation, a `!Reset`, or an untyped or Support file whose name is only a note.
 */
function utilityName(name: string, file?: FileInfo): boolean {
  const n = lower(name)
  if (/(^|[^a-z0-9])!+reset\b/.test(n)) return true
  if (/(^|[^a-z0-9])!+/.test(n) && /\b(readme|info|documentation)\b/.test(n)) return true
  const untyped = !file?.meta?.contentType && !file?.dufType
  const support = lower(file?.meta?.contentType ?? '') === 'support' || lower(file?.rel ?? '').includes('/support/')
  // a note DAZ didn't type: "!Read Me", already covered, or a bare "!Notes" under Support / with no type
  if ((untyped || support) && /^(?:!+\s*)[\w .'-]{0,40}$/.test(n) && /\b(note|notes|read|readme|info|documentation|help)\b/.test(n)) return true
  return false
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
  if (/make-?up|lipstick|blush|eyeliner|eye ?shadow|mascara|mu/.test(blob)) return 'Makeup'
  if (/eyebrow/.test(blob)) return 'Eyebrows'
  if (/\/eyes|eye colors|eye colour|iris/.test(blob)) return 'Eyes'
  if (/skin/.test(blob)) return 'Skin'
  return ''
}

interface Scope {
  /** Lowercased folders and the file name, extension removed. */
  parts: string[]
  /** The category folder: `People/<figure>/<category>/…`, otherwise the first folder. */
  category: string
  /** Whole words of the file name and the folders below the category, skipping the vendor and the figure. */
  tokens: Set<string>
}

/** Whole words, splitting HighHeels and EarRings, and keeping the unsplit word so "earrings" still matches. */
function addWords(tokens: Set<string>, part: string) {
  const split = part.replace(/([a-z\d])([A-Z])/g, '$1 $2').replace(/([A-Z]+)([A-Z][a-z])/g, '$1 $2').replace(/([A-Za-z])(\d)/g, '$1 $2')
  for (const token of `${lower(part)} ${lower(split)}`.match(/[a-z0-9]+/g) ?? []) tokens.add(token)
}

function scopeOf(rel: string, name: string): Scope {
  const raw = rel.split('/').filter(Boolean)
  if (raw.length) raw[raw.length - 1] = raw[raw.length - 1].replace(/\.(duf|dsa)$/i, '')
  const parts = raw.map(lower)
  const people = parts[0] === 'people' && parts.length >= 3
  const category = people ? parts[2] : (parts[0] ?? '')
  // Folders under the category, up to a material folder. The first is the vendor and is dropped
  // when a product folder follows it; a product installed flat (category/product/…) keeps that folder.
  const after = people ? raw.slice(3) : raw.slice(1)
  const mat = after.findIndex((p) => isMaterialFolder(p))
  const folders = mat >= 0 ? after.slice(0, mat) : after.slice(0, -1)
  const kept = folders.length > 1 ? folders.slice(1) : folders
  // A material group named for the piece (Materials/Iray/Boots, Materials/Top) still says what it is.
  const renderers = new Set(['iray', '3delight', 'mdl', 'filament', 'nvidia iray', 'pbr', 'octane'])
  const under = (mat >= 0 ? after.slice(mat + 1, -1) : []).filter((p) => !renderers.has(p.toLowerCase()) && !isMaterialFolder(p))
  const tokens = new Set<string>()
  for (const part of [...kept, ...under, name]) addWords(tokens, part)
  return { parts, category, tokens }
}

function hasToken(tokens: Set<string>, word: string): boolean {
  return tokens.has(word) || tokens.has(`${word}s`) || tokens.has(`${word}es`) || (word.endsWith('s') && tokens.has(word.slice(0, -1)))
}

function hasAny(tokens: Set<string>, words: readonly string[]): boolean {
  return words.some((word) => hasToken(tokens, word))
}

const ACCESSORY = ['glove', 'jewelry', 'jewellery', 'necklace', 'earring', 'bracelet', 'accessory', 'choker']
const SHOE = ['shoe', 'boot', 'heel', 'sandal', 'footwear', 'sock']
const HEAD = ['headwear', 'hat', 'helmet', 'tiara', 'beanie', 'crown']
const FULL = ['dress', 'jumpsuit', 'bodysuit', 'gown', 'leotard', 'romper', 'catsuit']
const BOTTOM = ['pant', 'panty', 'pantie', 'panties', 'skirt', 'short', 'shorty', 'brief', 'thong', 'bottom', 'legging', 'jean', 'trouser', 'tights', 'jogger']
const TOP = ['shirt', 'tshirt', 'top', 'jacket', 'coat', 'bra', 'blouse', 'sweater', 'hoodie', 'sleeve', 'vest', 'corset', 'cardigan', 'blazer', 'camisole']

type Slot = { kind: AssetKind; sub: string }

function clothingFromTokens(tokens: Set<string>): Slot {
  if (hasAny(tokens, SHOE)) return { kind: 'shoes', sub: '' }
  if (hasAny(tokens, HEAD)) return { kind: 'headwear', sub: '' }
  if (hasAny(tokens, ACCESSORY)) return { kind: 'accessories', sub: '' }
  if (hasAny(tokens, FULL) || (tokens.has('full') && (tokens.has('body') || tokens.has('bodied')))) return { kind: 'fullbody', sub: '' }
  if (hasAny(tokens, BOTTOM)) return { kind: 'bottoms', sub: '' }
  if (hasAny(tokens, TOP)) return { kind: 'tops', sub: '' }
  return { kind: 'outfits', sub: '' }
}

/** Brows, lashes and makeup worn from a character's folder. Undefined when the name isn't one of those. */
function anatomyFromTokens(tokens: Set<string>): Slot | undefined {
  if (hasAny(tokens, ['eyebrow', 'brow'])) return { kind: 'body', sub: 'Eyebrows' }
  if (hasAny(tokens, ['eyelash', 'lash'])) return { kind: 'body', sub: 'Eyelashes' }
  if (hasAny(tokens, ['makeup', 'lipstick', 'blush'])) return { kind: 'skin', sub: 'Makeup' }
  return undefined
}

function clothingFromCategories(categories: string[]): Slot | undefined {
  const blob = categories.map(lower).join(' ')
  if (/footwear|\/socks?\b/.test(blob)) return { kind: 'shoes', sub: '' }
  if (/headwear/.test(blob)) return { kind: 'headwear', sub: '' }
  if (/glove|jewel|accessor/.test(blob)) return { kind: 'accessories', sub: '' }
  if (/dress|full-body|full body/.test(blob)) return { kind: 'fullbody', sub: '' }
  if (/pant|skirt|bottom/.test(blob)) return { kind: 'bottoms', sub: '' }
  if (/shirt|\/tops?\b|outerwear\/top|underwear\/top/.test(blob)) return { kind: 'tops', sub: '' }
  if (/outfit/.test(blob)) return { kind: 'outfits', sub: '' }
  return undefined
}

/** `/Default/Wardrobe/*`, `/Default/Accessories*`, `/Default/Props/*`, `/Default/Hair*` and `/Default/Anatomy*`. */
function kindFromCategories(categories: string[], rel: string, name: string): Slot | undefined {
  const cats = categories.map(lower)
  const has = (re: RegExp) => cats.some((c) => re.test(c))
  const tokens = scopeOf(rel, name).tokens
  if (has(/\/anatomy(\/|$)/)) return anatomyFromTokens(tokens) ?? { kind: 'body', sub: 'Other' }
  if (has(/\/hair(\/|$)/)) return { kind: 'hair', sub: '' }
  if (has(/\/accessories(\/|$)/)) return { kind: 'accessories', sub: '' }
  if (has(/\/props(\/|$)/)) return { kind: 'props', sub: tokens.has('hand') ? 'Hand-held' : '' }
  if (has(/\/wardrobe(\/|$)/)) return clothingFromCategories(categories) ?? clothingFromTokens(tokens)
  return undefined
}

/** A tab guessed from the folders, for files no metadata describes. */
function pathKind(rel: string, name: string): Slot {
  const { parts, category, tokens } = scopeOf(rel, name)
  const is = (...names: string[]) => names.includes(category)
  if (is('animals', 'vehicles') || parts[0] === 'animals' || parts[0] === 'vehicles') return { kind: 'props', sub: '' }
  if (is('scene builder') || parts[0] === 'scene builder') return { kind: 'scene', sub: sceneSub('', rel) }
  if (is('expressions') || tokens.has('expressions')) return { kind: 'poses', sub: 'Expressions' }
  if (is('poses', 'pose', 'aniblocks') || tokens.has('aniblocks')) return { kind: 'poses', sub: is('aniblocks') || tokens.has('aniblocks') ? 'Animations' : '' }
  // earrings and other accessories before hair, so a hair product's earrings are not hair
  if (is('accessories') || hasAny(tokens, ACCESSORY)) return { kind: 'accessories', sub: '' }
  if (is('characters', 'character')) return anatomyFromTokens(tokens) ?? { kind: 'characters', sub: '' }
  if (is('hair') || tokens.has('hair')) return { kind: 'hair', sub: '' }
  if (is('anatomy', 'attachments')) return anatomyFromTokens(tokens) ?? { kind: 'body', sub: '' }
  if (is('props')) return { kind: 'props', sub: tokens.has('hand') ? 'Hand-held' : '' }
  if (is('environments')) return { kind: 'scene', sub: 'Environments' }
  if (is('scenes')) return { kind: 'scene', sub: 'Scenes' }
  if (is('light presets', 'lights')) return { kind: 'scene', sub: 'Lights' }
  if (is('camera presets', 'cameras')) return { kind: 'scene', sub: 'Cameras' }
  if (is('render presets', 'render settings')) return { kind: 'scene', sub: 'Render' }
  if (is('materials', 'shader presets') || parts.some((p) => isMaterialFolder(p))) return materialFromPath(rel, name)
  if (is('clothing', 'wardrobe')) return clothingFromTokens(tokens)
  return { kind: 'other', sub: '' }
}

function materialFromPath(rel: string, name: string): Slot {
  const { tokens, category } = scopeOf(rel, name)
  // an earring color that lives under Hair/ is still an earring color
  if (hasAny(tokens, ACCESSORY)) return { kind: 'accessories', sub: 'Colors' }
  const skin = skinSub([], rel, name)
  if (skin) return { kind: 'skin', sub: skin }
  if (category === 'hair' || tokens.has('hair')) return { kind: 'hair', sub: 'Colors' }
  const clothing = clothingFromTokens(tokens)
  if (clothing.kind !== 'outfits' || category === 'clothing' || category === 'wardrobe' || hasAny(tokens, ['outfit', 'wardrobe', 'clothing'])) {
    return { kind: clothing.kind, sub: 'Colors' }
  }
  return { kind: 'other', sub: 'Colors' }
}

function sceneBuilder(rel: string, categories: string[]): boolean {
  const parts = lower(rel).split('/')
  return parts[0] === 'scene builder' || parts.includes('scene builder') || categories.some((c) => lower(c).includes('scene builder'))
}

function underPeople(rel: string): boolean {
  return lower(rel).startsWith('people/')
}

/** A concrete tab for a content type that isn't a material preset. Undefined for those, and for types it doesn't know. */
function kindFromType(contentType: string, categories: string[], rel: string, name: string): Slot | undefined {
  const c = lower(contentType)
  if (!c) return undefined
  if (c === 'actor/character' || c === 'character') return { kind: 'characters', sub: '' }
  if (c === 'actor') {
    const { parts } = scopeOf(rel, name)
    if (parts[0] === 'animals' || parts[0] === 'vehicles' || parts.includes('vehicles')) return { kind: 'props', sub: '' }
    if (sceneBuilder(rel, categories)) return { kind: 'scene', sub: 'Scenes' }
    if (underPeople(rel)) return { kind: 'characters', sub: '' }
    return { kind: 'props', sub: '' }
  }
  if (c === 'modifier/shape' || c.startsWith('modifier/shape/')) return { kind: 'shapes', sub: '' }
  if (c.startsWith('modifier/')) return { kind: 'utilities', sub: '' }
  if (c === 'scene/subset') return /\/clothing\/|\/wardrobe\//i.test(rel) ? { kind: 'outfits', sub: '' } : { kind: 'scene', sub: sceneSub(contentType, rel) }
  if (c === 'preset/wearables' || c === 'follower' || c === 'follower/wardrobe') {
    if (sceneBuilder(rel, categories)) return { kind: 'scene', sub: 'Scenes' }
    const fromCat = kindFromCategories(categories, rel, name)
    if (fromCat) return fromCat
    if (scopeOf(rel, name).category === 'characters') return anatomyFromTokens(scopeOf(rel, name).tokens) ?? { kind: 'body', sub: 'Other' }
    return clothingFromTokens(scopeOf(rel, name).tokens)
  }
  if (c.includes('wardrobe/shirt') || c.includes('outerwear/top') || c.includes('underwear/top')) return { kind: 'tops', sub: '' }
  if (c.includes('wardrobe/pant') || c.includes('wardrobe/skirt') || c.includes('underwear/bottom') || c.includes('outerwear/bottom')) return { kind: 'bottoms', sub: '' }
  if (c.includes('wardrobe/dress') || c.includes('full-body')) return { kind: 'fullbody', sub: '' }
  if (c.includes('footwear') || c.includes('wardrobe/sock')) return { kind: 'shoes', sub: '' }
  if (c.includes('headwear')) return { kind: 'headwear', sub: '' }
  if (c.includes('jewelry') || c.includes('jewellery')) return { kind: 'accessories', sub: '' }
  if (c.includes('wardrobe/glove') || c.startsWith('follower/accessory')) return { kind: 'accessories', sub: '' }
  if (c.startsWith('prop/head') || c.startsWith('prop/leg')) return { kind: 'accessories', sub: '' }
  if ((c.startsWith('prop/arm') && c.includes('hand')) || c === 'prop/arms/hands') return { kind: 'props', sub: 'Hand-held' }
  if (c === 'follower/hair' || c.startsWith('follower/hair/')) return { kind: 'hair', sub: '' }
  if (c.startsWith('follower/attachment')) return { kind: 'body', sub: bodySub(contentType) }
  if (c.startsWith('preset/morph')) return { kind: 'shapes', sub: '' }
  if (c.startsWith('preset/pose') || c.startsWith('preset/animation')) return { kind: 'poses', sub: poseSub(contentType, categories) }
  if (c === 'set') return { kind: 'props', sub: 'Sets' }
  if (c === 'prop' || c.startsWith('prop/')) return { kind: 'props', sub: '' }
  if (c.startsWith('preset/light') || c.startsWith('preset/camera') || c.startsWith('preset/render') || c === 'scene') return { kind: 'scene', sub: sceneSub(contentType, rel) }
  return undefined
}

function fromDufType(dufType: string, rel: string, name: string): { kind: AssetKind; sub: string; foldable: boolean } | undefined {
  switch (lower(dufType)) {
    case 'wearable': {
      const scope = scopeOf(rel, name)
      if (scope.category === 'characters' || scope.category === 'character') {
        return { ...(anatomyFromTokens(scope.tokens) ?? { kind: 'body' as const, sub: 'Other' }), foldable: false }
      }
      return { ...pathKind(rel, name), foldable: false }
    }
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
      return /\/clothing\/|\/wardrobe\//i.test(rel) ? { kind: 'outfits', sub: '', foldable: false } : { kind: 'scene', sub: sceneSub('', rel), foldable: false }
    case 'preset_light':
      return { kind: 'scene', sub: 'Lights', foldable: false }
    case 'preset_camera':
      return { kind: 'scene', sub: 'Cameras', foldable: false }
    case 'preset_render_settings':
      return { kind: 'scene', sub: 'Render', foldable: false }
    case 'preset_shader':
    case 'preset_properties':
    case 'preset_simulation_settings':
    case 'preset_dform':
      return { kind: 'utilities', sub: '', foldable: false }
    default:
      return undefined
  }
}

export function classify(file: FileInfo): Classified {
  const meta = file.meta
  // a shader preset made for one item is that item's material: FeSoul ships its hair colours as
  // "Preset/Shader/MDL" for the hair alone; DAZ's bare shaders are for "/AnySurface"
  const forItem = (meta?.compatibilities ?? []).length > 0 && !(meta?.compatibilities ?? []).some((c) => lower(c).trim() === '/anysurface')
  const contentType = forItem && lower(meta?.contentType ?? '').startsWith('preset/shader') ? 'Preset/Materials' : (meta?.contentType ?? '')
  const categories = meta?.categories ?? []
  const bases = (meta?.compatibilityBase ? [meta.compatibilityBase] : []).map(compatKey).filter(Boolean)
  const compat = (meta?.compatibilities ?? []).map(compatKey).filter(Boolean)
  const product = lower(meta?.product ?? '').trim()
  const folders = targetOf(file.duf).folders
  const blank = { bases, compat, product, folders }
  // a product's metadata that calls a wearable loading its own geometry a material preset is wrong
  // (the dForce Sophisticated Collar Dress): the file is what it loads
  const mislabelled = isMaterial(contentType, '') && lower(file.duf?.ty ?? '') === 'wearable' && folders.length > 0
  const dufType = mislabelled ? 'wearable' : file.dufType ?? file.duf?.ty ?? ''

  if (utilityName(file.name, file) || utilityKind(contentType) || utilityCategory(categories)) {
    return { ...blank, kind: 'utilities', sub: lower(contentType).includes('shader') ? 'Shaders' : '', isUtility: true, foldable: false, source: 'utility' }
  }

  // an installed Skyrim mod's mesh (skyrim.rs) is clothing: its tab from its name, else its folders
  if (/\.nif$/i.test(file.rel)) {
    const named = new Set<string>()
    addWords(named, file.name)
    const slot = clothingFromTokens(named)
    return { ...blank, ...(slot.kind === 'outfits' ? clothingFromTokens(scopeOf(file.rel, file.name).tokens) : slot), isUtility: false, foldable: false, source: 'path' }
  }

  const typed = kindFromType(contentType, categories, file.rel, file.name)
  if (typed) return { ...blank, ...typed, isUtility: typed.kind === 'utilities', foldable: false, source: 'dsx' }


  if (!mislabelled && isMaterial(contentType, dufType)) {
    const cats = categories.map(lower)
    // a wardrobe, accessory or hair material stays with that piece whatever its surfaces are named
    const wardrobe = cats.some((c) => c.includes('/wardrobe') || c.includes('/accessories'))
    const figure = wardrobe || cats.some((c) => c.includes('/hair')) ? '' : figureMaterialSub(file.duf)
    if (figure) {
      // nails, lips and eyes by the surfaces; makeup and tattoos by the name, which the surfaces can't tell from skin
      const sub = figure === 'Skin' ? skinSub(categories, file.rel, file.name) || 'Skin' : figure
      return { ...blank, kind: 'skin', sub, isUtility: false, foldable: false, source: 'surfaces' }
    }
    const slot = materialFromPath(file.rel, file.name)
    if (slot.kind === 'accessories') return { ...blank, kind: 'accessories', sub: 'Colors', isUtility: false, foldable: true, source: 'path' }
    if (cats.some((c) => c.includes('/hair')) || lower(file.rel).includes('/hair/') || slot.kind === 'hair') return { ...blank, kind: 'hair', sub: 'Colors', isUtility: false, foldable: true, source: 'path' }
    const skin = skinSub(categories, file.rel, file.name)
    if (skin && !wardrobe) return { ...blank, kind: 'skin', sub: skin, isUtility: false, foldable: false, source: 'path' }
    return { ...blank, kind: slot.kind === 'skin' ? 'other' : slot.kind, sub: 'Colors', isUtility: false, foldable: true, source: 'path' }
  }

  const declaredType = mislabelled ? dufType : file.dufType
  const declared = declaredType ? fromDufType(declaredType, file.rel, file.name) : undefined
  const fromFile: Classified = declared
    ? { ...blank, ...declared, isUtility: declared.kind === 'utilities', source: 'duf' }
    : { ...blank, ...pathKind(file.rel, file.name), isUtility: false, foldable: false, source: 'path' }
  // what its vendor wrote into the asset it loads settles a loadable the name and folders leave in
  // a catch-all tab; a name that says "Shorts" or "Tiara" is surer than a vendor's generic type
  const presented = !contentType ? presentedKind(file, categories) : undefined
  if (presented && (fromFile.kind === 'outfits' || fromFile.kind === 'other')) {
    return { ...blank, ...presented, isUtility: presented.kind === 'utilities', foldable: false, source: 'dsf' }
  }
  // a wearable that loads several items is an outfit, whatever its folders are called
  if (fromFile.kind === 'other' && lower(dufType) === 'wearable' && folders.length > 1) return { ...fromFile, kind: 'outfits', sub: '', source: 'duf' }
  return fromFile
}

/**
 * The tab the presentation of the asset a loadable loads gives it. Only for a loadable of one
 * item: an "!All" preset or a scene subset loads several, and the one it names most is just one
 * of them. A wearable's asset saved as a figure ("Actor") says nothing about what it is worn as.
 */
function presentedKind(file: FileInfo, categories: string[]): Slot | undefined {
  const ty = file.dsf?.ty ?? ''
  if (!ty || targetOf(file.duf).folders.length > 1) return undefined
  if (lower(file.dufType ?? file.duf?.ty ?? '') === 'wearable' && lower(ty).startsWith('actor')) return undefined
  return kindFromType(ty, categories, file.rel, file.name)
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
  const byFolder = new Map<string, number[]>()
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
    for (const f of c.folders) {
      const list = byFolder.get(f) ?? []
      list.push(i)
      byFolder.set(f, list)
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
      const parent = byFolderLink(i, cls, byFolder) ?? parentOf(i, files, cls, byBase, outfitsOf, piecesIn)
      if (parent !== undefined) placement.parent = parent
    }
    return placement
  })
}

/**
 * The piece whose item folder the color refers to. Of several, the one that covers the most of the
 * color's folders, then the one with the fewest folders of its own (the boots, not the outfit
 * preset that loads them). Undefined when that leaves more than one.
 */
function byFolderLink(i: number, cls: Classified[], byFolder: Map<string, number[]>): number | undefined {
  const cover = new Map<number, number>()
  for (const f of cls[i].folders) for (const idx of byFolder.get(f) ?? []) cover.set(idx, (cover.get(idx) ?? 0) + 1)
  if (!cover.size) return undefined
  const best = Math.max(...cover.values())
  let top = [...cover.keys()].filter((idx) => cover.get(idx) === best)
  const fewest = Math.min(...top.map((idx) => cls[idx].folders.length))
  top = top.filter((idx) => cls[idx].folders.length === fewest)
  return top.length === 1 ? top[0] : undefined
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
