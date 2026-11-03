import { beforeEach, describe, expect, it, vi } from 'vitest'

// Which sidebar tabs are offered: the Anim tab with clips in the scene, or a figure a DAZ animation
// can be imported onto.
const fake = vi.hoisted(() => ({
  native: { topics: new Map<string, unknown>(), props: [] as { id: string; kind: string }[], anyPosable: false },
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
    fake.native.props = [{ id: 'p:1', kind: 'figure' }]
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
