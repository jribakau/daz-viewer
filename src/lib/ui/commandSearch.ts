// The command palette's search: every word typed must be in a command's label, group or keywords;
// commands whose label starts with what was typed come first, then those with a word that does,
// then the rest, each in the registry's order.

export interface Searchable {
  label: string
  group: string
  keywords?: string
}

/** 0 for no match, higher for a better one. */
export function scoreCommand(c: Searchable, query: string): number {
  const q = query.trim().toLowerCase()
  if (!q) return 1
  const label = c.label.toLowerCase()
  const hay = `${label} ${c.group.toLowerCase()} ${(c.keywords ?? '').toLowerCase()}`
  const words = q.split(/\s+/)
  if (!words.every((w) => hay.includes(w))) return 0
  if (label.startsWith(q)) return 4
  if (label.split(/[^a-z0-9]+/).some((w) => w.startsWith(words[0]))) return 3
  if (label.includes(q)) return 2
  return 1
}

/** The commands that match, best first; stable, so equal ones keep the registry's order. */
export function searchCommands<T extends Searchable>(list: readonly T[], query: string): T[] {
  return list
    .map((c, i) => ({ c, i, s: scoreCommand(c, query) }))
    .filter((r) => r.s > 0)
    .sort((a, b) => b.s - a.s || a.i - b.i)
    .map((r) => r.c)
}
