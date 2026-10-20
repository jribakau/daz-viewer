// Base figures most DAZ content is built on, and the free product that installs each one.
// Characters, clothing and hair reference these files instead of shipping their own mesh.

const BASES: { folder: RegExp; figure: string; product: string }[] = [
  { folder: /^data\/daz 3d\/genesis 9\/base\//i, figure: 'Genesis 9', product: 'Genesis 9 Starter Essentials' },
  { folder: /^data\/daz 3d\/genesis 8\/(female|male) 8_1\//i, figure: 'Genesis 8.1', product: 'Genesis 8.1 Starter Essentials' },
  { folder: /^data\/daz 3d\/genesis 8\/(female|male)( eyelashes)?\//i, figure: 'Genesis 8', product: 'Genesis 8 Starter Essentials' },
  { folder: /^data\/daz 3d\/genesis 3\/(female|male)( eyelashes)?\//i, figure: 'Genesis 3', product: 'Genesis 3 Starter Essentials' },
  { folder: /^data\/daz 3d\/genesis 2\/(female|male)\//i, figure: 'Genesis 2', product: 'Genesis 2 Starter Essentials' },
]

/**
 * What the Starter Essentials put in a figure folder: the figure's own .dsf (mesh and skeleton),
 * DAZ's UV sets, and DAZ's base morphs. Other morphs in the same folder come from other products.
 */
const BASE_CONTENT = /^([^/]+\.dsf|uv sets\/daz 3d\/[^/]+\/[^/]+|morphs\/daz 3d\/base[^/]*\/[^/]+)$/i

function match(file: string) {
  const rel = file.replace(/^\/+/, '')
  for (const b of BASES) {
    const m = rel.match(b.folder)
    if (m && BASE_CONTENT.test(rel.slice(m[0].length))) return { base: b, rest: rel.slice(m[0].length) }
  }
  return null
}

/** The figure and product that ship `file`, when it is part of a base figure. */
export function baseProductFor(file: string): { figure: string; product: string } | null {
  const hit = match(file)
  return hit ? { figure: hit.base.figure, product: hit.base.product } : null
}

/** True for the base figure's own .dsf (mesh and skeleton), not its morphs or UV sets. */
export function isBaseFigureFile(file: string): boolean {
  return !!match(file)?.rest.match(/^[^/]+\.dsf$/i)
}

/** The products that would supply the missing files, or [] when none are known. */
export function productsFor(files: Iterable<string>): string[] {
  const out = new Set<string>()
  for (const f of files) {
    const p = baseProductFor(f)
    if (p) out.add(p.product)
  }
  return [...out]
}
