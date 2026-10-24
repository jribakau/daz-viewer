import { describe, expect, it } from 'vitest'
import { pushRecent, resolveRecent, type RecentEntry } from '../src/lib/libraryRecent'

const entry = (rel: string, color?: string, at = 1): RecentEntry => ({ rel, color, at })

describe('recent', () => {
  it('keeps the newest first and folds a repeat into one entry', () => {
    const once = pushRecent([], entry('People/Coat.duf', undefined, 1))
    const twice = pushRecent(once, entry('People/Hat.duf', undefined, 2))
    const again = pushRecent(twice, entry('people/coat.duf', undefined, 3))
    expect(again.map((e) => e.rel)).toEqual(['people/coat.duf', 'People/Hat.duf'])
    expect(again[0].at).toBe(3)
  })

  it('treats a color as its own entry and stops at 48', () => {
    const withColor = pushRecent([entry('People/Coat.duf')], entry('People/Coat.duf', 'People/Coat Red.duf'))
    expect(withColor).toHaveLength(2)
    let list: RecentEntry[] = []
    for (let i = 0; i < 60; i++) list = pushRecent(list, entry(`People/${i}.duf`, undefined, i))
    expect(list).toHaveLength(48)
    expect(list[0].rel).toBe('People/59.duf')
  })

  it('drops a file that is no longer installed', () => {
    const list = [entry('People/Coat.duf'), entry('People/Gone.duf', 'People/Gone Red.duf')]
    const found = resolveRecent(list, (rel) => (rel.toLowerCase().includes('coat') ? rel : undefined))
    expect(found.map((f) => f.hit)).toEqual(['People/Coat.duf'])
  })
})