import { describe, expect, it } from 'vitest'
import { linkable, remappedLinkLists, toggled, withoutLinkLists } from '../../src/lib/native/lightLink'
import type { PropInfo, PropLight } from '../../src/lib/native/props'

const prop = (id: string, kind: string, name = id) => ({ id, kind, name }) as unknown as PropInfo
const light: PropLight = { type: 'point', color: '#ffffff', intensity: 20, radius: 0.05, inner: 0, outer: 0.78 }

describe('light and shadow linking', () => {
  const props = [prop('p:1', 'character', 'Leyla 9'), prop('p:2', 'light', 'Rim'), prop('p:3', 'camera'), prop('p:4', 'group', 'Set'), prop('p:5', 'model', 'Chair'), prop('p:6', 'light', 'Fill')]

  it('lists what takes up room and groups, never a lamp or a camera', () => {
    expect(linkable(props, 'p:2').map((p) => p.id)).toEqual(['p:1', 'p:4', 'p:5'])
  })

  it('ticks a prop on and off', () => {
    expect(toggled(undefined, 'p:1')).toEqual(['p:1'])
    expect(toggled(['p:1', 'p:5'], 'p:1')).toEqual(['p:5'])
    expect(toggled(['p:5'], 'p:1')).toEqual(['p:5', 'p:1'])
  })

  it("makes a scene file's lamp without its lists, then gives them in the scene's ids", () => {
    const linked: PropLight = { ...light, litMode: 'only', litProps: ['p:1', 'p:9'], shadowMode: 'except', shadowProps: ['p:5'] }
    expect(withoutLinkLists(linked)).toEqual({ ...light, litMode: 'only', shadowMode: 'except' })
    const ids = new Map([['p:1', 'p:11'], ['p:5', 'p:15']])
    expect(remappedLinkLists(linked, ids)).toEqual({ litProps: ['p:11'], shadowProps: ['p:15'] })
    expect(remappedLinkLists(light, ids)).toBeNull()
    expect(remappedLinkLists({ ...light, litMode: 'only', litProps: [] }, ids)).toBeNull()
  })
})
