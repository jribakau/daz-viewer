import { describe, expect, it } from 'vitest'
import { morphRows } from '../src/lib/morphList'
import { gridWindow } from '../src/components/virtualGrid'
import type { MorphChannel } from '../src/lib/morphs/MorphSet'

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
