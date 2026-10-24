// Recently worn pieces and colors. The list is the newest first; a repeat moves back to the front.

export interface RecentEntry {
  rel: string
  /** The color file, when the wear was a swatch rather than the piece itself. */
  color?: string
  at: number
}

const keyOf = (entry: { rel: string; color?: string }) => `${entry.rel.replace(/\\/g, '/').toLowerCase()}\n${(entry.color ?? '').replace(/\\/g, '/').toLowerCase()}`

/** Adds an entry, dropping an older one for the same piece and color. Keeps at most `max`. */
export function pushRecent(list: RecentEntry[], entry: RecentEntry, max = 48): RecentEntry[] {
  const key = keyOf(entry)
  return [entry, ...list.filter((old) => keyOf(old) !== key)].slice(0, max)
}

export interface RecentHit<T> {
  entry: RecentEntry
  hit: T
}

/** Drops entries whose file is no longer installed. `find` is given the piece rel, then the color rel. */
export function resolveRecent<T>(list: RecentEntry[], find: (rel: string) => T | undefined): RecentHit<T>[] {
  const out: RecentHit<T>[] = []
  for (const entry of list) {
    const hit = find(entry.color ?? entry.rel)
    if (hit) out.push({ entry, hit })
  }
  return out
}
