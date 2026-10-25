import { describe, expect, it } from 'vitest'
import { morphRows, pushRecentMorphs, toggleFavorite, type MorphChannel } from '../src/lib/morphList'
import { gridWindow } from '../src/components/virtualGrid'

const ch = (name: string, group: string, value = 0, hidden = false): MorphChannel => ({ name, label: name.toUpperCase(), group, value, min: 0, max: 1, hidden })
const none = () => 0

describe('morph rows', () => {
  const channels = [ch('jaw', 'Head'), ch('nose', 'Head', 0.4), ch('chest', 'Body'), ch('corrective', 'Driven', 0, true), ch('brow', 'Head')]

  it('lists each group once, with its heading, in the order they first appear', () => {
    const rows = morphRows(channels, none, { filter: '', onlyActive: false })
    expect(rows.map((r) => (r.kind === 'group' ? `# ${r.group} ${r.count}` : r.ch.name))).toEqual(['# Head 3', 'jaw', 'nose', 'brow', '# Body 1', 'chest'])
  })

  it('filters on label or name, and on what is dialled or driven', () => {
    expect(morphRows(channels, none, { filter: ' NO ', onlyActive: false }).filter((r) => r.kind === 'morph')).toHaveLength(1)
    expect(morphRows(channels, none, { filter: 'cheS', onlyActive: false }).filter((r) => r.kind === 'morph')).toHaveLength(1)
    const active = morphRows(channels, (n) => (n === 'chest' ? 0.7 : 0), { filter: '', onlyActive: true })
    expect(active.filter((r) => r.kind === 'morph').map((r) => (r as { ch: MorphChannel }).ch.name)).toEqual(['nose', 'chest'])
  })

  it('finds every match, however many there are', () => {
    const many = Array.from({ length: 2000 }, (_, i) => ch(`Brow${i}`, 'Head'))
    expect(morphRows(many, none, { filter: 'brow', onlyActive: false })).toHaveLength(2001)
  })

  it('leaves a long list to be windowed: a screenful of rows, not thousands', () => {
    const many = Array.from({ length: 5000 }, (_, i) => ch(`m${i}`, 'Head'))
    const rows = morphRows(many, none, { filter: '', onlyActive: false })
    const w = gridWindow(rows.length, 1, 32, 3200, 640)
    expect(w.end - w.start).toBeLessThan(40)
    expect(w.before).toBe((w.start) * 32)
    expect(w.before + (w.end - w.start) * 32 + w.after).toBe(rows.length * 32)
  })
})

describe('favourite and recent dials', () => {
  const channels = [ch('jaw', 'Head'), ch('nose', 'Head', 0.4), ch('chest', 'Body'), ch('corrective', 'Driven', 0, true), ch('brow', 'Head')]
  const names = (rows: ReturnType<typeof morphRows>) => rows.map((r) => (r.kind === 'group' ? `# ${r.group} ${r.count}` : r.ch.name))

  it('lists the starred dials the figure has, in their groups', () => {
    const rows = morphRows(channels, none, { filter: '', onlyActive: false, show: 'favorites', favorites: ['chest', 'brow', 'otherFiguresDial'] })
    expect(names(rows)).toEqual(['# Body 1', 'chest', '# Head 1', 'brow'])
  })

  it('lists the recent dials in the order they were changed, through the filter, never a hidden one', () => {
    const recent = ['brow', 'corrective', 'gone', 'jaw', 'nose']
    expect(names(morphRows(channels, none, { filter: '', onlyActive: false, show: 'recent', recent }))).toEqual(['# Recent 3', 'brow', 'jaw', 'nose'])
    expect(names(morphRows(channels, none, { filter: 'o', onlyActive: true, show: 'recent', recent }))).toEqual(['# Recent 1', 'nose'])
    expect(morphRows(channels, none, { filter: '', onlyActive: false, show: 'recent', recent: [] })).toEqual([])
  })

  it('puts what was just changed first, once, and keeps the list short', () => {
    expect(pushRecentMorphs(['a', 'b', 'c'], ['c', 'd'])).toEqual(['d', 'c', 'a', 'b'])
    expect(pushRecentMorphs(['a'], ['a', 'a'])).toEqual(['a'])
    expect(pushRecentMorphs(Array.from({ length: 30 }, (_, i) => `m${i}`), ['new'], 24)).toHaveLength(24)
  })

  it('stars and unstars', () => {
    expect(toggleFavorite(['a'], 'b')).toEqual(['a', 'b'])
    expect(toggleFavorite(['a', 'b'], 'a')).toEqual(['b'])
  })
})
