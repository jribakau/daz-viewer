// Mirroring a pose left <-> right, as DAZ Studio's mirror tools do: each left bone takes its right
// counterpart's values and the other way round, and a mirror across the figure's YZ plane keeps a
// rotation about X and flips one about Y or Z, and flips a move along X. A bone with no
// counterpart (hip, spine, head) keeps its place and takes the same flips. Channels are named as
// pose.set names them: "bone/kind/axis" (kind rotation, translation or scale; axis x, y, z or
// general).

/** The bone on the other side, by DAZ's names: "l_thigh" <-> "r_thigh" (Genesis 9), "lThighBend"
 * <-> "rThighBend" (Genesis 8 and older); null for a centre bone. */
export function counterpart(bone: string): string | null {
  const g9 = /^([lr])_(.+)$/.exec(bone)
  if (g9) return `${g9[1] === 'l' ? 'r' : 'l'}_${g9[2]}`
  const g8 = /^([lr])([A-Z].*)$/.exec(bone)
  if (g8) return `${g8[1] === 'l' ? 'r' : 'l'}${g8[2]}`
  return null
}

/** A channel's value seen in the mirror. */
export function mirroredValue(kind: string, axis: string, value: number): number {
  if (kind === 'rotation' && (axis === 'y' || axis === 'z')) return value === 0 ? 0 : -value
  if (kind === 'translation' && axis === 'x') return value === 0 ? 0 : -value
  return value
}

/** The mirrored pose: every channel's new value, keyed as the input. A side bone whose counterpart
 * the figure lacks keeps its own channels, flipped. */
export function mirrorPose(values: Record<string, number>): Record<string, number> {
  const out: Record<string, number> = {}
  for (const [key, value] of Object.entries(values)) {
    const a = key.lastIndexOf('/')
    const k = a > 0 ? key.lastIndexOf('/', a - 1) : -1
    if (k <= 0) continue
    const bone = key.slice(0, k)
    const kind = key.slice(k + 1, a)
    const axis = key.slice(a + 1)
    const other = counterpart(bone)
    const target = other !== null && `${other}/${kind}/${axis}` in values ? `${other}/${kind}/${axis}` : key
    out[target] = mirroredValue(kind, axis, value)
  }
  return out
}
