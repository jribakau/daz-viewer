import { describe, expect, it } from 'vitest'
import { reducedQuality } from '../../src/lib/native/quality'

describe('reducedQuality', () => {
  it('is nothing when everything is drawn as it is', () => {
    expect(reducedQuality({})).toBeNull()
    expect(reducedQuality({ memory: { lowered: 0, largest: 0 }, 'wardrobe/p:1': { items: { 'i:1': { label: 'Shirt', reduced: '' } } } })).toBeNull()
  })

  it('counts the textures lowered and says how far', () => {
    expect(reducedQuality({ memory: { lowered: 12, largest: 1024 } })).toEqual({
      textures: { count: 12, largest: 1024 },
      items: [],
      text: '12 textures at 1024 pixels or less',
    })
    expect(reducedQuality({ memory: { lowered: 1, largest: 512 } })?.text).toBe('1 texture at 512 pixels or less')
  })

  it('names the items that came in reduced, with the textures', () => {
    const r = reducedQuality({
      memory: { lowered: 2, largest: 2048 },
      'wardrobe/p:1': { items: { 'i:1': { label: 'Wave Hair', reduced: 'half its strands' }, 'i:2': { label: 'Shirt', reduced: '' } } },
    })
    expect(r?.items).toEqual([{ label: 'Wave Hair', reduced: 'half its strands' }])
    expect(r?.text).toBe('2 textures at 2048 pixels or less; Wave Hair with half its strands')
  })

  it('leaves out what is not in the image: a hidden item, a figure taken out of the scene', () => {
    expect(reducedQuality({ 'wardrobe/p:1': { items: { 'i:1': { label: 'Hair', reduced: 'half its strands', visible: false } } } })).toBeNull()
    const worn = { items: { 'i:1': { label: 'Hair', reduced: 'half its strands' } } }
    expect(reducedQuality({ scene: { props: { 'p:2': {} } }, 'wardrobe/p:1': worn })).toBeNull()
    expect(reducedQuality({ scene: { props: { 'p:1': {} } }, 'wardrobe/p:1': worn })?.items).toHaveLength(1)
  })
})
