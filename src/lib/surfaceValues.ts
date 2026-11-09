// The values of a surface the Material and Wardrobe tabs edit (SurfaceValues.svelte), as data: which
// section each is in, how it is edited, when it can matter and what its number means. What the
// renderer lets a surface do comes from its item (fibre, ribbon, colorUnused, coatRole, mapped), so a
// shader's rules stay on that side. A row with an edit always shows, or its edit couldn't be taken off.

import { LIGHT_SWATCHES, type Swatch } from './color'
import type { MaterialItem, MaterialValues } from './native/materials'

export type ValueSection = 'surface' | 'highlights' | 'opacity' | 'glow'
export type ValueKey = 'color' | 'roughness' | 'metalness' | 'normalStrength' | 'bumpStrength' | 'microDetail' | 'sweat' | 'specular' | 'clearcoat' | 'clearcoatRoughness' | 'sheenColor' | 'sheenRoughness' | 'opacity' | 'alphaMode' | 'doubleSided' | 'emissive' | 'emissiveIntensity'

interface Common {
  key: ValueKey
  section: ValueSection
  label: string | ((item: MaterialItem) => string)
  /** What the tooltip says; a map's factor and a bake add to it. */
  title?: (item: MaterialItem) => string | undefined
  /** When it can matter on this surface. Without it, always. */
  shows?: (item: MaterialItem) => boolean
  /** Other values its way back to the surface's own also takes off. */
  resetsAlso?: ValueKey[]
}
export interface SliderDef extends Common {
  control: 'slider'
  max?: number
  step?: number
  digits?: number
  /** A surface already past `max` keeps a range that reaches it. */
  grows?: boolean
}
export interface ColorDef extends Common {
  control: 'color'
  start?: string
  swatches?: Swatch[]
  swatchesLabel?: string
}
export interface SelectDef extends Common {
  control: 'select'
  options: { value: string; label: string }[]
}
export interface SwitchDef extends Common {
  control: 'switch'
}
export type ValueDef = SliderDef | ColorDef | SelectDef | SwitchDef

const isBlack = (c: string | null | undefined) => !c || c === '#000000'
const present = (v: unknown) => v !== undefined && v !== null
const hasBoth = (v: MaterialValues) => present(v.normalStrength) && present(v.bumpStrength)
// a figure's skin, eyes, hair and the rest aren't metal unless the file says so
const metalMatters = (i: MaterialItem) => !i.fibre && (i.kind === 'other' || i.values.metalness > 0)
const coatMatters = (i: MaterialItem) => !i.fibre && (!['eye', 'cornea'].includes(i.kind) || i.values.clearcoat > 0)

