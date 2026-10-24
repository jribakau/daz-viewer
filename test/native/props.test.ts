// The scene topic as the panels read it: props in scene order, the outliner's rows under their
// parents (a loop of parents never hides a prop), topics dropped and reset as the renderer says,
// and a quaternion shown as the degrees the renderer's gizmo uses.

import { describe, expect, it } from 'vitest'
import { applyEvent, eulerOf, propRows, propsOf, ridesOn, type PropInfo } from '../../src/lib/native/props'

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
    const topics: Record<string, never> = {}
    applyEvent(topics, { topic: 'scene', kind: 'snapshot', data: { props: { 'p:1': { name: 'a' } } } })
    applyEvent(topics, { topic: 'scene', kind: 'patch', data: { props: { 'p:1': { visible: false } } } })
    expect(topics.scene).toEqual({ props: { 'p:1': { name: 'a', visible: false } } })
    applyEvent(topics, { topic: 'morphs/p:1', kind: 'snapshot', data: { channels: {} } })
    applyEvent(topics, { topic: 'morphs/p:1', kind: 'drop', data: null })
    expect('morphs/p:1' in topics).toBe(false)
    applyEvent(topics, { topic: '', kind: 'reset', data: null })
    expect(Object.keys(topics)).toEqual([])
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
