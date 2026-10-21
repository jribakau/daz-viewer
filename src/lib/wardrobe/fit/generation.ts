// Which Genesis figure an asset was built for. The library path is the reliable signal;
// bone names cover a file whose path never says, and a conform-target URL covers a wearable
// that points at the figure it was fitted to.

export type Generation = 'g2' | 'g3' | 'g8' | 'g8.1' | 'g9'

export const GENERATION_LABEL: Record<Generation, string> = {
  g2: 'Genesis 2',
  g3: 'Genesis 3',
  g8: 'Genesis 8',
  'g8.1': 'Genesis 8.1',
  g9: 'Genesis 9',
}

/** Genesis 3, 8 and 8.1 share a polygon topology, so a vertex index on one is the same point on the others. */
export function sameTopology(a: Generation, b: Generation): boolean {
  const family = (g: Generation) => g === 'g3' || g === 'g8' || g === 'g8.1'
  return family(a) && family(b)
}

/** Genesis 8 and 8.1 share a skeleton and a mesh: an outfit for one needs no fitting on the other. */
export function sameRig(a: Generation, b: Generation): boolean {
  const g8 = (g: Generation) => g === 'g8' || g === 'g8.1'
  return a === b || (g8(a) && g8(b))
}

/** The generation named by a library path or asset URL, or null when it names none. */
export function generationFromPath(path: string | null | undefined): Generation | null {
  if (!path) return null
  const s = path.replace(/%20/g, ' ').toLowerCase()
  if (/genesis\s*8\s*\.\s*1|genesis\s*8_1|genesis8_1|8_1/.test(s)) return 'g8.1'
  if (/genesis\s*9\b|genesis9/.test(s)) return 'g9'
  if (/genesis\s*8\b|genesis8/.test(s)) return 'g8'
  if (/genesis\s*3\b|genesis3/.test(s)) return 'g3'
  if (/genesis\s*2\b|genesis2/.test(s)) return 'g2'
  return null
}

/**
 * The generation a skeleton was built for, from bone names alone. Underscored side prefixes
 * (`l_thigh`) are Genesis 9, whose twist helpers would otherwise read as Genesis 8. A heel bone
 * is Genesis 3; bend/twist splits are Genesis 8 (8.1 shares its skeleton); a bare `lThigh` is
 * Genesis 2.
 */
export function generationFromBones(names: Iterable<string>): Generation | null {
  let bend = false
  let heel = false
  let underscored = false
  let plainThigh = false
  for (const name of names) {
    const n = name.toLowerCase()
    if (/^[lr]_(thigh|shin|foot|upperarm|forearm|hand)/.test(n)) underscored = true
    if (/^[lr]heel$/.test(n)) heel = true
    if (/^[lr](thigh|shldr|forearm)(bend|twist)$/.test(n)) bend = true
    if (/^[lr]thigh$/.test(n)) plainThigh = true
  }
  if (underscored) return 'g9'
  if (heel) return 'g3'
  if (bend) return 'g8'
  if (plainThigh) return 'g2'
  return null
}

/** Path, then the conform-target URL, then the skeleton. */
export function identifyGeneration(opts: { path?: string | null; bones?: Iterable<string>; conformTarget?: string | null }): Generation | null {
  return generationFromPath(opts.path) ?? generationFromPath(opts.conformTarget) ?? (opts.bones ? generationFromBones(opts.bones) : null)
}

/** A URL in the wearable that names the figure it was authored on, or null. */
export function conformTargetOf(doc: { scene?: { nodes?: { url?: string; extra?: { conform_target?: string; channels?: { id?: string; name?: string; current_value?: unknown }[] }[] }[] }; node_library?: { url?: string; extra?: { conform_target?: string; channels?: { id?: string; name?: string; current_value?: unknown }[] }[] }[]; asset_info?: { id?: string } } | null): string | null {
  if (!doc) return null
  const blobs: string[] = []
  if (typeof doc.asset_info?.id === 'string') blobs.push(doc.asset_info.id)
  for (const n of [...(doc.scene?.nodes ?? []), ...(doc.node_library ?? [])]) {
    if (typeof n?.url === 'string') blobs.push(n.url)
    for (const e of n?.extra ?? []) {
      if (typeof e?.conform_target === 'string') blobs.push(e.conform_target)
      for (const c of e?.channels ?? []) {
        const id = String(c?.id ?? c?.name ?? '')
        if (/conform/i.test(id) && typeof c?.current_value === 'string') blobs.push(c.current_value)
      }
    }
  }
  return blobs.find((s) => generationFromPath(s)) ?? null
}

/** Female or male, when the path says. Base meshes differ; the rig does not. */
export function genderHint(path: string | null | undefined): 'female' | 'male' | null {
  if (!path) return null
  const s = path.toLowerCase()
  if (/female/.test(s)) return 'female'
  if (/male/.test(s)) return 'male'
  return null
}
