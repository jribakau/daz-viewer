// A part of a prop selected by itself: a set's lamp, road or window, clicked in the viewport (a click
// on a set selects the part it hits) or picked in the Scene tab's Nodes list. The keys that act on
// the selection then act on the part, as `node.set` does, not on the whole set.

import type { Vec3 } from './props'

export interface Part {
  prop: string
  node: number
  name: string
  /** shown, as the selection topic's state has it */
  visible: boolean
  /** whether node.set moves it: a posed bone or a skinned mesh goes where its pose says */
  moves: boolean
  /** where it is in what it hangs from, in metres */
  t: Vec3
}

/**
 * The part the selection topic names, or null: a whole prop, several props, or a node the Scene tab
 * can't change (a bone, a worn item's, which come without a `state`).
 */
export function partOf(selection: unknown, selectedCount: number): Part | null {
  const s = (selection ?? {}) as { prop?: unknown; node?: unknown; name?: unknown; state?: { visible?: unknown; moves?: unknown; t?: unknown } | null }
  if (typeof s.prop !== 'string' || typeof s.node !== 'number' || !s.state || selectedCount > 1) return null
  const t = Array.isArray(s.state.t) && s.state.t.length === 3 ? (s.state.t.map(Number) as Vec3) : ([0, 0, 0] as Vec3)
  return { prop: s.prop, node: s.node, name: typeof s.name === 'string' && s.name ? s.name : 'the part', visible: s.state.visible !== false, moves: s.state.moves === true, t }
}

/** A nudge of a part along an axis of what it hangs from: where it goes, or null for one that doesn't move. */
export function nudgedPart(part: Part, axis: 0 | 1 | 2, by: number): Vec3 | null {
  if (!part.moves) return null
  const t = [...part.t] as Vec3
  t[axis] += by
  return t
}
