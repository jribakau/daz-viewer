import { describe, expect, it } from 'vitest'
import * as quality from '../../src/lib/native/quality'

// the renderer's topics by name, as the app keeps them
type Topics = Record<string, unknown>
const of = (topics: Topics) => new Map(Object.entries(topics))
const reducedQuality = (topics: Topics) => quality.reducedQuality(of(topics))
const gpuMemoryBar = (topics: Topics) => quality.gpuMemoryBar(of(topics))
const pastGpuMemory = (topics: Topics) => quality.pastGpuMemory(of(topics))

describe('reducedQuality', () => {
  it('is nothing when everything is drawn as it is', () => {
    expect(reducedQuality({})).toBeNull()
    expect(reducedQuality({ memory: { lowered: 0, largest: 0 }, 'wardrobe/p:1': { items: { 'i:1': { label: 'Shirt', reduced: '' } } } })).toBeNull()
  })

  it('counts the textures lowered and says how far', () => {
    expect(reducedQuality({ memory: { lowered: 12, largest: 1024 } })).toEqual({
      textures: { count: 12, largest: 1024 },
      items: [],
      parked: 0,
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

  it('counts what found no memory anywhere as missing from the image', () => {
    expect(reducedQuality({ memory: { parked: 1 } })?.text).toBe('1 mesh not drawn')
    expect(reducedQuality({ memory: { parked: 3, lowered: 2, largest: 256 } })?.text).toBe('3 meshes not drawn; 2 textures at 256 pixels or less')
  })

  it('does not call system memory a reduction: the picture is the same', () => {
    expect(reducedQuality({ memory: { spilledBytes: 3e9 } })).toBeNull()
    expect(pastGpuMemory({ memory: { spilledBytes: 3.14e9 } })).toBe(3.1)
    expect(pastGpuMemory({ memory: { spilledBytes: 64e6 } })).toBe(0.1)
    expect(pastGpuMemory({ memory: { spilledBytes: 0 } })).toBeNull()
    expect(pastGpuMemory({})).toBeNull()
  })

  it('leaves out what is not in the image: a hidden item, a figure taken out of the scene', () => {
    expect(reducedQuality({ 'wardrobe/p:1': { items: { 'i:1': { label: 'Hair', reduced: 'half its strands', visible: false } } } })).toBeNull()
    const worn = { items: { 'i:1': { label: 'Hair', reduced: 'half its strands' } } }
    expect(reducedQuality({ scene: { props: { 'p:2': {} } }, 'wardrobe/p:1': worn })).toBeNull()
    expect(reducedQuality({ scene: { props: { 'p:1': {} } }, 'wardrobe/p:1': worn })?.items).toHaveLength(1)
  })
})

describe('gpuMemoryBar', () => {
  const gb = 1e9
  it('is nothing until the renderer has said what it holds', () => {
    expect(gpuMemoryBar({})).toBeNull()
    expect(gpuMemoryBar({ memory: { lowered: 0 } })).toBeNull()
  })
  it('shares out the budget, what is not the scene being the rest', () => {
    const bar = gpuMemoryBar({ memory: { budgetBytes: 10 * gb, usedBytes: 6 * gb, geometryBytes: 2 * gb, textureBytes: gb } })!
    expect(bar.geometry).toBeCloseTo(0.2)
    expect(bar.textures).toBeCloseTo(0.1)
    expect(bar.rest).toBeCloseTo(0.3)
    expect(bar.usedGb).toBe(6)
    expect(bar.budgetGb).toBe(10)
    expect(bar.over).toBe(false)
    expect(bar.lines).toEqual([])
  })
  it('never adds up to more than the bar, and says when past the budget', () => {
    const bar = gpuMemoryBar({ memory: { budgetBytes: 10 * gb, usedBytes: 14 * gb, geometryBytes: 9 * gb, textureBytes: 5 * gb } })!
    expect(bar.over).toBe(true)
    expect(bar.geometry + bar.textures + bar.rest).toBeCloseTo(1)
  })
  it('says what is giving way and what would next', () => {
    const bar = gpuMemoryBar({
      memory: { budgetBytes: gb, usedBytes: gb, lowered: 2, largest: 2048, letGoHidden: 1, spilledBytes: 3 * gb, parked: 1, nextToGo: 'Skin at 4096' },
    })!
    expect(bar.lines).toEqual(['2 textures at 2048 pixels or less', '1 hidden item let go of until shown', '3 GB in system memory, so frames are slower', '1 mesh not drawn: no memory anywhere'])
    expect(bar.next).toBe('Skin at 4096')
  })
  it('counts the items drawn with less, and leaves out what is hidden', () => {
    const items = { a: { label: 'Long Hair', reduced: 'half its strands' }, b: { label: 'Shirt', reduced: 'Subdivision 1' }, c: { label: 'Hat', reduced: 'Subdivision 0', visible: false } }
    expect(gpuMemoryBar({ memory: { budgetBytes: gb }, 'wardrobe/p:1': { items } })!.lines).toEqual(['2 items with less detail, until there is room'])
    expect(gpuMemoryBar({ memory: { budgetBytes: gb }, 'wardrobe/p:1': { items: { a: items.a } } })!.lines).toEqual(['1 item with less detail, until there is room'])
  })
})