export const SURFACE_VALUES: ValueDef[] = [
  {
    key: 'color',
    section: 'surface',
    control: 'color',
    label: 'Base color',
    // strand hair takes its colour from the Tint
    shows: (i) => !i.colorUnused && !i.fibre,
    title: (i) => (i.mapped?.includes('color') ? 'Tints the base map: white leaves the map as painted' : undefined),
  },
  { key: 'roughness', section: 'surface', control: 'slider', label: 'Roughness', title: (i) => (i.fibre ? "How far the strand's highlight spreads" : i.coatRole === 'tight' ? 'The broad highlight: the sharp one has its own below' : undefined) },
  { key: 'metalness', section: 'surface', control: 'slider', label: 'Metalness', shows: metalMatters },
  { key: 'normalStrength', section: 'surface', control: 'slider', label: 'Normal strength', max: 3, shows: (i) => present(i.values.normalStrength), title: (i) => (hasBoth(i.values) ? 'Scales the normal and bump maps together' : undefined) },
  { key: 'bumpStrength', section: 'surface', control: 'slider', label: 'Bump strength', max: 2, shows: (i) => present(i.values.bumpStrength) },
  {
    key: 'microDetail',
    section: 'surface',
    control: 'slider',
    label: 'Micro detail',
    max: 2,
    shows: (i) => present(i.values.microDetail),
    title: () => "Fine creases and pores that break up the skin's highlights. A still shows them; the moving view spreads its highlights as they would, without the pores themselves. Keep detail above 0 lets them past the denoiser",
  },
  {
    key: 'sweat',
    section: 'surface',
    control: 'slider',
    label: 'Sweat',
    shows: (i) => present(i.values.sweat),
    title: () => 'A film of sweat that grows from the forehead, spine and underarms as this rises. Beads of it show in a still, not the moving view. Set it on All surfaces so the body matches',
  },

  {
    key: 'specular',
    section: 'highlights',
    control: 'slider',
    label: 'Specular',
    // a pure metal's reflection comes from its colour alone; a map's dark parts aren't pure metal
    shows: (i) => i.values.metalness < 1 || !!i.mapped?.includes('metalness'),
    title: (i) => (i.coatRole === 'tight' ? 'The broad highlight: the sharp one has its own below. 1 is all this surface reflects, and no more' : 'How much it reflects: 1 is all this surface reflects, and no more'),
  },
  {
    key: 'clearcoat',
    section: 'highlights',
    control: 'slider',
    label: (i) => (i.coatRole === 'tight' ? 'Sharp highlight' : 'Clearcoat'),
    shows: coatMatters,
    title: (i) => (i.coatRole === 'tight' ? "The tighter of the surface's two highlights, as on oily skin. It is part of the surface, not a layer over it" : i.coatRole === 'coat' ? "The file's clear layer over the surface" : 'Adds a clear layer over the surface'),
  },
  {
    key: 'clearcoatRoughness',
    section: 'highlights',
    control: 'slider',
    label: (i) => (i.coatRole === 'tight' ? 'Sharp roughness' : 'Coat roughness'),
    shows: (i) => i.values.clearcoat > 0,
  },
  {
    key: 'sheenColor',
    section: 'highlights',
    control: 'color',
    label: 'Sheen',
    start: '#ffffff',
    resetsAlso: ['sheenRoughness'],
    shows: (i) => i.kind === 'other',
    title: () => 'A soft rim of light at grazing angles, as velvet, satin and brushed cotton catch it',
  },
  { key: 'sheenRoughness', section: 'highlights', control: 'slider', label: 'Sheen roughness', shows: (i) => i.kind === 'other' && present(i.values.sheenColor) },

  { key: 'opacity', section: 'opacity', control: 'slider', label: 'Opacity', shows: (i) => !(i.values.alphaMode === 'opaque' && i.edited.includes('alphaMode')) },
  {
    key: 'alphaMode',
    section: 'opacity',
    control: 'select',
    label: 'Alpha mode',
    title: () => 'Cutout is all or nothing at half opacity. Blend keeps soft edges and sheer parts',
    options: [
      { value: 'opaque', label: 'Opaque' },
      { value: 'cutout', label: 'Cutout' },
      { value: 'blend', label: 'Blend' },
    ],
  },
  { key: 'doubleSided', section: 'opacity', control: 'switch', label: 'Double sided', shows: (i) => !i.ribbon },

  { key: 'emissive', section: 'glow', control: 'color', label: 'Emissive', swatches: LIGHT_SWATCHES, swatchesLabel: 'Colour temperature' },
  // a black surface has no light for this to scale
  { key: 'emissiveIntensity', section: 'glow', control: 'slider', label: 'Emissive power', max: 20, digits: 2, grows: true, shows: (i) => !isBlack(i.values.emissive) },
]

const defOf = (key: ValueKey) => SURFACE_VALUES.find((d) => d.key === key)!

/** What a surface's shader is called (the renderer's shaderName). */
export const SHADER_LABELS: Record<string, string> = {
  iray: 'Iray Uber',
  pbrskin: 'PBRSkin',
  dazdefault: 'DAZ Default (3Delight)',
  ubersurface: 'UberSurface (3Delight)',
  aoa: 'AoA Subsurface (3Delight)',
  gltf: 'glTF',
}

