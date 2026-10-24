// The morph panel's list as flat rows, so a long list renders only what is in view (virtualGrid.ts,
// one column): a group's heading, then its sliders. A figure has thousands of morphs.

/** A morph dial as the renderer's morphs topic lists it. */
export interface MorphChannel {
  name: string
  label: string
  group: string
  value: number
  min: number
  max: number
  /** Driven by something else (joint correctives follow bone rotations); not shown as a dial. */
  hidden?: boolean
}

export type MorphRow = { kind: 'group'; group: string; count: number } | { kind: 'morph'; ch: MorphChannel }

/**
 * The channels to list: not hidden, and when asked, only those that are dialled or applied, and
 * only those whose label or name holds the filter. Grouped in the order each group first appears.
 */
export function morphRows(channels: readonly MorphChannel[], weightOf: (name: string) => number, opts: { filter: string; onlyActive: boolean }): MorphRow[] {
  const f = opts.filter.trim().toLowerCase()
  const groups = new Map<string, MorphChannel[]>()
  for (const ch of channels) {
    if (ch.hidden) continue
    if (opts.onlyActive && ch.value === 0 && weightOf(ch.name) === 0) continue
    if (f && !ch.label.toLowerCase().includes(f) && !ch.name.toLowerCase().includes(f)) continue
    let g = groups.get(ch.group)
    if (!g) groups.set(ch.group, (g = []))
    g.push(ch)
  }
  const rows: MorphRow[] = []
  for (const [group, list] of groups) {
    rows.push({ kind: 'group', group, count: list.length })
    for (const ch of list) rows.push({ kind: 'morph', ch })
  }
  return rows
}
