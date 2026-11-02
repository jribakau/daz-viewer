// The built-in fabric details in the Wardrobe tab: a weave (denim's twill, a knit's loops, leather's
// grain...) laid over a garment's surface as a tiled normal and roughness detail. The Rust shell
// makes their maps and previews into the assets library (`ensure_fabrics`); the renderer's fabric
// table (figure/materials/fabric.cpp) knows each key's physical size and relief. As `material.set`
// values: `fabric` (a key), `fabricScale` and `fabricStrength`.

export interface Fabric {
  key: string
  label: string
  title: string
}

/** In the renderer's key order. */
export const FABRICS: Fabric[] = [
  { key: 'denim', label: 'Denim', title: 'A diagonal twill: jeans, denim jackets' },
  { key: 'canvas', label: 'Canvas', title: 'A coarse, even plain weave: bags, sneakers, workwear' },
  { key: 'linen', label: 'Linen', title: 'A plain weave with uneven threads: shirts, summer trousers' },
  { key: 'knit', label: 'Knit', title: 'Rows of loops: jumpers, jersey, socks' },
  { key: 'satin', label: 'Satin', title: 'Long, smooth floats: linings, gowns, lingerie' },
  { key: 'corduroy', label: 'Corduroy', title: 'Raised ribs: trousers, jackets' },
  { key: 'leather', label: 'Leather', title: 'A fine pebbled grain: jackets, boots, bags' },
]

/** Where the Rust shell writes the fabrics' maps, in the assets library. */
export const FABRIC_DIR = '/Runtime/Textures/FigureViewer/Fabrics/v1'

/** A fabric's preview picture (256 px, shaded), a library path. */
export const fabricPreviewRel = (key: string) => `${FABRIC_DIR}/${key}-preview.png`

/** What the fabric detail sets. */
export const FABRIC_KEYS = ['fabric', 'fabricScale', 'fabricStrength'] as const
export type FabricKey = (typeof FABRIC_KEYS)[number]

export const FABRIC_DEFAULTS = { fabricScale: 1, fabricStrength: 1 }

/**
 * A fabric as `material.set` values. Another fabric keeps the scale and strength set; none drops
 * all three, so the surface has no detail of ours.
 */
export function fabricValues(fabric: Fabric | null): Partial<Record<FabricKey, string | null>> {
  return fabric ? { fabric: fabric.key } : { fabric: null, fabricScale: null, fabricStrength: null }
}

/** The fabric a surface has: its edited `fabric` when that is one of ours; null for none. */
export function fabricOf(values: { fabric?: unknown }, edited: string[]): string | null {
  if (!edited.includes('fabric') || typeof values.fabric !== 'string') return null
  return FABRICS.find((f) => f.key === values.fabric)?.key ?? null
}
