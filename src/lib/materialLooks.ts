// One-click looks for a prop's or a garment's surface in the Material tab: Matte, Satin, Glossy,
// Leather, Latex, Velvet, Metal, Brushed (metal), Glass. Each sets the physical values together, as
// `material.set` values, and the sliders fine-tune from there. A value a look leaves out goes back
// to the surface's own (null), so one look never keeps another's opacity, coat or sheen.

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
  { key: 'metal', label: 'Metal', title: 'Polished metal tinted by the base colour', values: { metalness: 1, roughness: 0.2, specular: 0.5, clearcoat: 0 } },
  { key: 'brushed', label: 'Brushed', title: 'Brushed or satin metal', values: { metalness: 1, roughness: 0.45, specular: 0.5, clearcoat: 0 } },
  { key: 'glass', label: 'Glass', title: 'See-through and smooth', values: { ...plain, roughness: 0.02, specular: 1, opacity: 0.15, alphaMode: 'blend' } },
]

/** A look as `material.set` values: its own, and null for every other value a look sets. */
export function lookValues(look: Look): Record<LookKey, number | string | null> {
  return Object.fromEntries(LOOK_KEYS.map((k) => [k, look.values[k] ?? null])) as Record<LookKey, number | string | null>
}

/**
 * The look a surface has: the one whose values it shows (edited, as `edited` lists) and none other
 * a look sets; null when it has none of them.
 */
export function lookOf(values: { [K in LookKey]?: unknown }, edited: string[]): string | null {
  const near = (a: unknown, b: unknown) => (typeof a === 'number' && typeof b === 'number' ? Math.abs(a - b) < 0.005 : a === b)
  for (const look of LOOKS) {
    const ok = LOOK_KEYS.every((k) => (look.values[k] === undefined ? !edited.includes(k) : edited.includes(k) && near(values[k], look.values[k])))
    if (ok) return look.key
  }
  return null
}
