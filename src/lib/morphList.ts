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

/** Which dials the list shows: every one, the starred ones, or the ones changed last. */
export type MorphShow = 'all' | 'favorites' | 'recent'

export interface MorphListOptions {
  filter: string
  onlyActive: boolean
  show?: MorphShow
  /** Starred dial names, kept across figures (a figure lists the ones it has). */
  favorites?: readonly string[]
  /** Dials changed from the panel, newest first. */
  recent?: readonly string[]
}

/** How many dials the recent list keeps. */
export const RECENT_MORPHS = 24

/** A dial just changed goes to the front of the recent list; a repeat moves there. */
export function pushRecentMorphs(list: readonly string[], names: Iterable<string>, max = RECENT_MORPHS): string[] {
  const front = [...new Set(names)].reverse()
  const seen = new Set(front)
  return [...front, ...list.filter((n) => !seen.has(n))].slice(0, max)
}

/** Stars or unstars a dial. */
export function toggleFavorite(list: readonly string[], name: string): string[] {
  return list.includes(name) ? list.filter((n) => n !== name) : [...list, name]
}

/**
 * The channels to list: not hidden, and when asked, only those that are dialled or applied, and
 * only those whose label or name holds the filter. Grouped in the order each group first appears;
 * the recent view is one group in the order they were changed.
 */
export function morphRows(channels: readonly MorphChannel[], weightOf: (name: string) => number, opts: MorphListOptions): MorphRow[] {
  const f = opts.filter.trim().toLowerCase()
  const show = opts.show ?? 'all'
  if (show === 'recent') {
    const byName = new Map(channels.map((c) => [c.name, c]))
    const list = (opts.recent ?? [])
      .map((n) => byName.get(n))
      .filter((ch): ch is MorphChannel => !!ch && !ch.hidden && keep(ch, weightOf, opts.onlyActive, f))
    return list.length ? [{ kind: 'group', group: 'Recent', count: list.length }, ...list.map((ch) => ({ kind: 'morph' as const, ch }))] : []
  }
  const starred = show === 'favorites' ? new Set(opts.favorites ?? []) : null
  const groups = new Map<string, MorphChannel[]>()
  for (const ch of channels) {
    if (ch.hidden) continue
    if (starred && !starred.has(ch.name)) continue
    if (!keep(ch, weightOf, opts.onlyActive, f)) continue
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

function keep(ch: MorphChannel, weightOf: (name: string) => number, onlyActive: boolean, f: string): boolean {
  if (onlyActive && ch.value === 0 && weightOf(ch.name) === 0) return false
  return !f || ch.label.toLowerCase().includes(f) || ch.name.toLowerCase().includes(f)
}
