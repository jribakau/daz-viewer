import { beforeEach, describe, expect, it, vi } from 'vitest'

// Which sidebar tabs are offered: the Anim tab with clips in the scene, or a figure a DAZ animation
// can be imported onto.
const fake = vi.hoisted(() => ({
  native: { topics: new Map<string, unknown>(), props: [] as { id: string; kind: string; body?: boolean; morphs?: boolean }[], anyPosable: false },
  app: { tab: 'scene', settings: {}, updateSettings: vi.fn() },
}))
vi.mock('../src/lib/state/native.svelte', () => ({ native: fake.native }))
vi.mock('../src/lib/state/app.svelte', () => ({ app: fake.app }))

import { clipCount, tabAvailable } from '../src/lib/state/tabs.svelte'

beforeEach(() => {
  fake.native.topics = new Map()
  fake.native.props = []
  fake.native.anyPosable = false
})

describe('the Anim tab', () => {
  it('is not offered with nothing to animate', () => {
    expect(tabAvailable('animation')).toBe(false)
  })

  it("is offered with a posable figure and no clips yet, to import onto it", () => {
    fake.native.props = [{ id: 'p:1', kind: 'character' }]
    fake.native.anyPosable = true
    expect(clipCount()).toBe(0)
    expect(tabAvailable('animation')).toBe(true)
  })

  it("is offered with a model's clips, and counts a figure's animation among them", () => {
    fake.native.topics.set('animation', { clips: { '0': { name: 'Slide', kind: 'clip' }, '3': { name: 'Nod', kind: 'figure' } } })
    expect(tabAvailable('animation')).toBe(true)
    expect(clipCount()).toBe(2)
  })
})

describe('the Physics tab', () => {
  it('is offered while the scene has a body, and not for models alone', () => {
    fake.native.props = [{ id: 'p:1', kind: 'model' }]
    expect(tabAvailable('physics')).toBe(false)
    fake.native.props = [{ id: 'p:1', kind: 'model' }, { id: 'p:2', kind: 'character', body: true }]
    expect(tabAvailable('physics')).toBe(true)
  })

  it('sits after Pose, before the world tabs', async () => {
    const { TABS } = await import('../src/lib/state/tabs.svelte')
    const ids = TABS.map((t) => t.id)
    expect(ids.indexOf('physics')).toBe(ids.indexOf('pose') + 1)
    expect(TABS.find((t) => t.id === 'physics')?.world).toBeFalsy()
  })
})

describe('what a set, a car or a chair brings', () => {
  it('offers neither the Wardrobe nor Physics', () => {
    fake.native.props = [
      { id: 'p:1', kind: 'set', body: false },
      { id: 'p:2', kind: 'vehicle', body: false },
      { id: 'p:3', kind: 'prop', body: false },
    ]
    expect(tabAvailable('clothes')).toBe(false)
    expect(tabAvailable('physics')).toBe(false)
  })

  it('offers both for a creature, which wears and drapes', () => {
    fake.native.props = [{ id: 'p:1', kind: 'creature', body: true }]
    expect(tabAvailable('clothes')).toBe(true)
    expect(tabAvailable('physics')).toBe(true)
  })

  it('offers Morphs only for something with dials, a car with its doors among them', () => {
    fake.native.props = [{ id: 'p:1', kind: 'set', morphs: false }]
    expect(tabAvailable('morphs')).toBe(false)
    fake.native.props.push({ id: 'p:2', kind: 'vehicle', morphs: true })
    expect(tabAvailable('morphs')).toBe(true)
  })
})
