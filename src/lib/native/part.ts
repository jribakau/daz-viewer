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
  /** the camera looks through it (node.set's offCamera) */
  offCamera: boolean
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
  const s = (selection ?? {}) as { prop?: unknown; node?: unknown; name?: unknown; state?: { visible?: unknown; offCamera?: unknown; moves?: unknown; t?: unknown } | null }
  if (typeof s.prop !== 'string' || typeof s.node !== 'number' || !s.state || selectedCount > 1) return null
  const t = Array.isArray(s.state.t) && s.state.t.length === 3 ? (s.state.t.map(Number) as Vec3) : ([0, 0, 0] as Vec3)
  return { prop: s.prop, node: s.node, name: typeof s.name === 'string' && s.name ? s.name : 'the part', visible: s.state.visible !== false, offCamera: s.state.offCamera === true, moves: s.state.moves === true, t }
}

/** A node of a prop the camera looks through: what "nodes/<prop>" marks `offCamera`. */
export interface OffCameraNode {
  prop: string
  node: number
}

/**
 * Every node hidden from the camera alone, from the "nodes/<prop>" topics: what Show everything to the
 * camera puts back. A topic of a prop that is gone, or a node entry that is not a number, is left out.
 */
export function offCameraNodes(topics: Iterable<[string, unknown]>, propIds: ReadonlySet<string>): OffCameraNode[] {
  const out: OffCameraNode[] = []
  for (const [topic, value] of topics) {
    if (!topic.startsWith('nodes/')) continue
    const prop = topic.slice('nodes/'.length)
    const nodes = (value as { nodes?: Record<string, { offCamera?: unknown }> } | null | undefined)?.nodes
    if (!propIds.has(prop) || !nodes || typeof nodes !== 'object') continue
    for (const [id, n] of Object.entries(nodes)) if (/^\d+$/.test(id) && n?.offCamera === true) out.push({ prop, node: Number(id) })
  }
  return out
}

/** A nudge of a part along an axis of what it hangs from: where it goes, or null for one that doesn't move. */
export function nudgedPart(part: Part, axis: 0 | 1 | 2, by: number): Vec3 | null {
  if (!part.moves) return null
  const t = [...part.t] as Vec3
  t[axis] += by
  return t
}
