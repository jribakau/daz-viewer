// A click on a worn piece opens its colors rather than taking it off; Escape steps back one level.

import { describe, expect, it } from 'vitest'
import { escapeTarget, pickAction, viewKey } from '../src/lib/libraryPick'

const item = (key: string, files: string[], colors: number) => ({ key, files: files.map((file) => ({ file, fits: [], renderer: '' as const })), variants: Array.from({ length: colors }, (_, i) => ({ key: `${key}|${i}` })) as never[] })

describe('a click on a card', () => {
  const worn = new Set(['people/g9/clothing/v/top.duf'])
  it('wears a piece that is not on, opening its colors when it has some', () => {
    expect(pickAction(item('a', ['People/G9/Clothing/V/Pants.duf'], 0), worn, new Set())).toBe('wear')
    expect(pickAction(item('a', ['People/G9/Clothing/V/Pants.duf'], 3), worn, new Set())).toBe('tray')
  })
  it('does not take a worn piece off: it opens the colors, or says it is on', () => {
    expect(pickAction(item('t', ['People/G9/Clothing/V/Top.duf'], 3), worn, new Set())).toBe('tray')
    expect(pickAction(item('t', ['People/G9/Clothing/V/Top.duf'], 0), worn, new Set())).toBe('worn')
  })
  it('ignores a second click while the first load runs, and shift always adds a prop', () => {
    expect(pickAction(item('a', ['x.duf'], 3), worn, new Set(['a']))).toBe('ignore')
    expect(pickAction(item('t', ['People/G9/Clothing/V/Top.duf'], 3), worn, new Set(), true)).toBe('wear')
  })
})

describe('Escape', () => {
  const state = { menuOpen: false, trayOpen: false, searchFocused: false, searchText: false, productOpen: false }
  it('undoes the innermost thing first', () => {
    expect(escapeTarget({ ...state, menuOpen: true, trayOpen: true, productOpen: true })).toBe('menu')
    expect(escapeTarget({ ...state, trayOpen: true, productOpen: true })).toBe('tray')
    expect(escapeTarget({ ...state, searchFocused: true, searchText: true, productOpen: true })).toBe('search')
    // an empty search box focused is not something to undo
    expect(escapeTarget({ ...state, searchFocused: true, productOpen: true })).toBe('product')
    expect(escapeTarget(state)).toBe('close')
  })
})

describe('scroll positions', () => {
  it('are kept per list, whatever the case of the search', () => {
    const a = viewKey({ area: 'assets', scope: 'all', kind: 'tops', sub: '', product: '', filter: '' })
    expect(viewKey({ area: 'assets', scope: 'all', kind: 'tops', sub: 'Shirts', product: '', filter: '' })).not.toBe(a)
    expect(viewKey({ area: 'assets', scope: 'all', kind: 'tops', sub: '', product: 'pkg:x', filter: '' })).not.toBe(a)
    expect(viewKey({ area: 'assets', scope: 'all', kind: 'tops', sub: '', product: '', filter: ' Red ' })).toBe(viewKey({ area: 'assets', scope: 'all', kind: 'tops', sub: '', product: '', filter: 'red' }))
  })
})
