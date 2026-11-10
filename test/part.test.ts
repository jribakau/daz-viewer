import { describe, expect, it } from 'vitest'
import { nudgedPart, partOf } from '../src/lib/native/part'

const lamp = { prop: 'p:3', props: ['p:3'], node: 12, name: 'Lamp', state: { visible: true, moves: true, edited: false, t: [1, 2, 3], e: [0, 0, 0], s: [1, 1, 1] } }

describe('a selected part', () => {
  it("is a set's node the Scene tab can change", () => {
    expect(partOf(lamp, 1)).toEqual({ prop: 'p:3', node: 12, name: 'Lamp', visible: true, moves: true, t: [1, 2, 3] })
  })

  it('is not a whole prop, nothing, or several props', () => {
    expect(partOf({ prop: 'p:3', node: null }, 1)).toBeNull()
    expect(partOf({ prop: null, node: null }, 0)).toBeNull()
    expect(partOf(undefined, 0)).toBeNull()
    expect(partOf(lamp, 2)).toBeNull()
  })

  it('is not a bone or a worn item, which come without a state: Delete must not hide them', () => {
    expect(partOf({ prop: 'p:1', node: 4, name: 'lShldrBend', bone: 'lShldrBend' }, 1)).toBeNull()
  })

  it('knows a hidden part, so H shows it again', () => {
    expect(partOf({ ...lamp, state: { ...lamp.state, visible: false } }, 1)?.visible).toBe(false)
  })

  it('nudges along one axis, and not what its pose places', () => {
    const part = partOf(lamp, 1)!
    expect(nudgedPart(part, 1, -0.5)).toEqual([1, 1.5, 3])
    expect(part.t).toEqual([1, 2, 3])
    expect(nudgedPart({ ...part, moves: false }, 0, 1)).toBeNull()
  })
})
