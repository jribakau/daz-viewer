// The scene topic as the panels read it: props in scene order, the outliner's rows under their
// parents (a loop of parents never hides a prop), topics dropped and reset as the renderer says,
// and a quaternion shown as the degrees the renderer's gizmo uses.

import { describe, expect, it } from 'vitest'
import { applyEvent, eulerOf, hasSurfaces, isBody, isDaz, kindIcon, kindLabel, nextSelection, propRows, propsOf, ridesOn, selectionOf, topicStream, type PropInfo } from '../../src/lib/native/props'

const prop = (id: string, parent: string | null = null): PropInfo => ({
  id,
  kind: 'model',
  name: id,
  parent,
  visible: true,
  order: 0,
  transform: { t: [0, 0, 0], r: [0, 0, 0, 1], e: [0, 0, 0], s: [1, 1, 1] },
})

describe('propsOf', () => {
  it('lists the props in the order the topic gives', () => {
    const scene = { props: { 'p:1': { name: 'a' }, 'p:2': { name: 'b' }, 'p:3': { name: 'c' } }, order: ['p:3', 'p:1', 'p:2', 'p:9'] }
    expect(propsOf(scene).map((p) => p.id)).toEqual(['p:3', 'p:1', 'p:2'])
    expect(propsOf(undefined)).toEqual([])
  })
})

describe('propRows', () => {
  it('puts each prop under the one it rides on', () => {
    const rows = propRows([prop('a'), prop('b', 'a'), prop('c'), prop('d', 'b')])
    expect(rows.map((r) => [r.prop.id, r.depth])).toEqual([
      ['a', 0],
      ['b', 1],
      ['d', 2],
      ['c', 0],
    ])
  })

  it('lists props in a loop of parents, and those riding on nothing that is there, at the top', () => {
    const rows = propRows([prop('a', 'b'), prop('b', 'a'), prop('c', 'gone')])
    expect(rows.map((r) => r.prop.id).sort()).toEqual(['a', 'b', 'c'])
    expect(rows.find((r) => r.prop.id === 'c')?.depth).toBe(0)
  })

  it('knows what rides on what', () => {
    const props = [prop('a'), prop('b', 'a'), prop('c', 'b')]
    expect(ridesOn(props, 'c', 'a')).toBe(true)
    expect(ridesOn(props, 'a', 'c')).toBe(false)
  })
})

describe('applyEvent', () => {
  it('snapshots, patches, drops and resets topics', () => {
    const topics = new Map<string, never>()
    applyEvent(topics, { topic: 'scene', kind: 'snapshot', data: { props: { 'p:1': { name: 'a' } } } })
    const before = topics.get('scene')
    applyEvent(topics, { topic: 'scene', kind: 'patch', data: { props: { 'p:1': { visible: false } } } })
    expect(topics.get('scene')).toEqual({ props: { 'p:1': { name: 'a', visible: false } } })
    // a patch makes a new topic and leaves the old one as it was: a reader tells change by identity
    expect(before).toEqual({ props: { 'p:1': { name: 'a' } } })
    applyEvent(topics, { topic: 'morphs/p:1', kind: 'snapshot', data: { channels: {} } })
    applyEvent(topics, { topic: 'morphs/p:1', kind: 'drop', data: null })
    expect(topics.has('morphs/p:1')).toBe(false)
    applyEvent(topics, { topic: '', kind: 'reset', data: null })
    expect([...topics.keys()]).toEqual([])
  })
})

describe('topicStream', () => {
  it('keeps every topic through a stream starting over, dropping only those whose snapshot never came', () => {
    const topics = new Map<string, never>(Object.entries({ scene: { props: { 'p:1': {} } }, 'pose/p:1': { figure: 'p:1' }, 'pose/p:2': { figure: 'p:2' } }) as never)
    const stream = topicStream(topics)
    stream.apply({ topic: '', kind: 'reset', data: null })
    // between the reset and the snapshots the panels still see the scene
    expect(topics.size).toBe(3)
    stream.apply({ topic: 'scene', kind: 'snapshot', data: { props: { 'p:1': {} } } })
    stream.apply({ topic: 'pose/p:1', kind: 'snapshot', data: { figure: 'p:1' } })
    // however long the snapshots take, nothing goes before the renderer says they are all there
    expect(topics.size).toBe(3)
    stream.apply({ topic: '', kind: 'synced', data: null })
    expect([...topics.keys()].sort()).toEqual(['pose/p:1', 'scene'])
  })

  it('does the same for a reconnect, and leaves the topics alone when nothing started over', () => {
    const topics = new Map<string, never>(Object.entries({ scene: {}, 'pose/p:2': {} }) as never)
    const stream = topicStream(topics)
    stream.apply({ topic: '', kind: 'synced', data: null })
    expect(topics.size).toBe(2)
    stream.open()
    stream.apply({ topic: 'scene', kind: 'snapshot', data: {} })
    stream.apply({ topic: '', kind: 'synced', data: null })
    expect([...topics.keys()]).toEqual(['scene'])
    // a later patch is applied as ever, and the marker itself is no topic
    stream.apply({ topic: 'selection', kind: 'patch', data: { id: 'p:1' } })
    expect(Object.fromEntries(topics)).toEqual({ scene: {}, selection: { id: 'p:1' } })
  })
})

