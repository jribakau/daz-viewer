// One-click looks for a prop's or a garment's surface in the Material tab: Matte, Satin, Glossy,
// Leather, Latex, Velvet, Metal, Brushed (metal), Glass. Each sets the physical values together, as
// `material.set` values, and the sliders fine-tune from there. A value a look leaves out goes back
// to the surface's own (null), so one look never keeps another's opacity, coat or sheen.
//
// Metal and Brushed can be a named metal (METALS): what it reflects head-on and how it dims and shifts
// toward its edges, as measured (the renderer's figure/materials/metals.cpp, `material.set`'s `metal`).

export interface Look {
  key: string
  label: string
  title: string
  values: Partial<Record<LookKey, number | string>>
}

/** What a look sets. */
export const LOOK_KEYS = ['roughness', 'metalness', 'specular', 'clearcoat', 'clearcoatRoughness', 'opacity', 'alphaMode', 'sheenColor', 'sheenRoughness'] as const
export type LookKey = (typeof LOOK_KEYS)[number]

const plain = { metalness: 0, clearcoat: 0 }

export const LOOKS: Look[] = [
  { key: 'matte', label: 'Matte', title: 'Rough, no shine: cotton, chalk, unfinished wood', values: { ...plain, roughness: 0.9, specular: 0.3 } },
  { key: 'satin', label: 'Satin', title: 'A soft sheen: satin, silk, eggshell paint', values: { ...plain, roughness: 0.45, specular: 0.5 } },
  { key: 'glossy', label: 'Glossy', title: 'A clear coat over the colour: lacquer, polished plastic', values: { metalness: 0, roughness: 0.3, specular: 0.5, clearcoat: 0.8, clearcoatRoughness: 0.05 } },
  { key: 'leather', label: 'Leather', title: 'Supple, a soft coat', values: { metalness: 0, roughness: 0.5, specular: 0.5, clearcoat: 0.3, clearcoatRoughness: 0.35 } },
  { key: 'latex', label: 'Latex', title: 'Tight, wet-look highlights', values: { metalness: 0, roughness: 0.15, specular: 0.6, clearcoat: 1, clearcoatRoughness: 0.02 } },
  // the sheen is the pale rim velvet's pile catches at grazing angles; lowercase, as the renderer publishes colours
  { key: 'velvet', label: 'Velvet', title: 'Deep and soft, a pale sheen at the edges', values: { ...plain, roughness: 1, specular: 0.1, sheenColor: '#cccccc', sheenRoughness: 0.35 } },
  { key: 'metal', label: 'Metal', title: 'Polished metal tinted by the base colour, or one of the metals below', values: { metalness: 1, roughness: 0.2, specular: 0.5, clearcoat: 0 } },
  { key: 'brushed', label: 'Brushed', title: 'Brushed or satin metal, tinted by the base colour or one of the metals below', values: { metalness: 1, roughness: 0.45, specular: 0.5, clearcoat: 0 } },
  { key: 'glass', label: 'Glass', title: 'See-through and smooth', values: { ...plain, roughness: 0.02, specular: 1, opacity: 0.15, alphaMode: 'blend' } },
]

/** The looks a named metal goes with: another look takes the metal off. */
export const METAL_LOOKS = ['metal', 'brushed']

/** A look as `material.set` values: its own, null for every other value a look sets, and no named metal unless it is a metal's. */
export function lookValues(look: Look): Record<string, number | string | null> {
  const values: Record<string, number | string | null> = Object.fromEntries(LOOK_KEYS.map((k) => [k, look.values[k] ?? null]))
  if (!METAL_LOOKS.includes(look.key)) values.metal = null
  return values
}

/**
 * The look a surface has: the one whose values it shows (edited, as `edited` lists) and none other
 * a look sets; null when it has none of them. A named metal doesn't count: it is Metal's or Brushed's.
 */
export function lookOf(values: { [K in LookKey]?: unknown }, edited: string[]): string | null {
  const near = (a: unknown, b: unknown) => (typeof a === 'number' && typeof b === 'number' ? Math.abs(a - b) < 0.005 : a === b)
  for (const look of LOOKS) {
    const ok = LOOK_KEYS.every((k) => (look.values[k] === undefined ? !edited.includes(k) : edited.includes(k) && near(values[k], look.values[k])))
    if (ok) return look.key
  }
  return null
}

export interface Metal {
  key: string
  label: string
  title: string
  /** Its colour head-on ('#rrggbb', sRGB), as the renderer's table measures it: the chip's swatch. */
  color: string
}

/**
 * The named metals, in the renderer's order. Each is its measured colour, where the surface's colour is
 * neither edited nor a map's, and its measured edge: real metals reflect less toward grazing than the
 * plain metal does, the dark ones by up to a quarter, and gold and copper shift hue there.
 */
export const METALS: Metal[] = [
  { key: 'gold', label: 'Gold', title: 'Gold as measured: warm yellow, whitening toward its edges', color: '#ffdea3' },
  { key: 'silver', label: 'Silver', title: 'Silver as measured: the brightest white metal, the same to its edges', color: '#fefdfc' },
  { key: 'copper', label: 'Copper', title: 'Copper as measured: rosy orange, keeping more of its colour toward its edges', color: '#f6cfbf' },
  { key: 'brass', label: 'Brass', title: 'Brass as measured (70% copper, 30% zinc): pale yellow, a little dimmer toward its edges', color: '#f4e5ad' },
  { key: 'aluminium', label: 'Aluminium', title: 'Aluminium as measured: bright and cool, dimmer toward its edges', color: '#f4f5f6' },
  { key: 'chrome', label: 'Chrome', title: 'Chrome as measured: a grey mirror, dimmer still toward its edges', color: '#c4c5c4' },
  { key: 'iron', label: 'Iron', title: 'Iron as measured, for steel too: a warm grey mirror, dimmer toward its edges', color: '#c0beba' },
  { key: 'titanium', label: 'Titanium', title: 'Titanium as measured: a warm grey, dimmer toward its edges', color: '#cec8c2' },
]

/**
 * A named metal as `material.set` values: the metal, and the colour back to the surface's own so the
 * metal's shows (a map keeps its own); none takes the metal off and leaves the colour.
 */
export function metalValues(metal: Metal | null): Record<string, string | null> {
  return metal ? { metal: metal.key, color: null } : { metal: null }
}

/** The named metal a surface is: its edited `metal` when that is one of ours; null for none. */
export function metalOf(values: { metal?: unknown }, edited: string[]): string | null {
  if (!edited.includes('metal') || typeof values.metal !== 'string') return null
  return METALS.find((m) => m.key === values.metal)?.key ?? null
}
