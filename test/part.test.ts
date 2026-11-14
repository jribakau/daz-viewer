import { describe, expect, it } from 'vitest'
import { nudgedPart, offCameraNodes, partOf } from '../src/lib/native/part'

const lamp = { prop: 'p:3', props: ['p:3'], node: 12, name: 'Lamp', state: { visible: true, moves: true, edited: false, t: [1, 2, 3], e: [0, 0, 0], s: [1, 1, 1] } }

describe('a selected part', () => {
  it("is a set's node the Scene tab can change", () => {
    expect(partOf(lamp, 1)).toEqual({ prop: 'p:3', node: 12, name: 'Lamp', visible: true, offCamera: false, moves: true, t: [1, 2, 3] })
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

  it('knows a part the camera looks through, so Shift+H shows it to the camera again', () => {
    expect(partOf(lamp, 1)?.offCamera).toBe(false)
    const wall = partOf({ ...lamp, state: { ...lamp.state, offCamera: true } }, 1)
    expect(wall?.offCamera).toBe(true)
    expect(wall?.visible).toBe(true)
  })

  it('finds every node hidden from the camera alone, of the props that are here', () => {
    const topics = new Map<string, unknown>([
      ['scene', { props: {} }],
      ['nodes/p:3', { prop: 'p:3', nodes: { '4': { name: 'Wall', offCamera: true }, '5': { name: 'Floor' }, '6': { name: 'Roof', hidden: true }, wall: { offCamera: true } } }],
      ['nodes/p:4', { prop: 'p:4', nodes: { '2': { name: 'Softbox', offCamera: true } } }],
      ['nodes/p:9', { prop: 'p:9', nodes: { '1': { name: 'Gone', offCamera: true } } }],
      ['nodes/p:5', null],
    ])
    expect(offCameraNodes(topics, new Set(['p:3', 'p:4', 'p:5']))).toEqual([
      { prop: 'p:3', node: 4 },
      { prop: 'p:4', node: 2 },
    ])
    expect(offCameraNodes(new Map(), new Set(['p:3']))).toEqual([])
  })

  it('nudges along one axis, and not what its pose places', () => {
    const part = partOf(lamp, 1)!
    expect(nudgedPart(part, 1, -0.5)).toEqual([1, 1.5, 3])
    expect(part.t).toEqual([1, 2, 3])
    expect(nudgedPart({ ...part, moves: false }, 0, 1)).toBeNull()
  })
})
