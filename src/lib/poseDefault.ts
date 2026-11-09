// The default pose, as DAZ Studio's Zero Figure Pose: every bone straight (rotations and moves 0,
// scales 1), each within its limits. The figure's root bone (the pose topic's "Figure" group) keeps
// what it has, so the figure stays where it stands. Unlike the Pose tab's Reset, which goes back to
// the pose the figure loaded with: a character or scene file can load it posed.

interface Axis {
  kind: 'rotation' | 'translation' | 'scale'
  min: number
  max: number
  value: number
}

interface Bone {
  group: string
  axes: Record<string, Axis>
}

/** pose.set's values for the default pose ("bone/kind/axis"): only those that differ from it now. */
export function defaultPose(bones: Record<string, Bone>): Record<string, number> {
  const out: Record<string, number> = {}
  for (const [id, b] of Object.entries(bones)) {
    if (b.group === 'Figure') continue
    for (const [key, a] of Object.entries(b.axes)) {
      const straight = Math.min(a.max, Math.max(a.min, a.kind === 'scale' ? 1 : 0))
      if (Math.abs(a.value - straight) > 1e-6) out[`${id}/${key}`] = straight
    }
  }
  return out
}
