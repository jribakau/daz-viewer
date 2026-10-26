// A garment surface's maps in the Clothes tab: the five slots a map can be swapped in (base colour,
// cutout, normal, bump, roughness), each one's row as the materials topic lists it (a map, one an
// edit removed, or none), the `material.set` values that replace, remove or restore it, and the
// surface's UV transform (tiles, offset, rotation) laid over all of its maps.

import type { MaterialItem, MaterialValues, TextureEntry } from './native/materials'

/** The images a map can be made from: what the Rust shell's `import_texture` and the cooker read. */
export const TEXTURE_EXTENSIONS = ['png', 'jpg', 'jpeg', 'tif', 'tiff', 'bmp', 'tga', 'webp']

export type SlotKey = 'base' | 'opacity' | 'normal' | 'bump' | 'roughness'
export type MapKey = 'baseMap' | 'opacityMap' | 'normalMap' | 'bumpMap' | 'roughnessMap'

export interface TextureSlot {
  key: SlotKey
  /** As the renderer labels the slot's entry. */
  label: string
  /** The `material.set` value that swaps it. */
  value: MapKey
  /** What the map does, for a tooltip. */
  title: string
}

export const SLOTS: TextureSlot[] = [
  { key: 'base', label: 'Base colour', value: 'baseMap', title: 'The colour and pattern' },
  { key: 'opacity', label: 'Cutout', value: 'opacityMap', title: 'Where the surface is there (white) and where it is cut away (black): lace, mesh, frayed edges' },
  { key: 'normal', label: 'Normal', value: 'normalMap', title: 'Fine relief as a tangent-space normal map (DirectX style, as DAZ maps are)' },
  { key: 'bump', label: 'Bump', value: 'bumpMap', title: 'Fine relief as a height map: lighter is raised' },
  { key: 'roughness', label: 'Roughness', value: 'roughnessMap', title: 'Where the surface is matte (white) and where it shines (black)' },
]

export const MAP_KEYS: MapKey[] = SLOTS.map((s) => s.value)

export interface SlotRow {
  /** The slot it swaps; null for a map that can't be swapped here (translucency, detail...). */
  slot: TextureSlot | null
  label: string
  /** 'map' shows one, 'removed' an edit took it away, 'empty' the surface has none in that slot. */
  state: 'map' | 'removed' | 'empty'
  file: string
  /** The map's library path; '' without one. */
  rel: string
  /** The slot was changed: Restore takes it back to the surface's own. */
  edited: boolean
}

/**
 * A surface's map rows: the five swappable slots in order, each with the topic's entry for it or
 * empty, then the surface's other maps as they are.
 */
export function slotRows(item: Pick<MaterialItem, 'textures' | 'edited'>): SlotRow[] {
  const entries = item.textures ?? []
  const rows: SlotRow[] = SLOTS.map((slot) => {
    const e = entries.find((t) => t.slot === slot.key)
    const edited = e?.edited ?? item.edited.includes(slot.value)
    if (!e) return { slot, label: slot.label, state: 'empty', file: '', rel: '', edited }
    const rel = e.rel ?? ''
    return { slot, label: e.label || slot.label, state: e.rel === '' ? 'removed' : 'map', file: fileName(e.file), rel, edited }
  })
  const swappable = new Set<string>(SLOTS.map((s) => s.key))
  for (const e of entries.filter((t: TextureEntry) => !t.slot || !swappable.has(t.slot)))
    rows.push({ slot: null, label: e.label, state: e.rel === '' ? 'removed' : 'map', file: fileName(e.file), rel: e.rel ?? '', edited: !!e.edited })
  return rows
}

/** A map's file name as people wrote it: the renderer sends it percent-encoded, as DSON paths are ("My%20Shop.png"). */
export function fileName(file: string): string {
  try {
    return decodeURIComponent(file)
  } catch {
    return file
  }
}

/** `material.set` values putting the map at library path `rel` in a slot. */
export const replaceValues = (slot: TextureSlot, rel: string) => ({ [slot.value]: rel })
/** Values taking the slot's map away: the surface goes without one. */
export const removeValues = (slot: TextureSlot) => ({ [slot.value]: '' })
/** Values dropping the slot's edit: the surface's own map again. */
export const restoreValues = (slot: TextureSlot) => ({ [slot.value]: null })

// ---- the UV transform

export const UV_KEYS = ['uvScaleU', 'uvScaleV', 'uvOffsetU', 'uvOffsetV', 'uvRotation'] as const
export type UvKey = (typeof UV_KEYS)[number]
export type Uv = Record<UvKey, number>

/** No change: the surface's own tiling, no offset, no turn. */
export const UV_DEFAULTS: Uv = { uvScaleU: 1, uvScaleV: 1, uvOffsetU: 0, uvOffsetV: 0, uvRotation: 0 }

/** A surface's UV transform, its defaults where the topic has none (a patch drops nulls). */
export function uvOf(values: Partial<MaterialValues>): Uv {
  const v = values as Partial<Record<UvKey, unknown>>
  return Object.fromEntries(UV_KEYS.map((k) => [k, typeof v[k] === 'number' && Number.isFinite(v[k]) ? v[k] : UV_DEFAULTS[k]])) as Uv
}

const near = (a: number, b: number) => Math.abs(a - b) < 1e-4

export const isDefaultUv = (uv: Uv) => UV_KEYS.every((k) => near(uv[k], UV_DEFAULTS[k]))

/** Values putting the UV transform back to the surface's own. */
export const uvResetValues = (): Record<UvKey, null> => Object.fromEntries(UV_KEYS.map((k) => [k, null])) as Record<UvKey, null>

/** The tiles across (`u`) or down: with `square`, both go to the value, so the tiles keep their shape. */
export function tileValues(axis: 'u' | 'v', value: number, square: boolean): Partial<Record<UvKey, number>> {
  if (square) return { uvScaleU: value, uvScaleV: value }
  return axis === 'u' ? { uvScaleU: value } : { uvScaleV: value }
}

/** Tiles across and down are the same. */
export const isSquare = (uv: Uv) => near(uv.uvScaleU, uv.uvScaleV)

// ---- sizes

/** A file's size as the panels say it: "5.3 MB", "340 KB". */
export function bytesText(bytes: number): string {
  if (bytes >= 1e9) return `${(bytes / 1e9).toFixed(1)} GB`
  if (bytes >= 1e6) return `${(bytes / 1e6).toFixed(1)} MB`
  if (bytes >= 1e3) return `${Math.round(bytes / 1e3)} KB`
  return `${bytes} B`
}

/** "2048×2048 · 5.3 MB". */
export const sizeText = (info: { width: number; height: number; bytes: number }) => `${info.width}×${info.height} · ${bytesText(info.bytes)}`