export const isEdited = (items: MaterialItem[], key: string) => items.some((i) => i.edited.includes(key))

/** The surfaces edited together don't all show the same for this value. */
export function isMixed(items: MaterialItem[], key: ValueKey): boolean {
  const near = (a: unknown, b: unknown) => (typeof a === 'number' && typeof b === 'number' ? Math.abs(a - b) < 0.005 : (a ?? null) === (b ?? null))
  return items.some((i) => !near(i.values[key], items[0].values[key]))
}

/** The rows of a section for these surfaces: any of them it can matter on, or that has its edit. */
export function rowsOf(items: MaterialItem[], section: ValueSection): ValueDef[] {
  return SURFACE_VALUES.filter((d) => d.section === section && items.some((i) => !d.shows || d.shows(i) || i.edited.includes(d.key)))
}

/** A change to this value cooks a texture on one of the surfaces, so it goes when you let go. */
export function appliesOnRelease(key: ValueKey, items: MaterialItem[]): boolean {
  if (key === 'color') return items.some((i) => i.colorBaked)
  if (key === 'bumpStrength') return items.some((i) => hasBoth(i.values))
  return false
}

/** The value's number multiplies a map on the surface shown, rather than being what it shows. */
export const isFactor = (item: MaterialItem, key: ValueKey) => key !== 'color' && key !== 'emissive' && !!item.mapped?.includes(key)

const MAP_NAMES: Partial<Record<ValueKey, string>> = {
  roughness: 'roughness',
  metalness: 'metal',
  specular: 'specular',
  clearcoat: 'weight',
  clearcoatRoughness: 'roughness',
  opacity: 'cutout',
}

/** The row's tooltip: what it is, that it multiplies a map, that it goes on release, that the surfaces differ. */
export function titleOf(def: ValueDef, item: MaterialItem, items: MaterialItem[]): string | undefined {
  const parts = [def.title?.(item)]
  if (isFactor(item, def.key)) parts.push(`Multiplies the ${MAP_NAMES[def.key]} map: 1 leaves the map as painted`)
  if (appliesOnRelease(def.key, items)) parts.push(def.key === 'color' ? "Baked into the surface's texture: applied when you let go" : 'Baked into the normal map: applied when you let go')
  if (isMixed(items, def.key)) parts.push(`Shows ${item.name}'s value. These surfaces differ: a change sets them all to it`)
  const said = parts.filter(Boolean)
  return said.length ? said.join('. ') : undefined
}

export const labelOf = (def: ValueDef, item: MaterialItem) => (typeof def.label === 'function' ? def.label(item) : def.label)

/** The value back to the surface's own, with what goes along with it. */
export function resetOf(key: ValueKey): Record<string, null> {
  return Object.fromEntries([key, ...(defOf(key).resetsAlso ?? [])].map((k) => [k, null]))
}

/** Every value of the table back to the surface's own, and the named metal off; its maps, tint, tiling and fabric stay. */
export const valuesReset = (): Record<string, null> => Object.fromEntries([...SURFACE_VALUES.map((d) => d.key as string), 'metal'].map((k) => [k, null]))

/**
 * The surfaces an edit of `picked` can go to together: a garment's, whatever their kind, as the
 * Wardrobe tab has them; else one kind of the figure's own (all the skin); else, for a prop, those
 * on the same meshes. By name.
 */
export function surfaceGroup(items: Record<string, MaterialItem>, picked: string | null, garment?: string[] | null): string[] {
  const current = picked ? items[picked] : null
  if (!current) return []
  if (garment?.length) return garment
  return Object.entries(items)
    .filter(([, m]) => (current.kind === 'other' ? m.kind === 'other' && m.meshes.some((x) => current.meshes.includes(x)) : m.kind === current.kind))
    .sort(([, a], [, b]) => a.name.localeCompare(b.name))
    .map(([id]) => id)
}
