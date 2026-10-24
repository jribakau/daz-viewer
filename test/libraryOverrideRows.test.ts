// Every move the user made in the Library becomes a row (pnpm library:audit writes them). A row the
// classifier once got right must stay right; the others are what it still gets wrong.

import { describe, expect, it } from 'vitest'
import { classify } from '../src/lib/libraryKinds'
import { readOverrideRows } from './audit/overrideRows'

const rows = readOverrideRows()

describe.skipIf(!rows.length)('the user’s moves', () => {
  it.each(rows.filter((r) => r.agreed).map((r) => [r.rel, r] as const))('%s stays where the user put it', (_, row) => {
    const c = classify(row)
    expect([c.kind, c.sub]).toEqual([row.tab, row.sub])
  })

  it('reports the moves the classifier still gets wrong', () => {
    const wrong = rows.filter((r) => {
      const c = classify(r)
      return c.kind !== r.tab || c.sub !== r.sub
    })
    if (wrong.length) console.log(`${wrong.length} of ${rows.length} moves the library doesn't make on its own:\n${wrong.slice(0, 20).map((r) => `  ${r.rel} → ${r.tab}${r.sub ? `/${r.sub}` : ''}`).join('\n')}`)
    expect(wrong.filter((r) => r.agreed)).toEqual([])
  })
})
