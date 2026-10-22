// Search and ordering for the Library window's flat list, apart from its state so they can be
// tested without Svelte or Tauri.

/** The words of a search box: lowercased, split on whitespace. "Voss  hair" is two terms. */
export function searchTerms(query: string): string[] {
  return query.toLowerCase().split(/\s+/).filter(Boolean)
}

/** Whether every term is somewhere in the (lowercased) haystack: the words need not be adjacent or in order. */
export function matchesTerms(haystack: string, terms: string[]): boolean {
  return terms.every((t) => haystack.includes(t))
}

/**
 * Merges lists that are each already sorted by `compare` into one sorted list, in one linear
 * pass. A tie keeps the earlier list's entry first, as a stable sort of their concatenation does.
 */
export function mergeSorted<T>(lists: T[][], compare: (a: T, b: T) => number): T[] {
  return lists.reduce((merged, next) => {
    const out: T[] = []
    let i = 0
    let j = 0
    while (i < merged.length && j < next.length) out.push(compare(next[j], merged[i]) < 0 ? next[j++] : merged[i++])
    while (i < merged.length) out.push(merged[i++])
    while (j < next.length) out.push(next[j++])
    return out
  }, [] as T[])
}
