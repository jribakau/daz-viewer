// The Library's search matches every word wherever it is, and its sorted sources merge into the
// order one sort of everything would give.

import { describe, expect, it } from 'vitest'
import { matchesTerms, mergeSorted, searchTerms } from '../src/lib/libraryText'

describe('library search', () => {
  const haystack = ['Casual Hair', 'Voss Hair', 'Genesis 9', 'Hair', 'People/Genesis 9/Hair/Voss Hair/Casual Hair.duf', 'Voss Hair Pack'].join('\n').toLowerCase()

  it('splits a query into lowercase words', () => {
    expect(searchTerms('  Voss   HAIR g9 ')).toEqual(['voss', 'hair', 'g9'])
    expect(searchTerms('   ')).toEqual([])
  })

  it('needs every word, in any order and not next to each other', () => {
    expect(matchesTerms(haystack, searchTerms('voss casual'))).toBe(true)
    expect(matchesTerms(haystack, searchTerms('hair genesis'))).toBe(true)
    expect(matchesTerms(haystack, searchTerms('voss shoes'))).toBe(false)
  })

  it('matches the path and the category, not only the name', () => {
    expect(matchesTerms(haystack, searchTerms('people/genesis'))).toBe(true)
    expect(matchesTerms(haystack, searchTerms('pack'))).toBe(true)
  })

  it('matches everything for an empty search', () => {
    expect(matchesTerms(haystack, searchTerms(''))).toBe(true)
  })
})

describe('mergeSorted', () => {
  const by = (a: { k: number }, b: { k: number }) => a.k - b.k
  const item = (k: number, from: string) => ({ k, from })

  it('gives what one stable sort of the concatenation gives, ties from the earlier list first', () => {
    const lists = [
      [item(1, 'a'), item(3, 'a'), item(3, 'a2'), item(9, 'a')],
      [item(2, 'b'), item(3, 'b'), item(10, 'b')],
      [item(0, 'c'), item(3, 'c')],
    ]
    const want = lists.flat().sort(by)
    expect(mergeSorted(lists, by)).toEqual(want)
    expect(mergeSorted(lists, by).filter((e) => e.k === 3).map((e) => e.from)).toEqual(['a', 'a2', 'b', 'c'])
  })

  it('takes empty lists and none at all', () => {
    expect(mergeSorted([[], [item(1, 'x')], []], by)).toEqual([item(1, 'x')])
    expect(mergeSorted([], by)).toEqual([])
  })

  it('agrees with a sort on random lists', () => {
    let seed = 7
    const rnd = () => (seed = (seed * 1103515245 + 12345) & 0x7fffffff) / 0x7fffffff
    for (let round = 0; round < 50; round++) {
      const lists = Array.from({ length: 3 }, (_, l) => Array.from({ length: Math.floor(rnd() * 40) }, () => item(Math.floor(rnd() * 15), String(l))).sort(by))
      expect(mergeSorted(lists, by)).toEqual(lists.flat().sort(by))
    }
  })
})