describe('eulerOf', () => {
  it('reads back the degrees a rotation was made from, X then Y then Z', () => {
    // glm::quat(glm::radians(vec3(30, 20, 10))): q = qz * qy * qx
    const [x, y, z] = [30, 20, 10].map((d) => (d * Math.PI) / 360)
    const [cx, sx, cy, sy, cz, sz] = [Math.cos(x), Math.sin(x), Math.cos(y), Math.sin(y), Math.cos(z), Math.sin(z)]
    const q: [number, number, number, number] = [
      sx * cy * cz - cx * sy * sz,
      cx * sy * cz + sx * cy * sz,
      cx * cy * sz - sx * sy * cz,
      cx * cy * cz + sx * sy * sz,
    ]
    const e = eulerOf(q)
    expect(e[0]).toBeCloseTo(30, 4)
    expect(e[1]).toBeCloseTo(20, 4)
    expect(e[2]).toBeCloseTo(10, 4)
  })
})

describe('kinds', () => {
  it('names a DAZ object by its generation, else its kind', () => {
    expect(kindLabel({ kind: 'character', generation: 'Genesis 9 Female' })).toBe('Genesis 9 Female')
    expect(kindLabel({ kind: 'set' })).toBe('Set')
    expect(kindLabel({ kind: 'vehicle' })).toBe('Vehicle')
    expect(kindLabel({ kind: 'model', format: 'OBJ' })).toBe('OBJ model')
    expect(kindLabel({ kind: 'light', light: { type: 'spot' } as PropInfo['light'] })).toBe('Spot light')
  })

  it('draws each kind its own icon, a light by its type', () => {
    expect(kindIcon({ kind: 'character' })).toBe('figure')
    expect(kindIcon({ kind: 'set' })).toBe('set')
    expect(kindIcon({ kind: 'model' })).toBe('cube')
    expect(kindIcon({ kind: 'light', light: { type: 'directional' } as PropInfo['light'] })).toBe('sun')
  })

  it('tells a body, a DAZ object and what has surfaces apart', () => {
    expect(isBody({ kind: 'creature' })).toBe(true)
    expect(isBody({ kind: 'vehicle', body: false })).toBe(false)
    expect(isBody({ kind: 'prop', body: true })).toBe(true)
    expect(isDaz('set')).toBe(true)
    expect(isDaz('group')).toBe(false)
    expect(hasSurfaces('model')).toBe(true)
    expect(hasSurfaces('group')).toBe(false)
  })
})

describe('the selection', () => {
  it('reads the primary first, and one prop from a renderer before several', () => {
    expect(selectionOf({ prop: 'p:2', props: ['p:2', 'p:5'], node: null })).toEqual({ primary: 'p:2', props: ['p:2', 'p:5'], node: null })
    expect(selectionOf({ prop: 'p:2', node: 3 })).toEqual({ primary: 'p:2', props: ['p:2'], node: 3 })
    expect(selectionOf({ prop: null })).toEqual({ primary: null, props: [], node: null })
  })

  it('takes a click alone, Ctrl in or out, Shift the rows between', () => {
    const order = ['a', 'b', 'c', 'd']
    expect(nextSelection(['a', 'c'], 'b', {}, order)).toEqual(['b'])
    expect(nextSelection(['b'], 'b', {}, order)).toEqual([])
    expect(nextSelection(['a'], 'c', { ctrl: true }, order)).toEqual(['c', 'a'])
    expect(nextSelection(['c', 'a'], 'c', { ctrl: true }, order)).toEqual(['a'])
    expect(nextSelection(['b'], 'd', { shift: true }, order)).toEqual(['b', 'c', 'd'])
    expect(nextSelection(['c'], 'a', { shift: true }, order)).toEqual(['c', 'a', 'b'])
    expect(nextSelection([], 'c', { shift: true }, order)).toEqual(['c'])
  })
})
